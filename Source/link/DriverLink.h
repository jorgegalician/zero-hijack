#pragma once

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "common/Error.h"
#include "shared/ZHShared.h"

namespace zh::link {

// App side of the driver connection: owns the shared block and tells the driver about it.
class DriverLink {
public:
    ~DriverLink();

    // Hands a fresh block to the driver and waits for its answer. Errors: NoDriver (service not registered),
    // DriverNoReply (an older driver that cannot answer), DriverOutdated, DriverBusy (see ownerUid()), DriverRefused.
    Error attach();
    void detach();

    shared::Block* block() const { return block_; }
    uint32_t ownerUid() const { return ownerUid_; }   // after a DriverBusy: the user that has the driver

    // Publish the model of the output device's clock: at `sample` the device is at `host` (mach ticks) and
    // advances one frame every `ticksPerFrame`. Safe on the audio thread.
    void publishClock(double sample, uint64_t host, double ticksPerFrame);
    void bumpEpoch() { block_->epoch.fetch_add(1, std::memory_order_relaxed); }

    // The driver stamps the block a few times a second while it holds it. False when it stopped: the driver was
    // restarted or another client took it over, and the block has to be handed over again.
    bool driverHolding() const;

private:
    void startPulse();
    void stopPulse();

    shared::Block* block_ = nullptr;
    uint64_t size_ = 0;
    mach_port_t entry_ = MACH_PORT_NULL;
    uint32_t ownerUid_ = 0;
    std::thread pulse_;
    std::atomic<bool> pulsing_{false};
    std::mutex pulseMutex_;
    std::condition_variable pulseWake_;   // stopPulse() cuts the wait short
};

}  // namespace zh::link
