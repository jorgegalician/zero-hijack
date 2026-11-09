#include "DriverLink.h"

#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <os/os_sync_wait_on_address.h>
#include <servers/bootstrap.h>
#include <unistd.h>

#include <chrono>
#include <cstring>

namespace zh::link {

namespace {
uint64_t bitsOf(double d) {
    uint64_t b;
    std::memcpy(&b, &d, sizeof b);
    return b;
}

// A send right to a fresh port that receives the driver's answer.
struct ReplyPort {
    mach_port_t port = MACH_PORT_NULL;
    ReplyPort() { mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port); }
    ~ReplyPort() { if (port != MACH_PORT_NULL) mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_RECEIVE, -1); }
};

// Sends an attach (or, with a null `memory`, a detach) and waits for the answer.
// `reply` stays zeroed when the driver does not answer.
kern_return_t exchange(mach_port_t service, mach_port_t memory, uint32_t size, shared::AttachReplyReceive& reply, int timeoutMs) {
    ReplyPort rp;
    shared::AttachMessage m{};
    m.header.msgh_bits = MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    m.header.msgh_size = sizeof m;
    m.header.msgh_remote_port = service;
    m.header.msgh_local_port = rp.port;
    m.body.msgh_descriptor_count = 1;
    m.memory.name = memory;
    m.memory.disposition = MACH_MSG_TYPE_COPY_SEND;
    m.memory.type = MACH_MSG_PORT_DESCRIPTOR;
    m.magic = shared::kMagic;
    m.size = size;
    m.appVersion = shared::kVersion;
    kern_return_t kr = mach_msg(&m.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof m, 0, MACH_PORT_NULL, 2000, MACH_PORT_NULL);
    if (kr != KERN_SUCCESS) return kr;
    return mach_msg(&reply.msg.header, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof reply, rp.port, mach_msg_timeout_t(timeoutMs), MACH_PORT_NULL);
}
}  // namespace

DriverLink::~DriverLink() { detach(); }

Error DriverLink::attach() {
    detach();
    ownerUid_ = 0;
    size_ = mach_vm_round_page(sizeof(shared::Block));
    mach_vm_address_t addr = 0;
    if (mach_vm_allocate(mach_task_self(), &addr, size_, VM_FLAGS_ANYWHERE) != KERN_SUCCESS) return {Err::NoMemory, "mach_vm_allocate"};
    block_ = reinterpret_cast<shared::Block*>(addr);
    block_->magic = shared::kMagic;
    block_->version = shared::kVersion;
    block_->ringFrames = shared::kRingFrames;
    block_->channels = shared::kChannels;

    memory_object_size_t entrySize = size_;
    if (mach_make_memory_entry_64(mach_task_self(), &entrySize, addr, VM_PROT_READ | VM_PROT_WRITE, &entry_,
                                  MACH_PORT_NULL) != KERN_SUCCESS) {
        detach();
        return {Err::NoMemory, "mach_make_memory_entry_64"};
    }

    mach_port_t service = MACH_PORT_NULL;
    if (bootstrap_look_up(bootstrap_port, shared::kServiceName, &service) != KERN_SUCCESS) {
        detach();
        return {Err::NoDriver};
    }
    // The pulse starts before the answer comes back: the driver counts a fresh attach as alive for a few seconds only.
    block_->appPulseHost.store(mach_absolute_time(), std::memory_order_release);

    shared::AttachReplyReceive reply{};
    kern_return_t kr = exchange(service, entry_, uint32_t(size_), reply, 2500);
    mach_port_deallocate(mach_task_self(), service);
    if (kr != KERN_SUCCESS || reply.msg.magic != shared::kMagic) {
        detach();
        return {Err::DriverNoReply};
    }
    switch (shared::AttachStatus(reply.msg.status)) {
    case shared::AttachStatus::Ok: break;
    case shared::AttachStatus::Busy: ownerUid_ = reply.msg.ownerUid; detach(); return {Err::DriverBusy};
    case shared::AttachStatus::BadVersion: detach(); return {Err::DriverOutdated, std::to_string(reply.msg.driverVersion)};
    default: detach(); return {Err::DriverRefused};
    }
    for (int i = 0; i < 200; ++i) {
        if (block_->driverAttached.load(std::memory_order_acquire)) {
            startPulse();
            return {};
        }
        usleep(10'000);
    }
    detach();
    return {Err::DriverNoReply};
}

void DriverLink::detach() {
    stopPulse();
    if (block_ && entry_ != MACH_PORT_NULL) {
        // A message with no memory tells the driver to let go of the block.
        mach_port_t service = MACH_PORT_NULL;
        if (bootstrap_look_up(bootstrap_port, shared::kServiceName, &service) == KERN_SUCCESS) {
            shared::AttachReplyReceive reply{};
            exchange(service, MACH_PORT_NULL, 0, reply, 500);
            mach_port_deallocate(mach_task_self(), service);
        }
    }
    if (entry_ != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), entry_);
    entry_ = MACH_PORT_NULL;
    if (block_) mach_vm_deallocate(mach_task_self(), reinterpret_cast<mach_vm_address_t>(block_), size_);
    block_ = nullptr;
}

void DriverLink::startPulse() {
    stopPulse();
    pulsing_ = true;
    auto* b = block_;
    pulse_ = std::thread([this, b] {
        // Twice a second, and at once when the driver asks for a start (stopPulse() wakes it too): the driver counts the
        // app as gone after 2 s without a pulse.
        uint32_t seen = b->startRequests.load(std::memory_order_acquire);
        while (pulsing_.load(std::memory_order_relaxed)) {
            b->appPulseHost.store(mach_absolute_time(), std::memory_order_release);
            os_sync_wait_on_address_with_timeout(&b->startRequests, seen, sizeof(uint32_t), OS_SYNC_WAIT_ON_ADDRESS_SHARED,
                                                 OS_CLOCK_MACH_ABSOLUTE_TIME, 500'000'000);
            const uint32_t now = b->startRequests.load(std::memory_order_acquire);
            if (now != seen && pulsing_.load(std::memory_order_relaxed) && onStartRequest) onStartRequest();
            seen = now;
        }
    });
}

void DriverLink::stopPulse() {
    pulsing_ = false;
    if (block_) os_sync_wake_by_address_all(&block_->startRequests, sizeof(uint32_t), OS_SYNC_WAKE_BY_ADDRESS_SHARED);
    if (pulse_.joinable()) pulse_.join();
}

bool DriverLink::driverHolding() const {
    if (!block_) return false;
    static mach_timebase_info_data_t tb = [] { mach_timebase_info_data_t t; mach_timebase_info(&t); return t; }();
    const uint64_t now = mach_absolute_time();
    const uint64_t pulse = block_->driverPulseHost.load(std::memory_order_acquire);
    return pulse != 0 && now >= pulse && double(now - pulse) * double(tb.numer) / double(tb.denom) < 1.5e9;
}

void DriverLink::publishClock(double sample, uint64_t host, double ticksPerFrame) {
    auto& b = *block_;
    uint32_t s = b.anchorSeq.load(std::memory_order_relaxed);
    b.anchorSeq.store(s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    b.anchorSampleBits.store(bitsOf(sample), std::memory_order_relaxed);
    b.anchorHost.store(host, std::memory_order_relaxed);
    b.ticksPerFrameBits.store(bitsOf(ticksPerFrame), std::memory_order_relaxed);
    b.anchorSeq.store(s + 2, std::memory_order_release);
    b.heartbeatHost.store(mach_absolute_time(), std::memory_order_release);
}

}  // namespace zh::link
