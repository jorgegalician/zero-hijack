#include "Engine.h"

#include <mach/mach_time.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

namespace zh::engine {

namespace {

constexpr const char* kDriverUID = "com.zerohijack.device";
constexpr uint32_t kDriverSafetyOffset = 96;   // what the driver declares until the app asks for another value
constexpr uint32_t kGuardFrames = 24;          // margin kept between when frames arrive and when the interface needs them
constexpr uint32_t kAssumedCycle = 64;         // driver chunk size assumed when sizing the safety offset (smallest usual client)
constexpr uint32_t kMeasuredOffset = 30;       // measured: margin = cycle + safety - 2*buffer - 30
constexpr uint32_t kMinSafety = 48;
constexpr uint32_t kInterfaceSafetyOffsetFallback = 24;

template <typename T>
bool getProp(AudioObjectID obj, AudioObjectPropertySelector sel, T& out,
             AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    AudioObjectPropertyAddress a{sel, scope, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, &out) == noErr;
}

std::string deviceString(AudioObjectID dev, AudioObjectPropertySelector sel) {
    CFStringRef s = nullptr;
    if (!getProp(dev, sel, s) || !s) return {};
    char buf[512] = {};
    CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8);
    CFRelease(s);
    return buf;
}

std::vector<AudioObjectID> allDevices() {
    AudioObjectPropertyAddress a{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr) return {};
    std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data());
    return ids;
}

std::vector<uint32_t> outputBuffers(AudioObjectID dev) {
    AudioObjectPropertyAddress a{kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &a, 0, nullptr, &size) != noErr || size < sizeof(AudioBufferList)) return {};
    std::vector<uint8_t> raw(size);
    auto* l = reinterpret_cast<AudioBufferList*>(raw.data());
    if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, l) != noErr) return {};
    std::vector<uint32_t> r;
    for (UInt32 i = 0; i < l->mNumberBuffers; ++i) r.push_back(l->mBuffers[i].mNumberChannels);
    return r;
}

AudioObjectID findDevice(const std::string& needle, bool byUID) {
    if (byUID) {
        for (AudioObjectID id : allDevices())
            if (deviceString(id, kAudioDevicePropertyDeviceUID) == needle && !outputBuffers(id).empty()) return id;
        return kAudioObjectUnknown;
    }
    // By name: an exact match wins ("AirPods Pro" over "AirPods Pro de Jorge"), else the first that contains it.
    // Zero Hijack's own device is never the output.
    AudioObjectID partial = kAudioObjectUnknown;
    for (AudioObjectID id : allDevices()) {
        if (deviceString(id, kAudioDevicePropertyDeviceUID) == kDriverUID || outputBuffers(id).empty()) continue;
        const std::string s = deviceString(id, kAudioObjectPropertyName);
        if (s == needle) return id;
        if (partial == kAudioObjectUnknown && !needle.empty() && s.find(needle) != std::string::npos) partial = id;
    }
    return partial;
}

float peakOf(const float* x, int n) {
    float p = 0.f;
    for (int i = 0; i < n; ++i) p = std::max(p, std::fabs(x[i]));
    return p;
}

void raise(std::atomic<float>& a, float v) {
    float cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

}  // namespace

Engine::Engine() {
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    nsPerTick_ = double(tb.numer) / double(tb.denom);
    mainL_.assign(kMaxBlock, 0.f);
    mainR_.assign(kMaxBlock, 0.f);
    rawL_.assign(kMaxBlock, 0.f);
    rawR_.assign(kMaxBlock, 0.f);
}

Engine::~Engine() { stop(); }

void Engine::setConfig(const Config& c) {
    bool sideChanged;
    {
        std::lock_guard<std::mutex> g(mutex_);
        sideChanged = c.analyzerDevice != config_.analyzerDevice || c.analyzerOut != config_.analyzerOut || c.analyzerEnabled != config_.analyzerEnabled;
        config_ = c;
    }
    mainOut_.store(c.mainOut);
    analyzerOut_.store(c.analyzerOut);
    analyzerOn_.store(c.analyzerEnabled);
    readDelay_.store(c.readDelay);
    if (sideChanged && state_ == State::Running) startSide();
}

Config Engine::config() const {
    std::lock_guard<std::mutex> g(mutex_);
    return config_;
}

DeviceInfo Engine::deviceInfo() const {
    std::lock_guard<std::mutex> g(mutex_);
    return info_;
}

std::vector<std::string> Engine::outputDevices() {
    std::vector<std::string> names;
    for (AudioObjectID id : allDevices()) {
        if (deviceString(id, kAudioDevicePropertyDeviceUID) == kDriverUID || outputBuffers(id).empty()) continue;
        names.push_back(deviceString(id, kAudioObjectPropertyName));
    }
    return names;
}

bool Engine::deviceAvailable(const std::string& name) { return findDevice(name, false) != kAudioObjectUnknown; }

uint32_t Engine::outputChannels(const std::string& name) {
    const AudioObjectID dev = findDevice(name, false);
    uint32_t n = 0;
    if (dev != kAudioObjectUnknown)
        for (uint32_t c : outputBuffers(dev)) n += c;
    return n;
}

std::vector<double> Engine::sampleRates(const std::string& name) {
    const AudioObjectID dev = findDevice(name, false);
    if (dev == kAudioObjectUnknown) return {};
    AudioObjectPropertyAddress a{kAudioDevicePropertyAvailableNominalSampleRates, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &a, 0, nullptr, &size) != noErr) return {};
    std::vector<AudioValueRange> ranges(size / sizeof(AudioValueRange));
    if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, ranges.data()) != noErr) return {};
    // Devices may report continuous ranges: offer only the usual rates that fall inside them.
    std::vector<double> out;
    for (double r : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0})
        for (auto& v : ranges)
            if (r >= v.mMinimum && r <= v.mMaximum) { out.push_back(r); break; }
    return out;
}

bool Engine::setSampleRate(const std::string& name, double rate) {
    const AudioObjectID dev = findDevice(name, false);
    if (dev == kAudioObjectUnknown) return false;
    AudioObjectPropertyAddress a{kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    Float64 want = rate;
    return AudioObjectSetPropertyData(dev, &a, 0, nullptr, sizeof want, &want) == noErr;
}

std::string SideOutput::start(AudioObjectID device, int firstChannel, double sourceRate) {
    stop();
    // Run at the source's rate when the device can; the resampler covers what is left.
    AudioObjectPropertyAddress ra{kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    Float64 rate = 0;
    getProp(device, kAudioDevicePropertyNominalSampleRate, rate);
    if (rate != sourceRate) {
        Float64 want = sourceRate;
        AudioObjectSetPropertyData(device, &ra, 0, nullptr, sizeof want, &want);
        getProp(device, kAudioDevicePropertyNominalSampleRate, rate);
    }
    if (rate <= 0) return "salida de la copia sin frecuencia de muestreo";
    ratio_ = sourceRate / rate;
    UInt32 buffer = 512;
    getProp(device, kAudioDevicePropertyBufferFrameSize, buffer);
    targetFill_ = std::max<uint64_t>(1024, uint64_t(buffer) * 4);
    outMap_.clear();
    auto bufs = outputBuffers(device);
    for (uint32_t b = 0; b < bufs.size(); ++b)
        for (uint32_t c = 0; c < bufs[b]; ++c) outMap_.push_back({b, c, bufs[b]});
    if (outMap_.size() < size_t(firstChannel) + 2) return "la salida de la copia no tiene ese par";
    first_ = firstChannel;
    primed_ = false;
    device_ = device;
    if (AudioDeviceCreateIOProcID(device, &SideOutput::ioProc, this, &proc_) != noErr) { proc_ = nullptr; return "no se pudo abrir la salida de la copia"; }
    if (AudioDeviceStart(device, proc_) != noErr) {
        AudioDeviceDestroyIOProcID(device, proc_);
        proc_ = nullptr;
        return "no se pudo arrancar la salida de la copia";
    }
    return {};
}

void SideOutput::stop() {
    if (proc_) {
        AudioDeviceStop(device_, proc_);
        AudioDeviceDestroyIOProcID(device_, proc_);
    }
    proc_ = nullptr;
}

namespace {
float floatBits(uint32_t b) { float f; std::memcpy(&f, &b, sizeof f); return f; }
}  // namespace

float Engine::masterVolume() const {
    auto* b = link_.block();
    return b ? floatBits(b->volumeScalarBits.load(std::memory_order_relaxed)) : 1.f;
}

bool Engine::masterMuted() const {
    auto* b = link_.block();
    return b && b->muted.load(std::memory_order_relaxed) != 0;
}

// Finds the driver's control of a class and sets one of its properties through the HAL.
bool Engine::setControl(AudioClassID cls, AudioObjectPropertySelector sel, const void* data, UInt32 size) {
    const AudioObjectID dev = driverDevice();
    if (dev == kAudioObjectUnknown) return false;
    AudioObjectPropertyAddress la{kAudioObjectPropertyControlList, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 bytes = 0;
    if (AudioObjectGetPropertyDataSize(dev, &la, 0, nullptr, &bytes) != noErr || bytes == 0) return false;
    std::vector<AudioObjectID> controls(bytes / sizeof(AudioObjectID));
    if (AudioObjectGetPropertyData(dev, &la, 0, nullptr, &bytes, controls.data()) != noErr) return false;
    for (AudioObjectID c : controls) {
        AudioClassID k = 0;
        if (!getProp(c, kAudioObjectPropertyClass, k) || k != cls) continue;
        AudioObjectPropertyAddress va{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        return AudioObjectSetPropertyData(c, &va, 0, nullptr, size, data) == noErr;
    }
    return false;
}

void Engine::setMasterVolume(float scalar) {
    Float32 v = std::clamp(scalar, 0.f, 1.f);
    setControl(kAudioVolumeControlClassID, kAudioLevelControlPropertyScalarValue, &v, sizeof v);
}

void Engine::setMasterMuted(bool muted) {
    UInt32 m = muted ? 1 : 0;
    setControl(kAudioMuteControlClassID, kAudioBooleanControlPropertyValue, &m, sizeof m);
}

void Engine::startSide() {
    sideOn_ = false;
    side_.stop();
    const Config cfg = config();
    // Never send the copy out of the main device unless that is the copy's device: another device's pair 5/6 may be
    // something else entirely.
    copyHere_ = cfg.analyzerDevice.empty() || findDevice(cfg.analyzerDevice, false) == device_;
    if (state_ != State::Running || !cfg.analyzerEnabled || cfg.analyzerDevice.empty()) return;
    const AudioObjectID dev = findDevice(cfg.analyzerDevice, false);
    if (dev == kAudioObjectUnknown || dev == device_) return;   // absent, or the main device after all: copy goes out there
    if (side_.start(dev, cfg.analyzerOut, rate_).empty()) sideOn_ = true;
}

AudioObjectID Engine::driverDevice() const { return findDevice(kDriverUID, true); }

uint32_t Engine::safetyFor(uint32_t buffer) {
    const uint32_t need = 2 * buffer + kMeasuredOffset + kGuardFrames;
    return std::max(kMinSafety, need > kAssumedCycle ? need - kAssumedCycle : 0u);
}

uint32_t Engine::driverAddedFrames() const {
    DeviceInfo i = deviceInfo();
    const uint32_t base = i.safetyOffset ? i.safetyOffset : kInterfaceSafetyOffsetFallback;
    uint32_t declared = driverSafety();
    if (declared == 0) declared = kDriverSafetyOffset;
    return (declared > base ? declared - base : 0) + readDelay_.load();
}

double Engine::probeDevice() {
    Config cfg = config();
    AudioObjectID dev = findDevice(cfg.deviceName, false);
    device_ = dev;
    std::lock_guard<std::mutex> g(mutex_);
    if (dev == kAudioObjectUnknown) {
        info_ = DeviceInfo{};
        return 0;
    }
    info_.name = deviceString(dev, kAudioObjectPropertyName);
    getProp(dev, kAudioDevicePropertyNominalSampleRate, info_.sampleRate);
    UInt32 v = 0;
    if (getProp(dev, kAudioDevicePropertyBufferFrameSize, v)) info_.bufferFrames = v;
    v = 0;
    getProp(dev, kAudioDevicePropertyLatency, v, kAudioObjectPropertyScopeOutput);
    info_.latency = v;
    v = 0;
    getProp(dev, kAudioDevicePropertySafetyOffset, v, kAudioObjectPropertyScopeOutput);
    info_.safetyOffset = v;
    info_.streamLatency = 0;
    {
        AudioObjectPropertyAddress a{kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
        AudioObjectID stream = kAudioObjectUnknown;
        UInt32 size = sizeof stream;   // the first output stream is enough: they all share one latency on the devices seen
        if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, &stream) == noErr && size >= sizeof stream && getProp(stream, kAudioStreamPropertyLatency, v))
            info_.streamLatency = v;
    }
    UInt32 transport = 0;
    getProp(dev, kAudioDevicePropertyTransportType, transport);
    info_.bluetooth = transport == kAudioDeviceTransportTypeBluetooth || transport == kAudioDeviceTransportTypeBluetoothLE;
    uint32_t ch = 0;
    for (uint32_t n : outputBuffers(dev)) ch += n;
    info_.outChannels = ch;
    return info_.sampleRate;
}

double Engine::queryDeviceRate() const {
    AudioObjectID dev = findDevice(config().deviceName, false);
    if (dev == kAudioObjectUnknown) return 0;
    Float64 r = 0;
    getProp(dev, kAudioDevicePropertyNominalSampleRate, r);
    return r;
}

void Engine::setDriverRate(double rate) {
    AudioObjectID drv = driverDevice();
    if (drv == kAudioObjectUnknown) return;
    Float64 current = 0;
    getProp(drv, kAudioDevicePropertyNominalSampleRate, current);
    if (current == rate) return;
    AudioObjectPropertyAddress a{kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    Float64 want = rate;
    AudioObjectSetPropertyData(drv, &a, 0, nullptr, sizeof want, &want);
    for (int i = 0; i < 40; ++i) {   // the HAL applies the change asynchronously
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        getProp(drv, kAudioDevicePropertyNominalSampleRate, current);
        if (current == rate) break;
    }
}

std::string Engine::start() {
    stop();
    if (probeDevice() == 0) {
        state_ = State::NoDevice;
        return "no encuentro la interfaz de audio";
    }
    // The shared block survives a restart (another output, another rate): handing a new one over makes the driver drop
    // its mapping and costs a few hundred milliseconds. Only when the driver itself changed (coreaudiod restarted, the
    // driver reinstalled) is it attached again; otherwise the new clock is announced with a new epoch.
    const AudioObjectID drv = driverDevice();
    if (!link_.block() || drv == kAudioObjectUnknown || drv != linkedDriver_) {
        link_.detach();
        linkedDriver_ = kAudioObjectUnknown;
        std::string err = link_.attach();
        if (!err.empty()) {
            state_ = State::NoDriver;
            return err;
        }
        linkedDriver_ = drv;
    } else {
        link_.bumpEpoch();
    }
    setAppGains(std::vector<std::pair<int, float>>(appGains_));   // a fresh block starts with an empty table
    if (uint32_t want = config().bufferFrames) {
        // Held for as long as this process lives, which is how a DAW at 64 samples drives the interface too.
        AudioObjectPropertyAddress ba{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 w = want;
        AudioObjectSetPropertyData(device_, &ba, 0, nullptr, sizeof w, &w);
        UInt32 got = 0;
        if (getProp(device_, kAudioDevicePropertyBufferFrameSize, got)) {
            std::lock_guard<std::mutex> g(mutex_);
            info_.bufferFrames = got;
        }
    }
    DeviceInfo info = deviceInfo();
    rate_ = info.sampleRate;
    loudIn_.prepare(rate_);
    loudOut_.prepare(rate_);
    monitor_.prepare(rate_);
    edgeApplied_ = 0;
    // Safety offset first, rate second: the driver applies both in one configuration change (each one pauses audio).
    {
        const uint32_t buffer = info.bufferFrames ? info.bufferFrames : 64;
        uint32_t est = safetyFor(buffer);
        // A device that asks for a lead of its own reads earlier than the Babyface the formula was measured on.
        if (info.safetyOffset > kInterfaceSafetyOffsetFallback) est += info.safetyOffset - kInterfaceSafetyOffsetFallback;
        // Bluetooth: big, irregular buffers. Start generous; the tuner brings it down without dropouts.
        UInt32 transport = 0;
        getProp(device_, kAudioDevicePropertyTransportType, transport);
        if (transport == kAudioDeviceTransportTypeBluetooth || transport == kAudioDeviceTransportTypeBluetoothLE) est += buffer + 256;
        estimate_ = est;
        requestDriverSafety(learntSafety_ ? learntSafety_ : est);
    }
    setDriverRate(rate_);

    auto bufs = outputBuffers(device_);
    outMap_.clear();
    for (uint32_t b = 0; b < bufs.size(); ++b)
        for (uint32_t c = 0; c < bufs[b]; ++c) outMap_.push_back({b, c, bufs[b]});
    if (outMap_.size() < 2) {
        link_.detach();
        linkedDriver_ = kAudioObjectUnknown;
        state_ = State::NoDevice;
        return "la interfaz no tiene salidas estéreo";
    }

    playHead_.rate.store(rate_);
    nominalTpf_ = 1e9 / nsPerTick_ / rate_;
    publishEvery_ = uint64_t(0.1e9 / nsPerTick_);
    haveFirst_ = false;
    wasRunning_ = false;
    settleFrames_ = 0;
    health_.cycles = 0;
    health_.late = 0;
    health_.silent = 0;
    health_.signalCycles = 0;
    health_.minMargin = INT64_MAX;
    health_.tuneMargin = INT64_MAX;
    health_.maxCallbackNs = 0;

    OSStatus st = AudioDeviceCreateIOProcID(device_, &Engine::ioProc, this, &proc_);
    if (st != noErr) {
        link_.detach();
        linkedDriver_ = kAudioObjectUnknown;
        state_ = State::NoDevice;
        return "AudioDeviceCreateIOProcID falló (" + std::to_string(st) + ")";
    }
    {   // We only play: switch the interface's input streams off so no microphone permission is involved.
        AudioObjectPropertyAddress a{kAudioDevicePropertyIOProcStreamUsage, kAudioObjectPropertyScopeInput, kAudioObjectPropertyElementMain};
        UInt32 size = 0;
        if (AudioObjectGetPropertyDataSize(device_, &a, 0, nullptr, &size) == noErr && size >= sizeof(AudioHardwareIOProcStreamUsage)) {
            std::vector<uint8_t> raw(size);
            auto* su = reinterpret_cast<AudioHardwareIOProcStreamUsage*>(raw.data());
            su->mIOProc = reinterpret_cast<void*>(proc_);
            if (AudioObjectGetPropertyData(device_, &a, 0, nullptr, &size, su) == noErr) {
                for (UInt32 i = 0; i < su->mNumberStreams; ++i) su->mStreamIsOn[i] = 0;
                AudioObjectSetPropertyData(device_, &a, 0, nullptr, size, su);
            }
        }
    }
    st = AudioDeviceStart(device_, proc_);
    if (st != noErr) {
        AudioDeviceDestroyIOProcID(device_, proc_);
        proc_ = nullptr;
        link_.detach();
        linkedDriver_ = kAudioObjectUnknown;
        state_ = State::NoDevice;
        return "AudioDeviceStart falló (" + std::to_string(st) + ")";
    }
    addListeners();
    state_ = State::Running;
    startSide();
    return {};
}

void Engine::stop() {
    sideOn_ = false;
    side_.stop();
    removeListeners();
    if (proc_ && device_ != kAudioObjectUnknown) {
        AudioDeviceStop(device_, proc_);
        AudioDeviceDestroyIOProcID(device_, proc_);
    }
    proc_ = nullptr;   // the driver link stays: a restart reuses it (see start())
    state_ = State::Stopped;
}

void Engine::setAppGains(const std::vector<std::pair<int, float>>& gains) {
    appGains_ = gains;
    auto* b = link_.block();
    if (!b) return;
    size_t i = 0;
    for (auto& [pid, gain] : gains) {
        if (i == shared::kMaxClients) break;
        uint32_t bits;
        std::memcpy(&bits, &gain, sizeof bits);
        auto& e = b->gains[i++];
        if (e.pid.load(std::memory_order_relaxed) != pid) e.pid.store(0, std::memory_order_release);
        e.gainBits.store(bits, std::memory_order_relaxed);
        e.pid.store(pid, std::memory_order_release);
    }
    for (; i < shared::kMaxClients; ++i) b->gains[i].pid.store(0, std::memory_order_release);
}

std::vector<std::pair<int, float>> Engine::takeAppPeaks() {
    std::vector<std::pair<int, float>> out;
    auto* b = link_.block();
    if (!b) return out;
    for (auto& p : b->peaks) {
        const int pid = p.pid.load(std::memory_order_relaxed);
        if (pid == 0) continue;
        const uint32_t bits = p.peakBits.exchange(0, std::memory_order_acq_rel);
        float v;
        std::memcpy(&v, &bits, sizeof v);
        out.push_back({pid, v});
    }
    return out;
}

void Engine::publishChain(std::shared_ptr<Chain> chain) {
    std::lock_guard<std::mutex> g(chainMutex_);
    const Chain* fresh = chain.get();
    owned_.push_back(std::move(chain));
    const Chain* old = current_.exchange(fresh, std::memory_order_seq_cst);
    if (old) {
        // Wait for the audio thread to leave the old chain before letting go of it.
        for (int i = 0; i < 400 && inUse_.load(std::memory_order_seq_cst) == old; ++i)
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        owned_.erase(std::remove_if(owned_.begin(), owned_.end(), [&](auto& p) { return p.get() == old; }), owned_.end());
    }
}

OSStatus Engine::hardwareListener(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
    auto* e = static_cast<Engine*>(self);
    if (e->onDeviceEvent) e->onDeviceEvent();
    return noErr;
}

void Engine::addListeners() {
    if (listenersOn_) return;
    AudioObjectPropertyAddress devs{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &devs, &Engine::hardwareListener, this);
    for (auto sel : {kAudioDevicePropertyNominalSampleRate, kAudioDevicePropertyDeviceIsAlive}) {
        AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectAddPropertyListener(device_, &a, &Engine::hardwareListener, this);
    }
    listenersOn_ = true;
}

void Engine::removeListeners() {
    if (!listenersOn_) return;
    AudioObjectPropertyAddress devs{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &devs, &Engine::hardwareListener, this);
    for (auto sel : {kAudioDevicePropertyNominalSampleRate, kAudioDevicePropertyDeviceIsAlive}) {
        AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectRemovePropertyListener(device_, &a, &Engine::hardwareListener, this);
    }
    listenersOn_ = false;
}

bool Engine::driverIsDefaultOutput() const {
    AudioObjectID def = kAudioObjectUnknown;
    getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, def);
    return def != kAudioObjectUnknown && deviceString(def, kAudioDevicePropertyDeviceUID) == kDriverUID;
}

bool Engine::takeDefaultOutput() {
    AudioObjectID drv = driverDevice();
    if (drv == kAudioObjectUnknown) return false;
    if (!driverIsDefaultOutput()) getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, previousDefault_);
    // Both the normal default and the "sound effects" output, so alerts and system sounds are captured too.
    bool ok = true;
    for (auto sel : {kAudioHardwarePropertyDefaultOutputDevice, kAudioHardwarePropertyDefaultSystemOutputDevice}) {
        AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        ok = AudioObjectSetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, sizeof drv, &drv) == noErr && ok;
    }
    return ok;
}

void Engine::restoreDefaultOutput() {
    if (!driverIsDefaultOutput()) return;
    AudioObjectID target = previousDefault_;
    if (target == kAudioObjectUnknown) target = findDevice(config().deviceName, false);   // fall back to the interface
    if (target == kAudioObjectUnknown) return;
    for (auto sel : {kAudioHardwarePropertyDefaultOutputDevice, kAudioHardwarePropertyDefaultSystemOutputDevice}) {
        AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectSetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, sizeof target, &target);
    }
}

OSStatus Engine::ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*,
                        AudioBufferList* out, const AudioTimeStamp* outTime, void* self) {
    static_cast<Engine*>(self)->process(out, outTime);
    return noErr;
}

void Engine::process(AudioBufferList* out, const AudioTimeStamp* outTime) {
    const uint64_t t0 = mach_absolute_time();
    juce::ScopedNoDenormals noDenormals;
    shared::Block* b = link_.block();

    for (UInt32 i = 0; i < out->mNumberBuffers; ++i) std::memset(out->mBuffers[i].mData, 0, out->mBuffers[i].mDataByteSize);
    if (!b || outMap_.size() < 2) return;

    // Tell the driver where the interface's clock is, so its sample times line up with ours.
    if (!haveFirst_) {
        haveFirst_ = true;
        firstSample_ = outTime->mSampleTime;
        firstHost_ = outTime->mHostTime;
        lastPublish_ = 0;
    }
    if (outTime->mHostTime - lastPublish_ >= publishEvery_) {
        const double ds = outTime->mSampleTime - firstSample_;
        double tpf = nominalTpf_;
        if (ds >= 2.0 * rate_) tpf = double(outTime->mHostTime - firstHost_) / ds;
        link_.publishClock(outTime->mSampleTime, outTime->mHostTime, tpf);
        lastPublish_ = outTime->mHostTime;
    }

    const OutBuf first = outMap_[0];
    int frames = int(out->mBuffers[first.buffer].mDataByteSize / (sizeof(float) * first.stride));
    if (frames > kMaxBlock) frames = kMaxBlock;

    // Read what the apps played into Zero Hijack at this very sample time.
    const int64_t start = int64_t(outTime->mSampleTime) - int64_t(readDelay_.load(std::memory_order_relaxed));
    const int64_t writeEnd = b->writeEnd.load(std::memory_order_acquire);
    const bool running = b->ioRunning.load(std::memory_order_acquire) != 0;

    // When the driver restarts (a buffer change, a safety change) its sample numbering starts over and the ring
    // holds stale positions for a moment. Those readings say nothing about timing, so they are left out for a second.
    if (running && (!wasRunning_ || writeEnd < prevWriteEnd_ || writeEnd - prevWriteEnd_ > 16384)) settleFrames_ = int64_t(rate_);
    wasRunning_ = running;
    prevWriteEnd_ = writeEnd;
    const bool settling = settleFrames_ > 0;
    if (settling) settleFrames_ -= frames;

    if (running && !settling) {
        const int64_t margin = writeEnd - (start + frames);
        int64_t cur = health_.minMargin.load(std::memory_order_relaxed);
        while (margin < cur && !health_.minMargin.compare_exchange_weak(cur, margin, std::memory_order_relaxed)) {}
        int64_t tune = health_.tuneMargin.load(std::memory_order_relaxed);
        while (margin < tune && !health_.tuneMargin.compare_exchange_weak(tune, margin, std::memory_order_relaxed)) {}
        if (margin < 0) health_.late.fetch_add(1, std::memory_order_relaxed);
    }
    const uint32_t mask = shared::kRingFrames - 1;
    int silentFrames = 0;
    for (int f = 0; f < frames; ++f) {
        const int64_t s = start + f;
        if (s >= writeEnd || s < writeEnd - int64_t(shared::kRingFrames)) {
            mainL_[f] = mainR_[f] = 0.f;
            ++silentFrames;
            continue;
        }
        const size_t i = size_t(uint32_t(s) & mask) * shared::kChannels;
        mainL_[f] = b->ring[i];
        mainR_[f] = b->ring[i + 1];
    }
    if (running && !settling && silentFrames) health_.silent.fetch_add(uint64_t(silentFrames), std::memory_order_relaxed);
    const float pkL = peakOf(mainL_.data(), frames), pkR = peakOf(mainR_.data(), frames);
    raise(meters_.inL, pkL);
    raise(meters_.inR, pkR);
    meters_.lufsIn.store(loudIn_.process(mainL_.data(), mainR_.data(), frames), std::memory_order_relaxed);
    if (pkL > 1e-5f || pkR > 1e-5f) health_.signalCycles.fetch_add(1, std::memory_order_relaxed);

    auto writePair = [&](int pair, const float* l, const float* r) {
        if (pair < 0 || size_t(pair) + 1 >= outMap_.size()) return;
        const OutBuf a = outMap_[size_t(pair)], c = outMap_[size_t(pair) + 1];
        auto* pl = static_cast<float*>(out->mBuffers[a.buffer].mData) + a.offset;
        auto* pr = static_cast<float*>(out->mBuffers[c.buffer].mData) + c.offset;
        for (int f = 0; f < frames; ++f) {
            pl[size_t(f) * a.stride] = l[f];
            pr[size_t(f) * c.stride] = r[f];
        }
    };

    // Unprocessed copy, taken before any plugin touches the signal.
    const int mainPair = mainOut_.load(std::memory_order_relaxed);
    const int rawPair = analyzerOut_.load(std::memory_order_relaxed);
    if (sideOn_.load(std::memory_order_relaxed)) side_.push(mainL_.data(), mainR_.data(), frames);
    else if (analyzerOn_.load(std::memory_order_relaxed) && copyHere_.load(std::memory_order_relaxed) && rawPair != mainPair)
        writePair(rawPair, mainL_.data(), mainR_.data());

    // Plugin chain. The audio thread announces which chain it is in so the control thread can retire old ones.
    const Chain* chain;
    do {
        chain = current_.load(std::memory_order_acquire);
        inUse_.store(chain, std::memory_order_seq_cst);
    } while (chain != current_.load(std::memory_order_seq_cst));
    if (chain) {
        const float step = float(1.0 / (0.005 * rate_));   // 5 ms bypass fade
        const bool bypass = bypass_.load(std::memory_order_relaxed);
        for (const SlotPtr& sp : chain->slots) {
            Slot& s = *sp;
            const float target = !bypass && s.wantActive.load(std::memory_order_relaxed) ? 1.f : 0.f;
            const float inPeak = std::max(peakOf(mainL_.data(), frames), peakOf(mainR_.data(), frames));
            raise(s.peakIn, inPeak);
            if ((s.wet == 0.f && target == 0.f) || !s.plugin || s.maxBlock < frames) {
                raise(s.peakOut, inPeak);   // skipped: what leaves is what came in
                continue;                   // bypassed: no processing, no plugin latency
            }
            std::memcpy(s.work.getWritePointer(0), mainL_.data(), size_t(frames) * sizeof(float));
            std::memcpy(s.work.getWritePointer(1), mainR_.data(), size_t(frames) * sizeof(float));
            for (int c = 2; c < s.work.getNumChannels(); ++c) std::memset(s.work.getWritePointer(c), 0, size_t(frames) * sizeof(float));
            s.midi.clear();
            juce::AudioBuffer<float> view(s.work.getArrayOfWritePointers(), s.work.getNumChannels(), frames);
            s.plugin->processBlock(view, s.midi);
            const float* wl = s.work.getReadPointer(0);
            const float* wr = s.work.getReadPointer(1);
            if (s.wet == 1.f && target == 1.f) {
                std::memcpy(mainL_.data(), wl, size_t(frames) * sizeof(float));
                std::memcpy(mainR_.data(), wr, size_t(frames) * sizeof(float));
            } else {
                float g = s.wet;
                for (int f = 0; f < frames; ++f) {
                    g = target > g ? std::min(target, g + step) : std::max(target, g - step);
                    mainL_[f] += (wl[f] - mainL_[f]) * g;
                    mainR_[f] += (wr[f] - mainR_[f]) * g;
                }
                s.wet = g;
            }
            raise(s.peakOut, std::max(peakOf(mainL_.data(), frames), peakOf(mainR_.data(), frames)));
        }
    }
    inUse_.store(nullptr, std::memory_order_release);

    // Meters see the chain's output; isolated listening only changes what reaches the monitors.
    raise(meters_.outL, peakOf(mainL_.data(), frames));
    raise(meters_.outR, peakOf(mainR_.data(), frames));
    {
        const float o = std::max(meters_.outL.load(std::memory_order_relaxed), meters_.outR.load(std::memory_order_relaxed));
        raise(meters_.panelOut, o);
        raise(meters_.iconL, peakOf(mainL_.data(), frames));
        raise(meters_.iconR, peakOf(mainR_.data(), frames));
    }
    meters_.lufsOut.store(loudOut_.process(mainL_.data(), mainR_.data(), frames), std::memory_order_relaxed);
    if (const uint32_t v = edgeVersion_.load(std::memory_order_acquire); v != edgeApplied_) {
        double edges[4];
        for (int i = 0; i < 4; ++i) edges[i] = edgeHz_[i].load(std::memory_order_relaxed);
        monitor_.setEdges(edges);
        edgeApplied_ = v;
    }
    monitor_.process(mainL_.data(), mainR_.data(), frames, MonChannel(monChannel_.load(std::memory_order_relaxed)),
                     MonBand(monBand_.load(std::memory_order_relaxed)));
    // Master volume (the volume keys): ramped over the block so moving it never clicks.
    {
        const float target = b->muted.load(std::memory_order_relaxed) ? 0.f : floatBits(b->volumeGainBits.load(std::memory_order_relaxed));
        if (target != masterGain_ || masterGain_ != 1.f) {
            const float from = masterGain_, step = (target - from) / float(std::max(1, frames));
            for (int f = 0; f < frames; ++f) {
                const float g = from + step * float(f + 1);
                mainL_[size_t(f)] *= g;
                mainR_[size_t(f)] *= g;
            }
            masterGain_ = target;
        }
    }
    writePair(mainPair, mainL_.data(), mainR_.data());

    playHead_.samples.fetch_add(frames, std::memory_order_relaxed);
    health_.cycles.fetch_add(1, std::memory_order_relaxed);
    const uint64_t used = uint64_t(double(mach_absolute_time() - t0) * nsPerTick_);
    uint64_t m = health_.maxCallbackNs.load(std::memory_order_relaxed);
    while (used > m && !health_.maxCallbackNs.compare_exchange_weak(m, used, std::memory_order_relaxed)) {}
}

}  // namespace zh::engine
