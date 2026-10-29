#pragma once

#include <CoreAudio/CoreAudio.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include "common/Error.h"

namespace zh::engine {

// A stereo pair (or a mono channel, doubled) from a hardware input, captured on the device's own IOProc and pulled by
// the main audio thread. The mirror of SideOutput: the two clocks differ, so reads are resampled, with the ratio nudged
// to keep the buffer between them half full.
class SideInput {
public:
    ~SideInput() { stop(); }

    // Message thread. `firstChannel` 0-based; a device with one channel is taken as mono. No error on success.
    Error start(AudioObjectID device, int firstChannel, double engineRate, bool mono = false);
    void stop();
    bool running() const { return proc_ != nullptr; }

    // Main audio thread: `frames` frames at the engine's rate. Silence until the cushion fills.
    void pull(float* l, float* r, int frames) {
        std::fill_n(l, frames, 0.f);
        std::fill_n(r, frames, 0.f);
        if (!running()) return;
        const uint64_t w = written_.load(std::memory_order_acquire);
        const double target = double(targetFill_);
        if (!primed_) {
            if (double(w) < target) return;
            pos_ = double(w) - target;
            primed_ = true;
        }
        double fill = double(w) - pos_;
        if (fill < 2.0 || fill > double(kFrames) - 4096.0) {
            pos_ = std::max(0.0, double(w) - target);
            fill = double(w) - pos_;
            if (fill < 2.0) return;
        }
        const double correction = std::clamp((fill - target) / target * 0.002, -0.005, 0.005);
        const double step = ratio_ * (1.0 + correction);
        for (int f = 0; f < frames; ++f) {
            const uint64_t i = uint64_t(pos_);
            if (i + 1 >= w) break;
            const float t = float(pos_ - double(i));
            const size_t k0 = size_t(i & kMask) * 2, k1 = size_t((i + 1) & kMask) * 2;
            l[f] = ring_[k0] + (ring_[k1] - ring_[k0]) * t;
            r[f] = ring_[k0 + 1] + (ring_[k1 + 1] - ring_[k0 + 1]) * t;
            pos_ += step;
        }
    }

private:
    static constexpr uint64_t kFrames = 1u << 15, kMask = kFrames - 1;
    struct InBuf { uint32_t buffer = 0, offset = 0, stride = 1; };

    static OSStatus ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp*, AudioBufferList*,
                           const AudioTimeStamp*, void* self) {
        static_cast<SideInput*>(self)->capture(in);
        return noErr;
    }

    void capture(const AudioBufferList* in) {
        if (!in || inMap_.empty()) return;
        const InBuf a = inMap_[size_t(first_)], c = inMap_[size_t(second_)];
        if (a.buffer >= in->mNumberBuffers || c.buffer >= in->mNumberBuffers) return;
        const UInt32 frames = in->mBuffers[a.buffer].mDataByteSize / sizeof(float) / a.stride;
        const auto* pl = static_cast<const float*>(in->mBuffers[a.buffer].mData) + a.offset;
        const auto* pr = static_cast<const float*>(in->mBuffers[c.buffer].mData) + c.offset;
        uint64_t w = written_.load(std::memory_order_relaxed);
        for (UInt32 f = 0; f < frames; ++f, ++w) {
            const size_t k = size_t(w & kMask) * 2;
            ring_[k] = pl[size_t(f) * a.stride];
            ring_[k + 1] = pr[size_t(f) * c.stride];
        }
        written_.store(w, std::memory_order_release);
    }

    std::vector<float> ring_ = std::vector<float>(kFrames * 2, 0.f);
    std::atomic<uint64_t> written_{0};
    AudioObjectID device_ = kAudioObjectUnknown;
    AudioDeviceIOProcID proc_ = nullptr;
    std::vector<InBuf> inMap_;
    int first_ = 0, second_ = 1;
    // Main audio thread only.
    double pos_ = 0, ratio_ = 1;
    bool primed_ = false;
    uint64_t targetFill_ = 2048;
};

}  // namespace zh::engine
