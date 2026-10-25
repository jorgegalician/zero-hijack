#include "DriverLink.h"

#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <servers/bootstrap.h>
#include <unistd.h>

#include <cstring>

namespace zh::link {

namespace {
uint64_t bitsOf(double d) {
    uint64_t b;
    std::memcpy(&b, &d, sizeof b);
    return b;
}
}  // namespace

DriverLink::~DriverLink() { detach(); }

std::string DriverLink::attach() {
    detach();
    size_ = mach_vm_round_page(sizeof(shared::Block));
    mach_vm_address_t addr = 0;
    if (mach_vm_allocate(mach_task_self(), &addr, size_, VM_FLAGS_ANYWHERE) != KERN_SUCCESS)
        return "no se pudo reservar la memoria compartida";
    block_ = reinterpret_cast<shared::Block*>(addr);
    block_->magic = shared::kMagic;
    block_->version = shared::kVersion;
    block_->ringFrames = shared::kRingFrames;
    block_->channels = shared::kChannels;

    memory_object_size_t entrySize = size_;
    if (mach_make_memory_entry_64(mach_task_self(), &entrySize, addr, VM_PROT_READ | VM_PROT_WRITE, &entry_,
                                  MACH_PORT_NULL) != KERN_SUCCESS) {
        detach();
        return "mach_make_memory_entry_64 falló";
    }

    mach_port_t service = MACH_PORT_NULL;
    if (bootstrap_look_up(bootstrap_port, shared::kServiceName, &service) != KERN_SUCCESS) {
        detach();
        return "el driver Zero Hijack no está instalado (o coreaudiod no lo ha cargado)";
    }

    shared::AttachMessage m{};
    m.header.msgh_bits = MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
    m.header.msgh_size = sizeof m;
    m.header.msgh_remote_port = service;
    m.body.msgh_descriptor_count = 1;
    m.memory.name = entry_;
    m.memory.disposition = MACH_MSG_TYPE_COPY_SEND;
    m.memory.type = MACH_MSG_PORT_DESCRIPTOR;
    m.magic = shared::kMagic;
    m.size = uint32_t(size_);
    kern_return_t kr = mach_msg(&m.header, MACH_SEND_MSG, sizeof m, 0, MACH_PORT_NULL, 2000, MACH_PORT_NULL);
    mach_port_deallocate(mach_task_self(), service);
    if (kr != KERN_SUCCESS) {
        detach();
        return std::string("no se pudo enviar el bloque al driver: ") + mach_error_string(kr);
    }
    for (int i = 0; i < 200; ++i) {
        if (block_->driverAttached.load(std::memory_order_acquire)) return {};
        usleep(10'000);
    }
    detach();
    return "el driver no confirmó la conexión";
}

void DriverLink::detach() {
    if (block_ && entry_ != MACH_PORT_NULL) {
        // A message with no memory tells the driver to let go of the block.
        mach_port_t service = MACH_PORT_NULL;
        if (bootstrap_look_up(bootstrap_port, shared::kServiceName, &service) == KERN_SUCCESS) {
            shared::AttachMessage m{};
            m.header.msgh_bits = MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
            m.header.msgh_size = sizeof m;
            m.header.msgh_remote_port = service;
            m.body.msgh_descriptor_count = 1;
            m.memory.name = MACH_PORT_NULL;
            m.memory.disposition = MACH_MSG_TYPE_COPY_SEND;
            m.memory.type = MACH_MSG_PORT_DESCRIPTOR;
            m.magic = shared::kMagic;
            m.size = 0;
            mach_msg(&m.header, MACH_SEND_MSG, sizeof m, 0, MACH_PORT_NULL, 500, MACH_PORT_NULL);
            mach_port_deallocate(mach_task_self(), service);
            usleep(150'000);   // let the driver drop its mapping before ours goes away
        }
    }
    if (entry_ != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), entry_);
    entry_ = MACH_PORT_NULL;
    if (block_) mach_vm_deallocate(mach_task_self(), reinterpret_cast<mach_vm_address_t>(block_), size_);
    block_ = nullptr;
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
