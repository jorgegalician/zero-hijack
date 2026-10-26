#pragma once

#include <CoreAudio/CoreAudio.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

#include "common/Error.h"

namespace zh::engine {

// A stereo pair on another output device, fed from the main audio thread: used to send the unprocessed copy to an
// analyser on the interface while listening on something else (AirPods, speakers). The two devices run on separate
// clocks, so the copy is resampled continuously, with the ratio nudged to keep the buffer between them half full.
// It is not sample-accurate with what you hear, which an analyser does not need.
class SideOutput {
public:
    ~SideOutput() { stop(); }

    // Message thread. Returns no error on success.
    Error start(AudioObjectID device, int firstChannel, double sourceRate);
    void stop();
    bool running() const { return proc_ != nullptr; }

    // Main audio thread: append frames of the copy.
    void push(const float* l, const float* r, int frames) {
        if (!running()) return;
        uint64_t w = written_.load(std::memory_order_relaxed);
        for (int i = 0; i < frames; ++i, ++w) {
            const size_t k = size_t(w & kMask) * 2;
            ring_[k] = l[i];
            ring_[k + 1] = r[i];
        }
        written_.store(w, std::memory_order_release);
    }

private:
    static constexpr uint64_t kFrames = 1u << 15, kMask = kFrames - 1;
    struct OutBuf { uint32_t buffer = 0, offset = 0, stride = 1; };

    static OSStatus ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*, AudioBufferList* out,
                           const AudioTimeStamp*, void* self) {
        static_cast<SideOutput*>(self)->render(out);
        return noErr;
    }

    void render(AudioBufferList* out) {
        for (UInt32 b = 0; b < out->mNumberBuffers; ++b) std::fill_n(static_cast<float*>(out->mBuffers[b].mData), out->mBuffers[b].mDataByteSize / sizeof(float), 0.f);
        if (outMap_.size() < size_t(first_) + 2) return;
        const OutBuf a = outMap_[size_t(first_)], c = outMap_[size_t(first_) + 1];
        const UInt32 frames = out->mBuffers[a.buffer].mDataByteSize / sizeof(float) / a.stride;
        auto* pl = static_cast<float*>(out->mBuffers[a.buffer].mData) + a.offset;
        auto* pr = static_cast<float*>(out->mBuffers[c.buffer].mData) + c.offset;

        const uint64_t w = written_.load(std::memory_order_acquire);
        const double target = double(targetFill_);
        if (!primed_) {
            if (double(w) < target) return;   // wait until there is a cushion
            pos_ = double(w) - target;
            primed_ = true;
        }
        double fill = double(w) - pos_;
        if (fill < 2.0 || fill > double(kFrames) - 4096.0) {   // ran dry or fell far behind: start over from the cushion
            pos_ = std::max(0.0, double(w) - target);
            fill = double(w) - pos_;
            if (fill < 2.0) return;
        }
        // Gentle proportional correction of the clock ratio (at most ±0.5 %).
        const double correction = std::clamp((fill - target) / target * 0.002, -0.005, 0.005);
        const double step = ratio_ * (1.0 + correction);
        for (UInt32 f = 0; f < frames; ++f) {
            const uint64_t i = uint64_t(pos_);
            if (i + 1 >= w) break;
            const float t = float(pos_ - double(i));
            const size_t k0 = size_t(i & kMask) * 2, k1 = size_t((i + 1) & kMask) * 2;
            pl[size_t(f) * a.stride] = ring_[k0] + (ring_[k1] - ring_[k0]) * t;
            pr[size_t(f) * c.stride] = ring_[k0 + 1] + (ring_[k1 + 1] - ring_[k0 + 1]) * t;
            pos_ += step;
        }
    }

    std::vector<float> ring_ = std::vector<float>(kFrames * 2, 0.f);
    std::atomic<uint64_t> written_{0};
    AudioObjectID device_ = kAudioObjectUnknown;
    AudioDeviceIOProcID proc_ = nullptr;
    std::vector<OutBuf> outMap_;
    int first_ = 0;
    // Output thread only.
    double pos_ = 0, ratio_ = 1;
    bool primed_ = false;
    uint64_t targetFill_ = 2048;
};

}  // namespace zh::engine
