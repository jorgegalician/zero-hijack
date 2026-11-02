#pragma once

#include <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Chain.h"
#include "common/Error.h"
#include "Latency.h"
#include "Loudness.h"
#include "Monitor.h"
#include "SideOutput.h"
#include "link/DriverLink.h"

namespace zh::engine {

enum class State { Stopped, NoDriver, DriverBusy, NoDevice, Running };

// Devices are identified by their CoreAudio UID, which survives renames and tells two units of one model apart; names are
// only for display (and to migrate a state saved by an older version).
struct Config {
    std::string deviceUID;         // the output; "" until one is chosen (the app resolves it before starting)
    int mainOut = 0;               // first channel (0-based) of the pair that carries the processed signal
    bool analyzerEnabled = false;  // unprocessed copy, taken before any plugin: opt-in, it goes to channels the user chose
    int analyzerOut = 2;           // first channel (0-based) of the analyzer pair
    uint32_t readDelay = 0;        // extra frames the ring read is held back (0 = tightest)
    uint32_t bufferFrames = 0;     // interface IO buffer to request while running; 0 = leave the device as it is
    bool bufferRelaxed = false;    // not saved: ask for a larger buffer (512) for now, no latency-sensitive app is playing
    std::string analyzerDeviceUID; // device for the unprocessed copy; "" = the same as the main output
};

// An output device as the system lists it.
struct OutputDevice {
    std::string uid, name;
    uint32_t channels = 0;
    uint32_t transport = 0;        // kAudioDeviceTransportType*
    bool builtIn = false;
    explicit operator bool() const { return !uid.empty(); }
};

struct DeviceInfo {
    std::string uid, name;
    uint32_t transport = 0;        // kAudioDeviceTransportType*
    double sampleRate = 48000;
    uint32_t bufferFrames = 0;
    uint32_t outChannels = 0;
    uint32_t latency = 0, safetyOffset = 0, streamLatency = 0;   // output scope, as the device declares them
    bool bluetooth = false;
};

struct Meters {
    std::atomic<float> inL{0.f}, inR{0.f}, outL{0.f}, outR{0.f};   // sample peak since last read (linear)
    std::atomic<float> lufsIn{-200.f}, lufsOut{-200.f};            // windowed loudness (3 s by default), -200 = silence
    std::atomic<uint64_t> lufsAsked{0};                            // host time of the last askLoudness(); the meters sleep without it
    void askLoudness() { lufsAsked.store(mach_absolute_time(), std::memory_order_relaxed); }
    std::atomic<float> panelOut{0.f}, iconL{0.f}, iconR{0.f};                              // same output peak, read separately by the menu-bar panel
};

struct Health {
    std::atomic<uint64_t> cycles{0};
    std::atomic<uint64_t> late{0};     // callbacks where the driver had not delivered the frames yet
    std::atomic<uint64_t> silent{0};
    std::atomic<uint64_t> signalCycles{0};   // callbacks that carried audible input (diagnostics)
    std::atomic<int64_t> minMargin{INT64_MAX};     // diagnostics: reset whenever /status is read
    std::atomic<int64_t> tuneMargin{INT64_MAX};    // used by the safety auto-tuner
    std::atomic<uint64_t> maxCallbackNs{0};
};

// The whole real-time path: one IOProc on the interface, reading the driver's ring at the interface's own
// sample times, running the plugin chain and writing the configured output pairs.
class Engine {
public:
    Engine();
    ~Engine();

    static constexpr int kMaxBlock = 4096;
    static constexpr int kMaxRoutedInputs = 16;

    // Locates the interface and returns its current sample rate; 0 if absent. Plugins must be prepared
    // with this rate before start().
    double probeDevice();

    // Non-intrusive checks used to decide whether a running engine still matches reality.
    double queryDeviceRate() const;   // 0 if the interface is gone
    bool driverPresent() const { return driverDevice() != kAudioObjectUnknown; }
    double runningRate() const { return rate_; }

    // Starts audio. On failure returns what went wrong and state() says in which part.
    Error start();
    void stop();

    // Idle: while no app plays into the driver the IOProc is stopped (the interface, a Bluetooth link and coreaudiod can
    // sleep) and started again the moment one does. The driver, the shared block and the plug-ins stay as they are.
    // Message thread. resumeIO() returns false when the device would not start: restart the engine then.
    bool paused() const { return paused_.load(std::memory_order_relaxed); }
    void pauseIO();
    bool resumeIO();
    // Some process has the Zero Hijack device open for output (true when the device cannot be asked).
    bool driverRunningSomewhere() const;
    // Called from a HAL thread when that changes; hop threads before using it.
    std::function<void()> onActivityEvent;
    // Called from a HAL thread when the device's volume or the driver's volume control moved (the keys, the device's buttons).
    std::function<void()> onVolumeEvent;

    State state() const { return state_.load(); }
    DeviceInfo deviceInfo() const;
    void setConfig(const Config& c);
    // Length of the loudness window in 100 ms blocks (30 = 3 s); applied on the next audio cycle.
    // Loudness match of the whole monitor chain, as Slot::matchState does for one plug-in: ask (1), the audio thread
    // measures over Slot::kMatchBlocks blocks (2); stop with 0.
    struct ChainMatch { float progress = 0.f, inLufs = -200.f, outLufs = -200.f; };
    void startChainMatch() { chainMatchState_.store(1); }
    void stopChainMatch() { chainMatchState_.store(0); }
    ChainMatch chainMatch() const {
        return {float(chainMatchFilled_.load()) / float(Slot::kMatchBlocks), chainMatchIn_.load(), chainMatchOut_.load()};
    }
    void setLoudnessBlocks(int n) { loudBlocks_.store(n, std::memory_order_relaxed); }
    // Message thread. The audio thread empties the loudness window on its next block.
    void resetLoudness(bool input, bool output) {
        const int bits = (input ? 1 : 0) | (output ? 2 : 0);
        if (bits) resetLoudness_.fetch_or(bits, std::memory_order_release);
    }
    Config config() const;

    void publishChain(std::shared_ptr<Chain> chain);

    HostPlayHead& playHead() { return playHead_; }
    Meters& meters() { return meters_; }

    // Isolated listening on the main output (never persisted: it always starts off). Any thread.
    void setMonitor(MonChannel ch, MonBand band) {
        monChannel_.store(int(ch), std::memory_order_relaxed);
        monBand_.store(int(band), std::memory_order_relaxed);
    }
    MonChannel monitorChannel() const { return MonChannel(monChannel_.load(std::memory_order_relaxed)); }
    MonBand monitorBand() const { return MonBand(monBand_.load(std::memory_order_relaxed)); }
    // Crossover frequencies between the five bands, ascending. Applied by the audio thread at its next block.
    void setMonitorEdges(const double edgesHz[4]) {
        for (int i = 0; i < 4; ++i) edgeHz_[i].store(edgesHz[i], std::memory_order_relaxed);
        edgeVersion_.fetch_add(1, std::memory_order_release);
    }
    Health& health() { return health_; }
    const Health& health() const { return health_; }


    // Master volume and mute: the driver's volume control (volume keys, macOS' slider), applied after the chain.
    // The value lives in the driver; reading comes from the shared block, writing goes through the HAL so every
    // client (and the volume keys' on-screen display) sees the same thing. Message thread for the setters.
    float masterVolume() const;   // 0..1 scalar, as the slider shows it
    bool driverLinked() const { return link_.block() != nullptr; }   // the driver's shared block is there
    bool masterMuted() const;
    void setMasterVolume(float scalar);
    void setMasterMuted(bool muted);
    // When the output device has a volume of its own (AirPods, speakers, HDMI...) the slider IS that volume: it can go
    // up as well as down, and the device's buttons move it. The driver's control is kept equal to it (so the volume keys
    // and macOS' slider keep working) and no digital gain is applied. Devices without one (most interfaces) keep the
    // digital volume, which can only attenuate.
    bool masterIsHardware() const { return hwMode_.load(std::memory_order_relaxed); }
    // Message thread, a few times a second: follows the device's buttons and the volume keys. `policy`: 0 automatic (the
    // device's own volume where it is trustworthy), 1 always the device's, 2 digital only.
    void syncVolume(int policy);
    // Which pair of this interface the volume keys move. -1 keeps them on the listening pair. Message thread.
    void setVolumeKeysPair(int pair);

    // Global bypass: every plugin is skipped (with its latency) without touching which ones are active. Any thread.
    void setBypass(bool on) { bypass_.store(on, std::memory_order_relaxed); }
    bool bypass() const { return bypass_.load(std::memory_order_relaxed); }

    // Per-app gain, applied by the driver to each client before it mixes them, and the lane of an app with a chain of its
    // own (the driver keeps it out of the mix; the engine runs Chain::lanes[lane] on it and adds it back). Message thread.
    // Processes not listed play at unity, into the mix.
    struct AppRoute { int pid = 0; float gain = 1.f; int lane = -1; };
    void setAppRoutes(const std::vector<AppRoute>& routes);
    // Peak of each client process since the last call (linear), as the driver measured it after its gain.
    std::vector<std::pair<int, float>> takeAppPeaks();

    // Size of the chunks the driver is being asked to mix per cycle (set by the smallest client buffer).
    uint32_t driverCycleFrames() const { auto* b = link_.block(); return b ? b->lastCycleFrames.load() : 0; }

    // The driver's safety offset is the lead it needs over the interface so frames arrive in time. It grows with the
    // interface buffer (the interface reads a whole buffer at once, well ahead of when it plays it).
    static uint32_t safetyFor(uint32_t interfaceBuffer) { return latency::safetyFor(interfaceBuffer); }
    // Safety offset to start with on the next start(): a value learnt for that device (0 = estimate it).
    void setLearntSafety(uint32_t frames) { learntSafety_ = frames; }
    // The estimate for the running device: what start() used when nothing was learnt, and the base for the tuner.
    uint32_t estimatedSafety() const { return estimate_; }
    uint32_t tunerBound() const { return tunerBound_; }   // the most the auto-tuner may ask for on this device
    uint32_t tunerFloor() const { return tunerFloor_; }   // the least it may cut to
    uint32_t driverSafety() const { auto* b = link_.block(); return b ? b->appliedSafety.load() : 0; }
    uint32_t requestedDriverSafety() const { auto* b = link_.block(); return b ? b->requestedSafety.load() : 0; }
    void requestDriverSafety(uint32_t frames) { if (auto* b = link_.block()) b->requestedSafety.store(frames, std::memory_order_release); }

    // Frames the driver adds on top of playing straight into the interface.
    uint32_t driverAddedFrames() const;

    // Called from a HAL thread when devices come, go or change rate/buffer; hop threads before using it.
    std::function<void()> onDeviceEvent;

    // System default output device helpers.
    bool driverIsDefaultOutput() const;
    bool takeDefaultOutput();
    void restoreDefaultOutput();

    AudioObjectID driverDevice() const;
    float masterVolumeFromDriver() const;
    bool deviceLevel(float& v) const;
    void setDeviceLevel(float v);

    // Every output device the system has right now, except Zero Hijack's own.
    static std::vector<OutputDevice> outputDevices();
    // Every device with input channels, except Zero Hijack's own; `channels` counts inputs.
    static std::vector<OutputDevice> inputDevices();
    static bool deviceAvailable(const std::string& uid);
    static OutputDevice deviceForUID(const std::string& uid);   // empty when absent
    // A device that is the end of the line (the Mac's speakers or headphone jack, Bluetooth, AirPlay, a display), has one
    // stereo pair and a volume of its own: its strip's fader is that volume. Interfaces keep theirs: it is their mixer.
    // The volume is the device's scalar (0..1), what macOS' slider and the device's buttons move: a Bluetooth device's "dB"
    // is a straight line over its range and reads back 0 dB whatever the level.
    static bool hasOwnVolume(const std::string& uid);
    static float ownVolume(const std::string& uid);
    static void setOwnVolume(const std::string& uid, float scalar);
    static float ownVolumeAtDb(const std::string& uid, float db);   // where `db` sits on the device's own curve
    static std::string uidForName(const std::string& name);     // migration of old states: exact name, then a part of it
    static uint32_t outputChannels(const std::string& uid);     // 0 if there is no such device
    // Common rates the device accepts, ascending; empty if there is no such device.
    static std::vector<double> sampleRates(const std::string& uid);
    // Asks the device to run at `rate`. The rate listener then restarts the engine at it.
    static std::vector<uint32_t> bufferSizes(const std::string& uid);   // buffer sizes the device accepts
    static bool choosesOwnBuffer(uint32_t transport);   // Bluetooth, AirPlay: the engine never asks them for a buffer
    static bool setSampleRate(const std::string& uid, double rate);
    static double currentRate(const std::string& uid);          // 0 if there is no such device
    // What the system plays through right now, unless that is Zero Hijack itself.
    static OutputDevice systemDefaultOutput();
    // Best physical output to fall back on: the built-in one, else the first that has stereo.
    static OutputDevice fallbackOutput();
    // The driver's hold on the shared block is alive (false after a coreaudiod restart or when another client took it).
    bool driverHolding() const { return link_.driverHolding(); }
    uint32_t driverOwnerUid() const { return link_.ownerUid(); }

    // The unprocessed copy is going out on its own device right now.
    bool analyzerOnSideDevice() const { return sideOn_.load(); }
    void startSide();   // message thread: (re)opens the copy's own device when the config asks for one
    // Message thread, engine running: a started output on another device's pair for an OutputPath; null when the device
    // is absent, is the main one, or would not start.
    std::shared_ptr<SideOutput> openSideOutput(const std::string& uid, int firstChannel);
    // The same for a hardware input feeding an InputPath; null when absent or it would not start.
    std::shared_ptr<SideInput> openSideInput(const std::string& uid, int firstChannel, bool mono = false);

private:
    struct OutBuf { uint32_t buffer = 0, offset = 0, stride = 1; };

    static OSStatus ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*,
                           AudioBufferList*, const AudioTimeStamp*, void*);
    static OSStatus hardwareListener(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void*);
    static OSStatus volumeListener(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void*);
    static OSStatus activityListener(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void*);
    void process(AudioBufferList* out, const AudioTimeStamp* outTime);
    void runSlots(const std::vector<SlotPtr>& slots, float* l, float* r, int frames, bool bypass);
    void addListeners();
    void removeListeners();
    bool setDriverRate(double rate);   // true once the driver reports `rate`

    link::DriverLink link_;
    std::atomic<State> state_{State::Stopped};
    mutable std::mutex mutex_;   // protects config_ and info_ against the message thread
    Config config_;
    DeviceInfo info_;
    AudioObjectID device_ = kAudioObjectUnknown;
    // Volume sync (message thread), see syncVolume().
    enum class VolKind { None, Main, Channels };
    AudioObjectID volDevice_ = kAudioObjectUnknown;
    VolKind volKind_ = VolKind::None;
    AudioObjectPropertyElement volElem_ = 0;
    int volPolicy_ = -1, volPair_ = -1;
    float lastDriverVol_ = -1.f, lastDeviceVol_ = -1.f;
    std::atomic<bool> hwMode_{false};
    std::atomic<float> hwVolume_{1.f};
    AudioDeviceIOProcID proc_ = nullptr;
    std::vector<OutBuf> outMap_;
    bool mono_ = false;                 // the output has a single channel: the mix goes out as mono
    AudioObjectID previousDefault_ = kAudioObjectUnknown;
    bool listenersOn_ = false;
    struct VolListen { AudioObjectID obj; AudioObjectPropertyAddress addr; };
    std::vector<VolListen> volListeners_;
    AudioObjectID activityDev_ = kAudioObjectUnknown;   // the driver device the activity listener is on
    std::atomic<bool> paused_{false};

    // Config mirrored for the audio thread.
    std::atomic<int> mainOut_{0}, analyzerOut_{4};
    std::atomic<int> keysPair_{-1};          // -1: volume keys follow mainOut_. Else that pair of this interface.
    std::atomic<uint32_t> keysGen_{0};       // bumped when the keys move to another strip, so the ramp starts clean
    uint32_t appliedKeysGen_ = 0;            // audio thread: the keysGen_ already snapped
    std::atomic<bool> analyzerOn_{true};
    std::atomic<uint32_t> readDelay_{0};
    std::atomic<int> loudBlocks_{30};
    std::atomic<int> chainMatchState_{0}, chainMatchFilled_{0};
    std::atomic<float> chainMatchIn_{-200.f}, chainMatchOut_{-200.f};
    ShortTermLoudness matchIn_, matchOut_;   // audio thread only

    // Chain handoff: control thread swaps the pointer, then waits briefly for the audio thread to leave the old one. A chain
    // the audio thread is still in stays in owned_ (retired) until a later publish finds it free.
    std::atomic<const Chain*> current_{nullptr};
    std::atomic<const Chain*> inUse_{nullptr};
    std::vector<std::shared_ptr<Chain>> owned_;
    std::mutex chainMutex_;

    // Audio-thread scratch.
    std::vector<float> mainL_, mainR_, rawL_, rawR_, laneL_, laneR_, pathL_, pathR_;
    std::vector<float> inStoreL_, inStoreR_;   // kMaxRoutedInputs captures, so each output can take its own send
    bool wasRunning_ = false;          // margin readings are meaningless right after the driver (re)starts
    int64_t prevWriteEnd_ = 0, settleFrames_ = 0;
    double rate_ = 48000;
    double nominalTpf_ = 0, nsPerTick_ = 1;
    bool haveFirst_ = false;
    double firstSample_ = 0;
    uint64_t firstHost_ = 0, lastPublish_ = 0, publishEvery_ = 0;

    // The audio workgroup of the interface's IO thread, handed to the plug-ins so their own real-time worker threads can join
    // it (on Apple Silicon a multithreaded plug-in outside the workgroup is scheduled badly at small buffers).
    juce::AudioWorkgroup workgroup_;
    std::atomic<uint32_t> workgroupVersion_{0};
    void readWorkgroup();

    HostPlayHead playHead_;
    Meters meters_;
    ShortTermLoudness loudIn_, loudOut_;
    Monitor monitor_;
    std::atomic<int> monChannel_{0}, monBand_{0};
    std::atomic<bool> bypass_{false};
    SideOutput side_;
    std::atomic<bool> sideOn_{false};
    std::atomic<bool> copyHere_{true};
    float masterGain_ = 1.f;
    AudioObjectID linkedDriver_ = kAudioObjectUnknown;   // driver device the shared block was handed to
    uint32_t learntSafety_ = 0, estimate_ = 0, tunerBound_ = 0, tunerFloor_ = latency::kMinSafety;   // audio thread: current gain, ramped towards the driver's
    bool setControl(AudioClassID cls, AudioObjectPropertySelector sel, const void* data, UInt32 size);   // the copy's device is the main one: it goes out of a pair of this IOProc
    std::vector<AppRoute> appRoutes_;   // message thread; re-sent to every new driver block
    std::atomic<double> edgeHz_[4] = {{kMonitorEdges[0]}, {kMonitorEdges[1]}, {kMonitorEdges[2]}, {kMonitorEdges[3]}};
    std::atomic<uint32_t> edgeVersion_{1};   // starts at 1 so the first block always loads the stored edges
    uint32_t edgeApplied_ = 0;               // audio thread only
    uint64_t loudHoldTicks_ = 0;             // how long one askLoudness() keeps the meters running
    bool loudWasWanted_ = false;             // audio thread only
    std::atomic<int> resetLoudness_{0};      // bit 0 input, bit 1 output; the audio thread consumes it
    Health health_;
};

}  // namespace zh::engine
