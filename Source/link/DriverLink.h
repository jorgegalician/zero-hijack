#pragma once

#include <string>

#include "shared/ZHShared.h"

namespace zh::link {

// App side of the driver connection: owns the shared block and tells the driver about it.
class DriverLink {
public:
    ~DriverLink();

    // Empty string on success. Fails if the driver is not installed or does not answer.
    std::string attach();
    void detach();

    shared::Block* block() const { return block_; }

    // Publish the model of the output device's clock: at `sample` the device is at `host` (mach ticks) and
    // advances one frame every `ticksPerFrame`. Safe on the audio thread.
    void publishClock(double sample, uint64_t host, double ticksPerFrame);
    void bumpEpoch() { block_->epoch.fetch_add(1, std::memory_order_relaxed); }

private:
    shared::Block* block_ = nullptr;
    uint64_t size_ = 0;
    mach_port_t entry_ = MACH_PORT_NULL;
};

}  // namespace zh::link
