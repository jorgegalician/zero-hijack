#pragma once

#include <CoreAudio/CoreAudio.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

// Global process tap + private aggregate device, driven by the output device's clock.
// All of macOS' tap API lives behind this header so an OS change touches one module.
namespace zh::capture {

struct Config {
    std::string outputDeviceUID;   // sub-device: clock source and output destination
    bool muteOriginal = true;      // silence the tapped apps' own output (we replay it)
    bool excludeSelf = true;       // keep our own output out of the tap (feedback guard)
    bool deviceTap = false;        // tap only what is routed to outputDeviceUID, instead of a global mix
    uint32_t bufferFrames = 0;     // requested IO buffer for the aggregate; 0 = follow the device
};

struct Cycle {
    const AudioBufferList* in;
    AudioBufferList* out;
    uint32_t frames;
    const AudioTimeStamp* inTime;
    const AudioTimeStamp* outTime;
    uint32_t tapBuffer;            // index into `in` of the tap's interleaved float32 stream
    uint32_t tapChannels;
};

// Runs on the HAL IO thread: no allocation, no locks, no logging.
using RenderFn = void (*)(void* ctx, const Cycle& cycle);

struct OutChannel {
    uint32_t buffer = 0;
    uint32_t offset = 0;           // channel offset inside that buffer
    uint32_t stride = 0;           // channels per frame in that buffer
};

struct Info {
    double sampleRate = 0;
    uint32_t bufferFrames = 0;
    uint32_t subDeviceBufferFrames = 0;               // the physical device's own setting
    uint32_t deviceLatency = 0, safetyOffset = 0;      // aggregate, output scope
    uint32_t inLatency = 0, inSafetyOffset = 0;        // aggregate, input scope
    uint32_t outChannels = 0, inChannels = 0;
    uint32_t tapChannels = 0;
    std::string deviceName;
};

struct Stats {
    std::atomic<uint64_t> cycles{0};
    std::atomic<uint64_t> frames{0};
    std::atomic<uint64_t> discontinuities{0};   // gap or overlap in the input sample clock
    std::atomic<uint64_t> overruns{0};          // callback took longer than the buffer lasts
    std::atomic<uint32_t> maxLoadPermille{0};   // worst callback time / buffer duration
    std::atomic<float> peak[2]{{0.f}, {0.f}};   // tap peak since last read, per channel
};

class TapSession {
public:
    ~TapSession();

    // Returns an empty string on success, a human-readable error otherwise.
    std::string start(const Config& cfg, RenderFn fn, void* ctx);
    // start() leaves the callback silent; arm() lets `fn` run once the caller's state is ready.
    void arm() { running_.store(true, std::memory_order_release); }
    void stop();

    const Info& info() const { return info_; }
    Stats& stats() { return stats_; }
    OutChannel outChannel(uint32_t globalChannel) const;
    bool selfExcluded() const { return selfExcluded_; }

    // Device lookup helpers (HAL, no tap involved).
    static std::string findDeviceUID(const std::string& nameSubstring, std::string* foundName = nullptr);
    static std::string defaultOutputUID(std::string* name = nullptr);

private:
    static OSStatus ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*,
                           AudioBufferList*, const AudioTimeStamp*, void*);
    void teardown();

    AudioObjectID tap_ = kAudioObjectUnknown;
    AudioObjectID aggregate_ = kAudioObjectUnknown;
    AudioDeviceIOProcID procID_ = nullptr;
    void* tapDescription_ = nullptr;   // retained CATapDescription (opaque to C++ callers)
    RenderFn fn_ = nullptr;
    void* ctx_ = nullptr;
    Info info_;
    Stats stats_;
    std::vector<OutChannel> outMap_;
    uint32_t tapBuffer_ = 0;
    double ticksToNs_ = 1.0;
    double lastEndSample_ = -1;
    bool selfExcluded_ = false;
    std::atomic<bool> running_{false};
};

}  // namespace zh::capture
