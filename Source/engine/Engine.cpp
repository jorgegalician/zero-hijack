#include "Engine.h"

#include "platform/Workgroup.h"

#include <mach/mach_time.h>
#include <os/workgroup.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

namespace zh::engine {

namespace {

constexpr const char* kDriverUID = "com.zerohijack.device";
constexpr uint32_t kDriverSafetyOffset = 96;   // what the driver declares until the app asks for another value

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

std::vector<uint32_t> inputBuffers(AudioObjectID dev) {
    AudioObjectPropertyAddress a{kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &a, 0, nullptr, &size) != noErr || size < sizeof(AudioBufferList)) return {};
    std::vector<uint8_t> raw(size);
    auto* l = reinterpret_cast<AudioBufferList*>(raw.data());
    if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, l) != noErr) return {};
    std::vector<uint32_t> r;
    for (UInt32 i = 0; i < l->mNumberBuffers; ++i) r.push_back(l->mBuffers[i].mNumberChannels);
    return r;
}

// An input device by UID (Zero Hijack's own excluded).
AudioObjectID findInputDevice(const std::string& uid) {
    if (uid.empty() || uid == kDriverUID) return kAudioObjectUnknown;
    CFStringRef cf = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(uid.data()), CFIndex(uid.size()), kCFStringEncodingUTF8, false);
    AudioObjectID found = kAudioObjectUnknown;
    if (cf) {
        AudioObjectPropertyAddress a{kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 size = sizeof found;
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof cf, &cf, &size, &found) != noErr) found = kAudioObjectUnknown;
        CFRelease(cf);
    }
    if (found != kAudioObjectUnknown && !inputBuffers(found).empty()) return found;
    return kAudioObjectUnknown;
}

// An output device by UID. Zero Hijack's own device is never an output of the engine (it is found with driverDevice()).
AudioObjectID findDevice(const std::string& uid) {
    if (uid.empty() || uid == kDriverUID) return kAudioObjectUnknown;
    CFStringRef cf = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(uid.data()), CFIndex(uid.size()), kCFStringEncodingUTF8, false);
    AudioObjectID found = kAudioObjectUnknown;
    if (cf) {
        // The HAL knows its devices by UID: no need to walk the list (and it still answers while the list is changing).
        AudioObjectPropertyAddress a{kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 size = sizeof found;
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof cf, &cf, &size, &found) != noErr) found = kAudioObjectUnknown;
        CFRelease(cf);
    }
    if (found != kAudioObjectUnknown && !outputBuffers(found).empty()) return found;
    return kAudioObjectUnknown;
}

uint32_t channelsOf(AudioObjectID dev) {
    uint32_t n = 0;
    for (uint32_t c : outputBuffers(dev)) n += c;
    return n;
}

OutputDevice describe(AudioObjectID id) {
    OutputDevice d;
    d.uid = deviceString(id, kAudioDevicePropertyDeviceUID);
    d.name = deviceString(id, kAudioObjectPropertyName);
    d.channels = channelsOf(id);
    UInt32 transport = 0;
    getProp(id, kAudioDevicePropertyTransportType, transport);
    d.transport = transport;
    d.builtIn = transport == kAudioDeviceTransportTypeBuiltIn;
    return d;
}

bool isBluetooth(UInt32 transport) {
    return transport == kAudioDeviceTransportTypeBluetooth || transport == kAudioDeviceTransportTypeBluetoothLE;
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
    laneL_.assign(kMaxBlock, 0.f);
    pathL_.assign(kMaxBlock, 0.f);
    pathR_.assign(kMaxBlock, 0.f);
    laneR_.assign(kMaxBlock, 0.f);
    inStoreL_.assign(size_t(kMaxRoutedInputs) * kMaxBlock, 0.f);
    inStoreR_.assign(size_t(kMaxRoutedInputs) * kMaxBlock, 0.f);
}

Engine::~Engine() { stop(); }

void Engine::setConfig(const Config& c) {
    bool sideChanged;
    {
        std::lock_guard<std::mutex> g(mutex_);
        sideChanged = c.analyzerDeviceUID != config_.analyzerDeviceUID || c.analyzerOut != config_.analyzerOut || c.analyzerEnabled != config_.analyzerEnabled;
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

std::vector<OutputDevice> Engine::outputDevices() {
    std::vector<OutputDevice> out;
    for (AudioObjectID id : allDevices()) {
        if (deviceString(id, kAudioDevicePropertyDeviceUID) == kDriverUID || outputBuffers(id).empty()) continue;
        out.push_back(describe(id));
    }
    return out;
}

std::vector<OutputDevice> Engine::inputDevices() {
    std::vector<OutputDevice> in;
    for (AudioObjectID id : allDevices()) {
        if (deviceString(id, kAudioDevicePropertyDeviceUID) == kDriverUID) continue;
        const auto bufs = inputBuffers(id);
        if (bufs.empty()) continue;
        OutputDevice d = describe(id);
        d.channels = 0;
        for (auto c : bufs) d.channels += c;
        in.push_back(std::move(d));
    }
    return in;
}

// The AirPods do run at what they are asked (16 to 960 samples), but the radio link adds well over 100 ms whatever the
// buffer: a small one would only cost wakeups. Bluetooth and AirPlay are left at their own size and never asked.
bool Engine::choosesOwnBuffer(uint32_t transport) { return isBluetooth(transport) || transport == kAudioDeviceTransportTypeAirPlay; }

bool Engine::deviceAvailable(const std::string& uid) { return findDevice(uid) != kAudioObjectUnknown; }

OutputDevice Engine::deviceForUID(const std::string& uid) {
    const AudioObjectID id = findDevice(uid);
    return id == kAudioObjectUnknown ? OutputDevice{} : describe(id);
}

std::string Engine::uidForName(const std::string& name) {
    if (name.empty()) return {};
    std::string partial;
    for (const auto& d : outputDevices()) {
        if (d.name == name) return d.uid;
        if (partial.empty() && d.name.find(name) != std::string::npos) partial = d.uid;
    }
    return partial;
}

uint32_t Engine::outputChannels(const std::string& uid) {
    const AudioObjectID dev = findDevice(uid);
    return dev == kAudioObjectUnknown ? 0 : channelsOf(dev);
}

std::vector<double> Engine::sampleRates(const std::string& uid) {
    const AudioObjectID dev = findDevice(uid);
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

std::vector<uint32_t> Engine::bufferSizes(const std::string& uid) {
    const AudioObjectID dev = findDevice(uid);
    if (dev == kAudioObjectUnknown) return {};
    AudioObjectPropertyAddress a{kAudioDevicePropertyBufferFrameSizeRange, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioValueRange range{};
    UInt32 size = sizeof(range);
    if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, &range) != noErr) return {};
    // The device reports a continuous range: offer the powers of two inside it that the engine can process.
    std::vector<uint32_t> out;
    for (uint32_t n = 16; n <= uint32_t(kMaxBlock); n *= 2)
        if (n >= range.mMinimum && n <= range.mMaximum) out.push_back(n);
    return out;
}

bool Engine::setSampleRate(const std::string& uid, double rate) {
    const AudioObjectID dev = findDevice(uid);
    if (dev == kAudioObjectUnknown) return false;
    AudioObjectPropertyAddress a{kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    Float64 want = rate;
    return AudioObjectSetPropertyData(dev, &a, 0, nullptr, sizeof want, &want) == noErr;
}

double Engine::currentRate(const std::string& uid) {
    const AudioObjectID dev = findDevice(uid);
    Float64 r = 0;
    if (dev != kAudioObjectUnknown) getProp(dev, kAudioDevicePropertyNominalSampleRate, r);
    return r;
}

OutputDevice Engine::systemDefaultOutput() {
    AudioObjectID def = kAudioObjectUnknown;
    getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, def);
    if (def == kAudioObjectUnknown || deviceString(def, kAudioDevicePropertyDeviceUID) == kDriverUID || outputBuffers(def).empty()) return {};
    return describe(def);
}

OutputDevice Engine::fallbackOutput() {
    OutputDevice first;
    for (const auto& d : outputDevices()) {
        if (d.channels == 0) continue;
        if (d.builtIn) return d;
        if (!first) first = d;
    }
    return first;
}

Error SideOutput::start(AudioObjectID device, int firstChannel, double sourceRate) {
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
    if (rate <= 0) return Error{Err::SideRate};
    ratio_ = sourceRate / rate;
    UInt32 buffer = 512;
    getProp(device, kAudioDevicePropertyBufferFrameSize, buffer);
    targetFill_ = std::max<uint64_t>(1024, uint64_t(buffer) * 4);
    outMap_.clear();
    auto bufs = outputBuffers(device);
    for (uint32_t b = 0; b < bufs.size(); ++b)
        for (uint32_t c = 0; c < bufs[b]; ++c) outMap_.push_back({b, c, bufs[b]});
    if (outMap_.size() < size_t(firstChannel) + 2) return Error{Err::SideNoPair};
    first_ = firstChannel;
    primed_ = false;
    device_ = device;
    if (AudioDeviceCreateIOProcID(device, &SideOutput::ioProc, this, &proc_) != noErr) { proc_ = nullptr; return Error{Err::SideOpen}; }
    if (AudioDeviceStart(device, proc_) != noErr) {
        AudioDeviceDestroyIOProcID(device, proc_);
        proc_ = nullptr;
        return Error{Err::SideOpen};
    }
    return {};
}

Error SideInput::start(AudioObjectID device, int firstChannel, double engineRate, bool mono) {
    stop();
    Float64 rate = 0;
    getProp(device, kAudioDevicePropertyNominalSampleRate, rate);
    if (rate <= 0) return Error{Err::SideRate};
    ratio_ = rate / engineRate;   // device frames consumed per engine frame
    UInt32 buffer = 512;
    getProp(device, kAudioDevicePropertyBufferFrameSize, buffer);
    targetFill_ = std::max<uint64_t>(1024, uint64_t(buffer) * 4);
    inMap_.clear();
    auto bufs = inputBuffers(device);
    for (uint32_t b = 0; b < bufs.size(); ++b)
        for (uint32_t c = 0; c < bufs[b]; ++c) inMap_.push_back({b, c, bufs[b]});
    if (inMap_.empty() || size_t(firstChannel) >= inMap_.size()) return Error{Err::SideNoPair};
    first_ = firstChannel;
    second_ = !mono && size_t(firstChannel) + 1 < inMap_.size() ? firstChannel + 1 : firstChannel;   // mono: both sides
    primed_ = false;
    device_ = device;
    if (AudioDeviceCreateIOProcID(device, &SideInput::ioProc, this, &proc_) != noErr) { proc_ = nullptr; return Error{Err::SideOpen}; }
    if (AudioDeviceStart(device, proc_) != noErr) {
        AudioDeviceDestroyIOProcID(device, proc_);
        proc_ = nullptr;
        return Error{Err::SideOpen};
    }
    return {};
}

void SideInput::stop() {
    if (proc_) {
        AudioDeviceStop(device_, proc_);
        AudioDeviceDestroyIOProcID(device_, proc_);
    }
    proc_ = nullptr;
}

std::shared_ptr<SideInput> Engine::openSideInput(const std::string& uid, int firstChannel, bool mono) {
    if (state_ != State::Running) return nullptr;
    const AudioObjectID dev = findInputDevice(uid);
    if (dev == kAudioObjectUnknown) return nullptr;
    auto in = std::make_shared<SideInput>();
    if (in->start(dev, firstChannel, rate_, mono)) return nullptr;
    return in;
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
    if (hwMode_.load(std::memory_order_relaxed)) return hwVolume_.load(std::memory_order_relaxed);
    auto* b = link_.block();
    return b ? floatBits(b->volumeScalarBits.load(std::memory_order_relaxed)) : 1.f;
}

float Engine::masterVolumeFromDriver() const {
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

namespace {
// The volume the device's own buttons move: its virtual main volume ('vmvc'), which folds the channels together.
constexpr AudioObjectPropertySelector kVirtualMainVolume = 'vmvc';

bool settable(AudioObjectID dev, AudioObjectPropertySelector sel, AudioObjectPropertyElement el) {
    AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeOutput, el};
    Boolean ok = false;
    Float32 v = 0;
    UInt32 size = sizeof v;
    return dev != kAudioObjectUnknown && AudioObjectHasProperty(dev, &a) && AudioObjectIsPropertySettable(dev, &a, &ok) == noErr && ok &&
           AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, &v) == noErr;
}

bool readLevel(AudioObjectID dev, AudioObjectPropertySelector sel, AudioObjectPropertyElement el, float& v) {
    AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeOutput, el};
    Float32 f = 0;
    UInt32 size = sizeof f;
    if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, &f) != noErr) return false;
    v = f;
    return true;
}

void writeLevel(AudioObjectID dev, AudioObjectPropertySelector sel, AudioObjectPropertyElement el, float v) {
    AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeOutput, el};
    Float32 f = v;
    AudioObjectSetPropertyData(dev, &a, 0, nullptr, sizeof f, &f);
}

// Interfaces whose level controls are their mixer's faders (RME and the like) are not trusted by default.
bool trustsHardwareVolume(uint32_t transport) {
    return transport == kAudioDeviceTransportTypeBuiltIn || transport == kAudioDeviceTransportTypeBluetooth ||
           transport == kAudioDeviceTransportTypeBluetoothLE || transport == kAudioDeviceTransportTypeAirPlay ||
           transport == kAudioDeviceTransportTypeHDMI || transport == kAudioDeviceTransportTypeDisplayPort;
}

// Where a direct device keeps its volume: its main control, else the first pair's two channel controls (element 1 then 2).
AudioObjectPropertyElement ownVolumeElement(AudioObjectID dev) {
    if (dev == kAudioObjectUnknown || channelsOf(dev) > 2) return 0xFFFFFFFF;
    UInt32 transport = 0;
    getProp(dev, kAudioDevicePropertyTransportType, transport);
    if (!trustsHardwareVolume(transport)) return 0xFFFFFFFF;
    if (settable(dev, kAudioDevicePropertyVolumeScalar, kAudioObjectPropertyElementMain)) return kAudioObjectPropertyElementMain;
    if (settable(dev, kAudioDevicePropertyVolumeScalar, 1) && settable(dev, kAudioDevicePropertyVolumeScalar, 2)) return 1;
    return 0xFFFFFFFF;
}
}  // namespace

bool Engine::hasOwnVolume(const std::string& uid) { return ownVolumeElement(findDevice(uid)) != 0xFFFFFFFF; }

float Engine::ownVolume(const std::string& uid) {
    const AudioObjectID dev = findDevice(uid);
    const AudioObjectPropertyElement el = ownVolumeElement(dev);
    float v = 0, right = 0;
    if (el == 0xFFFFFFFF || !readLevel(dev, kAudioDevicePropertyVolumeScalar, el, v)) return 0.f;
    if (el != kAudioObjectPropertyElementMain && readLevel(dev, kAudioDevicePropertyVolumeScalar, el + 1, right)) v = std::max(v, right);
    return v;
}

void Engine::setOwnVolume(const std::string& uid, float scalar) {
    const AudioObjectID dev = findDevice(uid);
    const AudioObjectPropertyElement el = ownVolumeElement(dev);
    if (el == 0xFFFFFFFF) return;
    writeLevel(dev, kAudioDevicePropertyVolumeScalar, el, std::clamp(scalar, 0.f, 1.f));
    if (el != kAudioObjectPropertyElementMain) writeLevel(dev, kAudioDevicePropertyVolumeScalar, el + 1, std::clamp(scalar, 0.f, 1.f));
}

float Engine::ownVolumeAtDb(const std::string& uid, float db) {
    const AudioObjectID dev = findDevice(uid);
    const AudioObjectPropertyElement el = ownVolumeElement(dev);
    if (el == 0xFFFFFFFF || db <= -99.f) return 0.f;
    AudioObjectPropertyAddress a{kAudioDevicePropertyVolumeDecibelsToScalar, kAudioObjectPropertyScopeOutput, el};
    Float32 v = std::min(db, 0.f);
    UInt32 size = sizeof v;
    if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, &v) == noErr) return std::clamp(float(v), 0.f, 1.f);
    const float d = std::min(db, 0.f);   // no curve of its own: the one macOS' slider uses for the driver
    return d <= -64.f ? 0.f : std::pow((d + 64.f) / 64.f, 2.f);
}

// Where the device's volume is for the pair the engine plays on: that pair's own channel controls when the device has
// them (an interface with a fader per output), else its main volume.
bool Engine::deviceLevel(float& v) const {
    if (volKind_ == VolKind::Channels) {
        float a = 0, b = 0;
        if (!readLevel(volDevice_, kAudioLevelControlPropertyScalarValue, volElem_, a) || !readLevel(volDevice_, kAudioLevelControlPropertyScalarValue, volElem_ + 1, b)) return false;
        v = (a + b) * 0.5f;
        return true;
    }
    return readLevel(volDevice_, kVirtualMainVolume, kAudioObjectPropertyElementMain, v);
}

void Engine::setDeviceLevel(float v) {
    if (volKind_ == VolKind::Channels) {
        writeLevel(volDevice_, kAudioLevelControlPropertyScalarValue, volElem_, v);
        writeLevel(volDevice_, kAudioLevelControlPropertyScalarValue, volElem_ + 1, v);
    } else {
        writeLevel(volDevice_, kVirtualMainVolume, kAudioObjectPropertyElementMain, v);
    }
}

void Engine::setMasterVolume(float scalar) {
    Float32 v = std::clamp(scalar, 0.f, 1.f);
    if (hwMode_.load(std::memory_order_relaxed)) {
        setDeviceLevel(v);
        float got = v;
        deviceLevel(got);   // the device may round to its own steps
        hwVolume_.store(got, std::memory_order_relaxed);
        lastDeviceVol_ = got;
        lastDriverVol_ = v;
    }
    setControl(kAudioVolumeControlClassID, kAudioLevelControlPropertyScalarValue, &v, sizeof v);
}

void Engine::setVolumeKeysPair(int pair) {
    keysPair_.store(pair, std::memory_order_relaxed);
    keysGen_.fetch_add(1, std::memory_order_relaxed);
    volPair_ = -999;   // the next syncVolume binds the device's own level to this pair
}

void Engine::syncVolume(int policy) {
    const AudioObjectID dev = state_.load() == State::Running ? device_ : kAudioObjectUnknown;
    const int assigned = keysPair_.load(std::memory_order_relaxed);
    const int pair = assigned >= 0 ? assigned : mainOut_.load(std::memory_order_relaxed);
    if (dev != volDevice_ || policy != volPolicy_ || pair != volPair_) {
        volDevice_ = dev;
        volPolicy_ = policy;
        volPair_ = pair;
        lastDeviceVol_ = -1.f;
        lastDriverVol_ = -1.f;
        volKind_ = VolKind::None;
        // policy: 0 automatic, 1 the device's volume, 2 digital volume only
        const bool allowed = policy == 1 || (policy == 0 && trustsHardwareVolume(deviceInfo().transport));
        if (dev != kAudioObjectUnknown && allowed) {
            const AudioObjectPropertyElement first = AudioObjectPropertyElement(pair + 1);
            if (settable(dev, kAudioLevelControlPropertyScalarValue, first) && settable(dev, kAudioLevelControlPropertyScalarValue, first + 1)) {
                volKind_ = VolKind::Channels;
                volElem_ = first;
            } else if (settable(dev, kVirtualMainVolume, kAudioObjectPropertyElementMain)) {
                volKind_ = VolKind::Main;
            }
        }
        const bool wasHardware = hwMode_.exchange(volKind_ != VolKind::None, std::memory_order_relaxed);
        if (wasHardware && volKind_ == VolKind::None) {
            // Back to the digital volume: start from unity, not from whatever the device's level left in the driver.
            Float32 unity = 1.f;
            setControl(kAudioVolumeControlClassID, kAudioLevelControlPropertyScalarValue, &unity, sizeof unity);
        }
    }
    if (!hwMode_.load(std::memory_order_relaxed)) return;
    float dv = 0;
    if (!deviceLevel(dv)) return;
    const float drv = masterVolumeFromDriver();
    constexpr float kEps = 0.004f;
    if (lastDeviceVol_ < 0.f) {
        // First look at this device: the driver's control follows the device. The one exception is a device that is louder than
        // the slider the user had: until now the slider attenuated digitally, and handing the volume over to the device must
        // not make the output louder, so the device is brought down to the slider first.
        if (drv < dv) {
            setDeviceLevel(drv);
            deviceLevel(dv);   // the device may round to its own steps
        }
        Float32 v = dv;
        setControl(kAudioVolumeControlClassID, kAudioLevelControlPropertyScalarValue, &v, sizeof v);
        lastDriverVol_ = dv;
    } else if (std::fabs(drv - lastDriverVol_) > kEps) {
        // The volume keys or macOS' slider moved the driver: pass it to the device.
        setDeviceLevel(drv);
        deviceLevel(dv);
        lastDriverVol_ = drv;
    } else if (std::fabs(dv - lastDeviceVol_) > kEps) {
        // The device's own buttons moved it: the driver's control follows so the on-screen display agrees.
        Float32 v = dv;
        setControl(kAudioVolumeControlClassID, kAudioLevelControlPropertyScalarValue, &v, sizeof v);
        lastDriverVol_ = dv;
    }
    lastDeviceVol_ = dv;
    hwVolume_.store(dv, std::memory_order_relaxed);
}

void Engine::setMasterMuted(bool muted) {
    UInt32 m = muted ? 1 : 0;
    setControl(kAudioMuteControlClassID, kAudioBooleanControlPropertyValue, &m, sizeof m);
}

std::shared_ptr<SideOutput> Engine::openSideOutput(const std::string& uid, int firstChannel) {
    if (state_ != State::Running) return nullptr;
    const AudioObjectID dev = findDevice(uid);
    if (dev == kAudioObjectUnknown || dev == device_) return nullptr;
    auto side = std::make_shared<SideOutput>();
    if (side->start(dev, firstChannel, rate_)) return nullptr;
    return side;
}

void Engine::startSide() {
    // The unprocessed copy is gone. Any output takes the system sound through its own send.
    sideOn_ = false;
    side_.stop();
}

AudioObjectID Engine::driverDevice() const {
    // Asked by UID: the device may be hidden from the device list while no app is attached.
    CFStringRef uid = CFSTR("com.zerohijack.device");
    AudioObjectPropertyAddress a{kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectID found = kAudioObjectUnknown;
    UInt32 size = sizeof found;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof uid, &uid, &size, &found) == noErr && found != kAudioObjectUnknown) return found;
    for (AudioObjectID id : allDevices())
        if (deviceString(id, kAudioDevicePropertyDeviceUID) == kDriverUID) return id;
    return kAudioObjectUnknown;
}

uint32_t Engine::driverAddedFrames() const {
    uint32_t declared = driverSafety();
    if (declared == 0) declared = kDriverSafetyOffset;
    return latency::addedFrames(declared, deviceInfo().safetyOffset, readDelay_.load());
}

double Engine::probeDevice() {
    Config cfg = config();
    AudioObjectID dev = findDevice(cfg.deviceUID);
    device_ = dev;
    std::lock_guard<std::mutex> g(mutex_);
    if (dev == kAudioObjectUnknown) {
        info_ = DeviceInfo{};
        return 0;
    }
    info_.uid = deviceString(dev, kAudioDevicePropertyDeviceUID);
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
    info_.transport = transport;
    info_.bluetooth = isBluetooth(transport);
    info_.outChannels = channelsOf(dev);
    return info_.sampleRate;
}

double Engine::queryDeviceRate() const {
    AudioObjectID dev = findDevice(config().deviceUID);
    if (dev == kAudioObjectUnknown) return 0;
    Float64 r = 0;
    getProp(dev, kAudioDevicePropertyNominalSampleRate, r);
    return r;
}

bool Engine::setDriverRate(double rate) {
    AudioObjectID drv = driverDevice();
    if (drv == kAudioObjectUnknown) return false;
    Float64 current = 0;
    getProp(drv, kAudioDevicePropertyNominalSampleRate, current);
    if (current == rate) return true;
    AudioObjectPropertyAddress a{kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    Float64 want = rate;
    AudioObjectSetPropertyData(drv, &a, 0, nullptr, sizeof want, &want);
    for (int i = 0; i < 40; ++i) {   // the HAL applies the change asynchronously
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        getProp(drv, kAudioDevicePropertyNominalSampleRate, current);
        if (current == rate) return true;
    }
    return false;
}

void Engine::readWorkgroup() {
    AudioObjectPropertyAddress a{kAudioDevicePropertyIOThreadOSWorkgroup, kAudioObjectPropertyScopeWildcard, kAudioObjectPropertyElementMain};
    os_workgroup_t wg = nullptr;
    UInt32 size = sizeof wg;
    juce::AudioWorkgroup fresh;
    if (AudioObjectGetPropertyData(device_, &a, 0, nullptr, &size, &wg) == noErr && wg) {
        fresh = platform::workgroupFromHandle(wg);
        os_release(wg);   // the property hands over a retained reference; the JUCE object keeps its own
    }
    workgroup_ = std::move(fresh);
    workgroupVersion_.fetch_add(1, std::memory_order_release);   // every plug-in is told again at its next block
}

Error Engine::start() {
    stop();
    if (probeDevice() == 0) {
        state_ = State::NoDevice;
        return Error{Err::NoDevice};
    }
    auto fail = [&](State st, Error e) {
        link_.detach();
        linkedDriver_ = kAudioObjectUnknown;
        state_ = st;
        return e;
    };
    // The shared block survives a restart (another output, another rate): handing a new one over makes the driver drop
    // its mapping and costs a few hundred milliseconds. It is attached again when there is none, or when the driver stopped
    // holding it (coreaudiod restarted, the driver was reinstalled, another client took over); otherwise the new clock is
    // announced with a new epoch.
    if (!link_.block() || !link_.driverHolding()) {
        link_.detach();
        linkedDriver_ = kAudioObjectUnknown;
        if (Error e = link_.attach()) {
            state_ = e.code == Err::DriverBusy ? State::DriverBusy : State::NoDriver;
            return e;
        }
        // The driver shows its device once an app is attached; give the HAL a moment to list it.
        for (int i = 0; i < 60 && driverDevice() == kAudioObjectUnknown; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
        linkedDriver_ = driverDevice();
    } else {
        link_.bumpEpoch();
    }
    setAppRoutes(std::vector<AppRoute>(appRoutes_));   // a fresh block starts with an empty table
    uint32_t want = choosesOwnBuffer(info_.transport) ? 0 : config().bufferFrames;
    if (want && config().bufferRelaxed) {
        // Adaptive buffer: nothing latency-sensitive is playing, so the device may run at a calmer 512 (inside what it accepts).
        const auto sizes = bufferSizes(config().deviceUID);
        for (uint32_t n : sizes) if (n >= 512) { want = std::max(want, n); break; }
    }
    if (want) {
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
    // process() handles at most kMaxBlock frames a cycle and leaves the rest of the buffer silent, so a larger buffer would drop
    // audio without a word. Ask the device for the largest it can do; if it still does not fit, say so instead of starting.
    {
        UInt32 now = 0;
        if (getProp(device_, kAudioDevicePropertyBufferFrameSize, now) && now > uint32_t(kMaxBlock)) {
            AudioObjectPropertyAddress ba{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
            UInt32 w = uint32_t(kMaxBlock);
            AudioObjectSetPropertyData(device_, &ba, 0, nullptr, sizeof w, &w);
            if (!getProp(device_, kAudioDevicePropertyBufferFrameSize, now)) now = 0;
            if (now > uint32_t(kMaxBlock)) return fail(State::NoDevice, Error{Err::BufferTooLarge, std::to_string(now)});
            std::lock_guard<std::mutex> g(mutex_);
            info_.bufferFrames = now;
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
        estimate_ = latency::startEstimate(buffer, info.safetyOffset, info.transport);
        tunerBound_ = latency::tunerBound(estimate_, buffer, info.transport);
        tunerFloor_ = latency::tunerFloor(buffer, info.transport);
        requestDriverSafety(learntSafety_ ? std::max(learntSafety_, tunerFloor_) : estimate_);
    }
    // The driver's clock is slaved to the interface's: if it cannot run at the interface's rate the audio would play at
    // the wrong pitch, so refuse to start instead (a headset that dropped to 16 kHz for its microphone is the usual case).
    if (!setDriverRate(rate_)) return fail(State::NoDriver, Error{Err::DriverRate, std::to_string(int(rate_))});

    auto bufs = outputBuffers(device_);
    outMap_.clear();
    for (uint32_t b = 0; b < bufs.size(); ++b)
        for (uint32_t c = 0; c < bufs[b]; ++c) outMap_.push_back({b, c, bufs[b]});
    if (outMap_.empty()) return fail(State::NoDevice, Error{Err::NoOutputs});
    mono_ = outMap_.size() == 1;   // a single output channel gets the stereo mix folded down
    // A pair this device does not have (saved for another device) would be silence: use the first one.
    if (mono_ || size_t(std::max(0, mainOut_.load())) + 2 > outMap_.size()) mainOut_.store(0);

    playHead_.rate.store(rate_);
    nominalTpf_ = 1e9 / nsPerTick_ / rate_;
    publishEvery_ = uint64_t(0.1e9 / nsPerTick_);
    loudHoldTicks_ = uint64_t(2.0e9 / nsPerTick_);
    loudWasWanted_ = false;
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
    if (st != noErr) return fail(State::NoDevice, Error{Err::IoProcFailed, std::to_string(int(st))});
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
        return fail(State::NoDevice, Error{Err::StartFailed, std::to_string(int(st))});
    }
    readWorkgroup();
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
    paused_ = false;
    state_ = State::Stopped;
}

void Engine::pauseIO() {
    if (!proc_ || paused_.load() || state_.load() != State::Running) return;
    AudioDeviceStop(device_, proc_);   // returns once the last callback has finished
    paused_ = true;
    meters_.lufsIn.store(-200.f, std::memory_order_relaxed);
    meters_.lufsOut.store(-200.f, std::memory_order_relaxed);
}

bool Engine::resumeIO() {
    if (!paused_.load()) return true;
    // A new time base, as after any restart: the driver's clock model was not updated while stopped.
    haveFirst_ = false;
    wasRunning_ = false;
    settleFrames_ = 0;
    link_.bumpEpoch();
    // The audio thread is stopped, and a pause only comes after every tail has rung out: reset each plug-in, as a DAW does
    // on play, so a setting changed during the silence holds from the first sample instead of gliding in.
    if (const Chain* c = current_.load(std::memory_order_acquire)) {
        auto resetAll = [](const std::vector<SlotPtr>& slots) {
            for (auto& s : slots) {
                if (s && s->plugin) s->plugin->reset();
                if (s && s->plugin2) s->plugin2->reset();
            }
        };
        resetAll(c->slots);
        resetAll(c->system);
        for (auto& lane : c->lanes) resetAll(lane);
        for (auto& o : c->outputs) resetAll(o.slots);
        for (auto& in : c->inputs) resetAll(in.slots);
    }
    if (AudioDeviceStart(device_, proc_) != noErr) return false;
    paused_ = false;
    return true;
}

bool Engine::driverRunningSomewhere() const {
    const AudioObjectID drv = driverDevice();
    UInt32 v = 1;
    if (drv == kAudioObjectUnknown || !getProp(drv, kAudioDevicePropertyDeviceIsRunningSomewhere, v)) return true;
    return v != 0;
}

void Engine::setAppRoutes(const std::vector<AppRoute>& routes) {
    appRoutes_ = routes;
    auto* b = link_.block();
    if (!b) return;
    size_t i = 0;
    for (auto& r : routes) {
        if (i == shared::kMaxClients) break;
        uint32_t bits;
        std::memcpy(&bits, &r.gain, sizeof bits);
        auto& e = b->gains[i++];
        if (e.pid.load(std::memory_order_relaxed) != r.pid) e.pid.store(0, std::memory_order_release);
        e.gainBits.store(bits, std::memory_order_relaxed);
        e.lane.store(r.lane >= 0 && r.lane < int(shared::kMaxLanes) ? r.lane : -1, std::memory_order_relaxed);
        e.pid.store(r.pid, std::memory_order_release);
    }
    for (; i < shared::kMaxClients; ++i) b->gains[i].pid.store(0, std::memory_order_release);
    b->routesVersion.fetch_add(1, std::memory_order_release);   // the driver looks its entries up again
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
    // Give the audio thread a moment to leave the old chain. If a callback is stuck inside it (a plug-in that blocks), the
    // chain is not freed: it stays in owned_ and the next publish tries again. Freeing it here would leave that callback
    // iterating freed memory when it resumes.
    for (int i = 0; old && i < 100 && inUse_.load(std::memory_order_seq_cst) == old; ++i)
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    // No callback can pick up a chain that is no longer current_, so any other chain the audio thread is not in is free.
    owned_.erase(std::remove_if(owned_.begin(), owned_.end(),
                                [&](auto& p) { return p.get() != fresh && p.get() != inUse_.load(std::memory_order_seq_cst); }),
                 owned_.end());
}

OSStatus Engine::hardwareListener(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
    auto* e = static_cast<Engine*>(self);
    if (e->onDeviceEvent) e->onDeviceEvent();
    return noErr;
}

OSStatus Engine::volumeListener(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
    auto* e = static_cast<Engine*>(self);
    if (e->onVolumeEvent) e->onVolumeEvent();
    return noErr;
}

OSStatus Engine::activityListener(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
    auto* e = static_cast<Engine*>(self);
    if (e->onActivityEvent) e->onActivityEvent();
    return noErr;
}

void Engine::addListeners() {
    if (listenersOn_) return;
    activityDev_ = driverDevice();
    // The volume: the device's own (output scope, any channel) and the driver's volume and mute controls.
    auto watch = [&](AudioObjectID obj, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, AudioObjectPropertyElement el) {
        AudioObjectPropertyAddress a{sel, scope, el};
        if (AudioObjectAddPropertyListener(obj, &a, &Engine::volumeListener, this) == noErr) volListeners_.push_back({obj, a});
    };
    watch(device_, kAudioLevelControlPropertyScalarValue, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementWildcard);
    watch(device_, kVirtualMainVolume, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementWildcard);
    if (activityDev_ != kAudioObjectUnknown) {
        AudioObjectPropertyAddress la{kAudioObjectPropertyControlList, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 bytes = 0;
        if (AudioObjectGetPropertyDataSize(activityDev_, &la, 0, nullptr, &bytes) == noErr && bytes) {
            std::vector<AudioObjectID> controls(bytes / sizeof(AudioObjectID));
            if (AudioObjectGetPropertyData(activityDev_, &la, 0, nullptr, &bytes, controls.data()) == noErr)
                for (AudioObjectID c : controls) {
                    AudioClassID k = 0;
                    if (!getProp(c, kAudioObjectPropertyClass, k)) continue;
                    if (k == kAudioVolumeControlClassID) watch(c, kAudioLevelControlPropertyScalarValue, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
                    else if (k == kAudioMuteControlClassID) watch(c, kAudioBooleanControlPropertyValue, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain);
                }
        }
    }
    if (activityDev_ != kAudioObjectUnknown) {
        AudioObjectPropertyAddress a{kAudioDevicePropertyDeviceIsRunningSomewhere, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectAddPropertyListener(activityDev_, &a, &Engine::activityListener, this);
    }
    for (auto sel : {kAudioHardwarePropertyDevices, kAudioHardwarePropertyDefaultOutputDevice}) {
        AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectAddPropertyListener(kAudioObjectSystemObject, &a, &Engine::hardwareListener, this);
    }
    for (auto sel : {kAudioDevicePropertyNominalSampleRate, kAudioDevicePropertyDeviceIsAlive}) {
        AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectAddPropertyListener(device_, &a, &Engine::hardwareListener, this);
    }
    listenersOn_ = true;
}

void Engine::removeListeners() {
    if (!listenersOn_) return;
    for (auto& l : volListeners_) AudioObjectRemovePropertyListener(l.obj, &l.addr, &Engine::volumeListener, this);
    volListeners_.clear();
    if (activityDev_ != kAudioObjectUnknown) {
        AudioObjectPropertyAddress a{kAudioDevicePropertyDeviceIsRunningSomewhere, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectRemovePropertyListener(activityDev_, &a, &Engine::activityListener, this);
        activityDev_ = kAudioObjectUnknown;
    }
    for (auto sel : {kAudioHardwarePropertyDevices, kAudioHardwarePropertyDefaultOutputDevice}) {
        AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &a, &Engine::hardwareListener, this);
    }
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
    // Where the system output was before we took it; if that is gone, the chosen output; if that is gone too, any real one.
    auto usable = [](AudioObjectID id) { return id != kAudioObjectUnknown && deviceString(id, kAudioDevicePropertyDeviceUID) != kDriverUID && !outputBuffers(id).empty(); };
    AudioObjectID target = previousDefault_;
    if (!usable(target)) target = findDevice(config().deviceUID);
    if (!usable(target)) target = findDevice(fallbackOutput().uid);
    if (!usable(target)) return;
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

// Runs `slots` in place over l / r. Bypassed or inactive slots fade out over 5 ms and are then skipped, with their latency.
void Engine::runSlots(const std::vector<SlotPtr>& slots, float* l, float* r, int frames, bool bypass) {
    const float step = float(1.0 / (0.005 * rate_));   // 5 ms bypass fade
    for (const SlotPtr& sp : slots) {
        Slot& s = *sp;
        const float target = !bypass && s.wantActive.load(std::memory_order_relaxed) ? 1.f : 0.f;
        if (bypass && s.wet == 0.f && s.matchState.load(std::memory_order_relaxed) == 0) continue;   // bypassed and faded out: no meters either
        const float inL = peakOf(l, frames), inR = peakOf(r, frames);
        raise(s.peakInL, inL);
        raise(s.peakInR, inR);
        const bool inSilent = inL == 0.f && inR == 0.f;
        if (inSilent) s.silentIn += frames; else s.silentIn = 0;
        int match = s.matchState.load(std::memory_order_relaxed);
        if (match == 1) {
            s.loudIn.prepare(rate_);
            s.loudOut.prepare(rate_);
            s.loudIn.setBlocks(Slot::kMatchBlocks);
            s.loudOut.setBlocks(Slot::kMatchBlocks);
            s.matchFilled.store(0, std::memory_order_relaxed);
            s.matchState.store(2, std::memory_order_relaxed);
            match = 2;
        }
        float lufsIn = ShortTermLoudness::kSilence;
        if (match == 2) lufsIn = s.loudIn.process(l, r, frames);
        // What leaves the slot, measured wherever the block ends (processed or skipped).
        const auto measureOut = [&] {
            if (match != 2) return;
            s.matchOut.store(s.loudOut.process(l, r, frames), std::memory_order_relaxed);
            s.matchIn.store(lufsIn, std::memory_order_relaxed);
            s.matchFilled.store(s.loudOut.filled(), std::memory_order_relaxed);
        };
        if ((s.wet == 0.f && target == 0.f) || !s.plugin || s.maxBlock < frames) {
            raise(s.peakOutL, inL);   // skipped: what leaves is what came in
            raise(s.peakOutR, inR);
            measureOut();
            continue;                 // bypassed: no processing, no plugin latency
        }
        if (s.layout == Layout::DualMono && !s.plugin2) {
            raise(s.peakOutL, inL);   // the right-hand instance is not there (yet): skipped
            raise(s.peakOutR, inR);
            measureOut();
            continue;
        }
        // Silence gate: nothing came in for longer than the tail and nothing is coming out, so processing would only burn
        // CPU. The block is already zeros; the plug-in sees the next sound as if it had been fed the silence.
        if (inSilent && s.silentIn >= int64_t(double(s.sleepAfterSeconds.load(std::memory_order_relaxed)) * rate_) &&
            s.quietOut >= int64_t(0.25 * rate_)) {
            measureOut();
            continue;
        }
        if (const uint32_t wv = workgroupVersion_.load(std::memory_order_acquire); s.workgroupSeen != wv) {
            // Said on the audio thread, as the plug-in API asks. (JUCE 8.0.15's AU and VST3 wrappers ignore it; plug-ins
            // that implement it, and later JUCE versions, make use of it.)
            s.plugin->audioWorkgroupContextChanged(workgroup_);
            if (s.plugin2) s.plugin2->audioWorkgroupContextChanged(workgroup_);
            s.workgroupSeen = wv;
        }
        const size_t bytes = size_t(frames) * sizeof(float);
        float* w0 = s.work.getWritePointer(0);
        switch (s.layout) {
        case Layout::Stereo:
        case Layout::StereoToMono:
            std::memcpy(w0, l, bytes);
            std::memcpy(s.work.getWritePointer(1), r, bytes);
            break;
        case Layout::DualMono:
            std::memcpy(w0, l, bytes);
            std::memset(s.work.getWritePointer(1), 0, bytes);
            break;
        case Layout::MonoToStereo:
            for (int f = 0; f < frames; ++f) w0[f] = 0.5f * (l[f] + r[f]);
            std::memset(s.work.getWritePointer(1), 0, bytes);
            break;
        }
        for (int c = 2; c < s.work.getNumChannels(); ++c) std::memset(s.work.getWritePointer(c), 0, bytes);
        s.midi.clear();
        juce::AudioBuffer<float> view(s.work.getArrayOfWritePointers(), s.work.getNumChannels(), frames);
        s.plugin->processBlock(view, s.midi);
        const float* wl = s.work.getReadPointer(0);
        const float* wr = s.work.getReadPointer(1);
        if (s.layout == Layout::DualMono) {
            float* v0 = s.work2.getWritePointer(0);
            std::memcpy(v0, r, bytes);
            for (int c = 1; c < s.work2.getNumChannels(); ++c) std::memset(s.work2.getWritePointer(c), 0, bytes);
            s.midi2.clear();
            juce::AudioBuffer<float> view2(s.work2.getArrayOfWritePointers(), s.work2.getNumChannels(), frames);
            s.plugin2->processBlock(view2, s.midi2);
            wr = s.work2.getReadPointer(0);
        } else if (s.layout == Layout::StereoToMono) {
            wr = wl;
        }
        if (s.wet == 1.f && target == 1.f) {
            std::memcpy(l, wl, size_t(frames) * sizeof(float));
            std::memcpy(r, wr, size_t(frames) * sizeof(float));
        } else {
            float g = s.wet;
            for (int f = 0; f < frames; ++f) {
                g = target > g ? std::min(target, g + step) : std::max(target, g - step);
                l[f] += (wl[f] - l[f]) * g;
                r[f] += (wr[f] - r[f]) * g;
            }
            s.wet = g;
        }
        const float outL = peakOf(l, frames), outR = peakOf(r, frames);
        raise(s.peakOutL, outL);
        raise(s.peakOutR, outR);
        if (outL < 1e-6f && outR < 1e-6f) s.quietOut += frames; else s.quietOut = 0;   // -120 dBFS
        measureOut();
    }
}

void Engine::process(AudioBufferList* out, const AudioTimeStamp* outTime) {
    const uint64_t t0 = mach_absolute_time();
    juce::ScopedNoDenormals noDenormals;
    shared::Block* b = link_.block();

    for (UInt32 i = 0; i < out->mNumberBuffers; ++i) std::memset(out->mBuffers[i].mData, 0, out->mBuffers[i].mDataByteSize);
    if (!b || outMap_.empty()) return;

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
    // Frames the driver has written and the ring still holds form one interval [a, b) of this cycle; the rest is silence.
    // At most two contiguous runs of the ring are deinterleaved, with no per-sample bounds check.
    const int64_t validLo = std::clamp<int64_t>(std::max(start, writeEnd - int64_t(shared::kRingFrames)), start, start + frames);
    const int64_t validHi = std::clamp<int64_t>(std::min(start + frames, writeEnd), validLo, start + frames);
    auto readRing = [&](const float* ring, float* l, float* r, bool count) {
        const int head = int(validLo - start), n = int(validHi - validLo);
        if (head > 0) { std::memset(l, 0, size_t(head) * sizeof(float)); std::memset(r, 0, size_t(head) * sizeof(float)); }
        for (int done = 0; done < n;) {
            const uint32_t idx = uint32_t(validLo + done) & mask;
            const int run = std::min<int>(n - done, int(shared::kRingFrames - idx));
            const float* src = ring + size_t(idx) * shared::kChannels;
            float* dl = l + head + done;
            float* dr = r + head + done;
            for (int f = 0; f < run; ++f) { dl[f] = src[2 * f]; dr[f] = src[2 * f + 1]; }
            done += run;
        }
        const int tail = frames - head - n;
        if (tail > 0) { std::memset(l + head + n, 0, size_t(tail) * sizeof(float)); std::memset(r + head + n, 0, size_t(tail) * sizeof(float)); }
        if (count) silentFrames += frames - n;
    };
    readRing(b->ring, mainL_.data(), mainR_.data(), true);
    if (running && !settling && silentFrames) health_.silent.fetch_add(uint64_t(silentFrames), std::memory_order_relaxed);

    // Plugin chains. The audio thread announces which chain it is in so the control thread can retire old ones.
    const Chain* chain;
    do {
        chain = current_.load(std::memory_order_acquire);
        inUse_.store(chain, std::memory_order_seq_cst);
    } while (chain != current_.load(std::memory_order_seq_cst));
    const bool bypass = bypass_.load(std::memory_order_relaxed);

    // Apps with a chain of their own play into lanes, out of the mix: each lane runs its app's chain and joins the mix
    // here, before the monitor chain. What the apps played, untouched (meters, the unprocessed copy), is the mix plus
    // every lane as it arrived.
    std::memcpy(rawL_.data(), mainL_.data(), size_t(frames) * sizeof(float));
    std::memcpy(rawR_.data(), mainR_.data(), size_t(frames) * sizeof(float));
    // Only the lanes the driver says hold audio are read (it published the mask before the write position we just loaded).
    const uint32_t laneBits = b->laneMask.load(std::memory_order_acquire);
    for (uint32_t lane = 0; lane < shared::kMaxLanes; ++lane) {
        const bool hasChain = chain && lane < chain->lanes.size() && !chain->lanes[lane].empty();
        const bool live = (laneBits >> lane) & 1u;
        if (!live && !hasChain) continue;
        bool sound = false;
        if (live) {
            readRing(b->lanes[lane], laneL_.data(), laneR_.data(), false);
            sound = peakOf(laneL_.data(), frames) > 0.f || peakOf(laneR_.data(), frames) > 0.f;
        } else {   // a chain with nothing playing into it: it still runs, on silence, so its tail rings out
            std::memset(laneL_.data(), 0, size_t(frames) * sizeof(float));
            std::memset(laneR_.data(), 0, size_t(frames) * sizeof(float));
        }
        if (!sound && !hasChain) continue;
        if (sound)
            for (int f = 0; f < frames; ++f) { rawL_[size_t(f)] += laneL_[size_t(f)]; rawR_[size_t(f)] += laneR_[size_t(f)]; }
        if (hasChain) runSlots(chain->lanes[lane], laneL_.data(), laneR_.data(), frames, bypass || chain->appsBypass);   // also while silent: tails ring out
        for (int f = 0; f < frames; ++f) { mainL_[size_t(f)] += laneL_[size_t(f)]; mainR_[size_t(f)] += laneR_[size_t(f)]; }
    }

    // The app mix, kept aside. Each destination takes its own amount of it. Inputs are mixed in afterwards, per send.
    std::memcpy(laneL_.data(), mainL_.data(), size_t(frames) * sizeof(float));
    std::memcpy(laneR_.data(), mainR_.data(), size_t(frames) * sizeof(float));
    if (chain && !chain->system.empty()) runSlots(chain->system, laneL_.data(), laneR_.data(), frames, bypass || chain->appsBypass);

    // Hardware inputs, each through its own chain, captured once. A send is an extra gain on top of the input fader.
    int stored = 0;
    if (chain) {
        stored = std::min(int(chain->inputs.size()), kMaxRoutedInputs);
        for (int i = 0; i < stored; ++i) {
            const InputPath& in = chain->inputs[size_t(i)];
            float* sl = inStoreL_.data() + size_t(i) * size_t(kMaxBlock);
            float* sr = inStoreR_.data() + size_t(i) * size_t(kMaxBlock);
            if (!in.source || in.muted) {
                std::memset(sl, 0, size_t(frames) * sizeof(float));
                std::memset(sr, 0, size_t(frames) * sizeof(float));
                continue;
            }
            in.source->pull(sl, sr, frames);
            runSlots(in.slots, sl, sr, frames, bypass || in.bypass);
            const float g = loadGain(in.gain, 1.f);
            if (g != 1.f)
                for (int f = 0; f < frames; ++f) { sl[f] *= g; sr[f] *= g; }
            if (in.meter) {
                raise(in.meter->l, peakOf(sl, frames));
                raise(in.meter->r, peakOf(sr, frames));
            }
        }
    }
    bool micWritten = false;
    if (chain)
        for (int i = 0; i < stored; ++i) {
            const InputPath& in = chain->inputs[size_t(i)];
            const float send = loadGain(in.toMicGain, in.toMic ? 1.f : 0.f);
            if (send == 0.f) continue;
            const float* sl = inStoreL_.data() + size_t(i) * size_t(kMaxBlock);
            const float* sr = inStoreR_.data() + size_t(i) * size_t(kMaxBlock);
            for (int f = 0; f < frames; ++f) {
                float* dst = &b->mic[size_t(uint32_t(start + f) & mask) * shared::kChannels];
                const float l = sl[f] * send, r = sr[f] * send;
                dst[0] = micWritten ? dst[0] + l : l;
                dst[1] = micWritten ? dst[1] + r : r;
            }
            micWritten = true;
        }
    if (micWritten) b->micWriteEnd.store(start + frames, std::memory_order_release);

    const float pkL = peakOf(rawL_.data(), frames), pkR = peakOf(rawR_.data(), frames);
    raise(meters_.inL, pkL);
    raise(meters_.inR, pkR);
    // The two loudness meters (5.9 us a cycle) run only while a view that shows them is asking (Meters::askLoudness()).
    // A click asks for the window to start over. Applied before this block is measured, so the stored value is silence.
    if (const int reset = resetLoudness_.exchange(0, std::memory_order_acq_rel)) {
        if (reset & 1) {
            loudIn_.reset();
            meters_.lufsIn.store(ShortTermLoudness::kSilence, std::memory_order_relaxed);
        }
        if (reset & 2) {
            loudOut_.reset();
            meters_.lufsOut.store(ShortTermLoudness::kSilence, std::memory_order_relaxed);
        }
    }
    const bool loudWanted = int64_t(outTime->mHostTime - meters_.lufsAsked.load(std::memory_order_relaxed)) < int64_t(loudHoldTicks_);
    if (loudWanted) {
        const int loudBlocks = loudBlocks_.load(std::memory_order_relaxed);
        loudIn_.setBlocks(loudBlocks);
        loudOut_.setBlocks(loudBlocks);
        if (!loudWasWanted_) { loudIn_.reset(); loudOut_.reset(); }   // what is in the window is from before it was looked at
        meters_.lufsIn.store(loudIn_.process(rawL_.data(), rawR_.data(), frames), std::memory_order_relaxed);
    } else if (loudWasWanted_) {
        meters_.lufsIn.store(-200.f, std::memory_order_relaxed);
        meters_.lufsOut.store(-200.f, std::memory_order_relaxed);
    }
    loudWasWanted_ = loudWanted;
    if (pkL > 1e-5f || pkR > 1e-5f) health_.signalCycles.fetch_add(1, std::memory_order_relaxed);

    auto writePair = [&](int pair, const float* l, const float* r) {
        if (mono_) {   // one output channel: the stereo mix folded down (the unprocessed copy has nowhere to go)
            if (pair != 0) return;
            const OutBuf a = outMap_[0];
            auto* p = static_cast<float*>(out->mBuffers[a.buffer].mData) + a.offset;
            for (int f = 0; f < frames; ++f) p[size_t(f) * a.stride] = 0.5f * (l[f] + r[f]);
            return;
        }
        if (pair < 0 || size_t(pair) + 1 >= outMap_.size()) return;
        const OutBuf a = outMap_[size_t(pair)], c = outMap_[size_t(pair) + 1];
        auto* pl = static_cast<float*>(out->mBuffers[a.buffer].mData) + a.offset;
        auto* pr = static_cast<float*>(out->mBuffers[c.buffer].mData) + c.offset;
        for (int f = 0; f < frames; ++f) {
            pl[size_t(f) * a.stride] = l[f];
            pr[size_t(f) * c.stride] = r[f];
        }
    };

    const int mainPair = mainOut_.load(std::memory_order_relaxed);
    // One destination: system sound at `systemGain`, plus each input's own send (already gained by its fader).
    auto mixFrom = [&](float* dstL, float* dstR, float systemGain, auto&& sendAt) {
        if (systemGain == 0.f) {
            std::memset(dstL, 0, size_t(frames) * sizeof(float));
            std::memset(dstR, 0, size_t(frames) * sizeof(float));
        } else if (systemGain == 1.f) {
            std::memcpy(dstL, laneL_.data(), size_t(frames) * sizeof(float));
            std::memcpy(dstR, laneR_.data(), size_t(frames) * sizeof(float));
        } else {
            for (int f = 0; f < frames; ++f) {
                dstL[f] = laneL_[size_t(f)] * systemGain;
                dstR[f] = laneR_[size_t(f)] * systemGain;
            }
        }
        if (!chain) return;
        for (int i = 0; i < stored; ++i) {
            const float s = sendAt(chain->inputs[size_t(i)], i);
            if (s == 0.f) continue;
            const float* sl = inStoreL_.data() + size_t(i) * size_t(kMaxBlock);
            const float* sr = inStoreR_.data() + size_t(i) * size_t(kMaxBlock);
            for (int f = 0; f < frames; ++f) { dstL[f] += sl[f] * s; dstR[f] += sr[f] * s; }
        }
    };

    // The driver volume (the Mac volume keys), ramped so a step never clicks. One strip owns it.
    // hardwareDoesIt: this interface's own level is doing the attenuating, so only mute stays digital.
    auto applyKeys = [&](float* l, float* r, bool hardwareDoesIt) {
        const float target = b->muted.load(std::memory_order_relaxed) ? 0.f
                           : (hardwareDoesIt && hwMode_.load(std::memory_order_relaxed)) ? 1.f
                           : floatBits(b->volumeGainBits.load(std::memory_order_relaxed));
        const uint32_t gen = keysGen_.load(std::memory_order_relaxed);
        if (gen != appliedKeysGen_) {
            appliedKeysGen_ = gen;
            masterGain_ = target;
        }
        if (target == masterGain_ && masterGain_ == 1.f) return;
        const float from = masterGain_;
        const float step = (target - from) / float(std::max(1, frames));
        for (int f = 0; f < frames; ++f) {
            const float g = from + step * float(f + 1);
            l[f] *= g;
            r[f] *= g;
        }
        masterGain_ = target;
    };

    // Further output pairs, each with its own amount of system sound and of every input. Muted ones stay silent
    // (the buffers were zeroed above). The listening pair is written after its own chain, below.
    if (chain)
        for (size_t oi = 0; oi < chain->outputs.size(); ++oi) {
            const OutputPath& o = chain->outputs[oi];
            if (o.muted || (!o.side && o.pair == mainPair)) continue;
            const float sys = loadGain(o.fromSystem, 1.f);
            mixFrom(pathL_.data(), pathR_.data(), sys, [&](const InputPath& in, int) {
                if (oi < in.toOutput.size()) return loadGain(in.toOutput[oi], in.toMix ? 1.f : 0.f);
                return in.toMix ? 1.f : 0.f;
            });
            runSlots(o.slots, pathL_.data(), pathR_.data(), frames, bypass || o.bypass);
            if (o.volumeKeys) {
                applyKeys(pathL_.data(), pathR_.data(), o.side == nullptr);
            } else {
                const float g = loadGain(o.gain, 1.f);
                if (g != 1.f)
                    for (int f = 0; f < frames; ++f) { pathL_[size_t(f)] *= g; pathR_[size_t(f)] *= g; }
            }
            if (o.meter) {
                raise(o.meter->l, peakOf(pathL_.data(), frames));
                raise(o.meter->r, peakOf(pathR_.data(), frames));
            }
            if (o.side) o.side->push(pathL_.data(), pathR_.data(), frames);
            else writePair(o.pair, pathL_.data(), pathR_.data());
        }

    const float mainSys = chain ? loadGain(chain->mainFromSystem, 1.f) : 1.f;
    mixFrom(mainL_.data(), mainR_.data(), mainSys, [&](const InputPath& in, int) {
        return loadGain(in.toMain, in.toMix ? 1.f : 0.f);
    });

    // The monitor chain, over everything.
    int match = chainMatchState_.load(std::memory_order_relaxed);
    if (match == 1) {
        matchIn_.prepare(rate_);
        matchOut_.prepare(rate_);
        matchIn_.setBlocks(Slot::kMatchBlocks);
        matchOut_.setBlocks(Slot::kMatchBlocks);
        chainMatchFilled_.store(0, std::memory_order_relaxed);
        chainMatchState_.store(2, std::memory_order_relaxed);
        match = 2;
    }
    const float matchLufsIn = match == 2 ? matchIn_.process(mainL_.data(), mainR_.data(), frames) : 0.f;
    if (chain) runSlots(chain->slots, mainL_.data(), mainR_.data(), frames, bypass || chain->mainBypass);
    if (match == 2) {
        chainMatchOut_.store(matchOut_.process(mainL_.data(), mainR_.data(), frames), std::memory_order_relaxed);
        chainMatchIn_.store(matchLufsIn, std::memory_order_relaxed);
        chainMatchFilled_.store(matchOut_.filled(), std::memory_order_relaxed);
    }
    inUse_.store(nullptr, std::memory_order_release);

    // Meters see the chain's output; isolated listening only changes what reaches the monitors.
    const float outPkL = peakOf(mainL_.data(), frames), outPkR = peakOf(mainR_.data(), frames);   // scanned once, fed to every meter
    raise(meters_.outL, outPkL);
    raise(meters_.outR, outPkR);
    {
        const float o = std::max(meters_.outL.load(std::memory_order_relaxed), meters_.outR.load(std::memory_order_relaxed));
        raise(meters_.panelOut, o);
        raise(meters_.iconL, outPkL);
        raise(meters_.iconR, outPkR);
    }
    if (loudWanted) meters_.lufsOut.store(loudOut_.process(mainL_.data(), mainR_.data(), frames), std::memory_order_relaxed);
    if (const uint32_t v = edgeVersion_.load(std::memory_order_acquire); v != edgeApplied_) {
        double edges[4];
        for (int i = 0; i < 4; ++i) edges[i] = edgeHz_[i].load(std::memory_order_relaxed);
        monitor_.setEdges(edges);
        edgeApplied_ = v;
    }
    monitor_.process(mainL_.data(), mainR_.data(), frames, MonChannel(monChannel_.load(std::memory_order_relaxed)),
                     MonBand(monBand_.load(std::memory_order_relaxed)));
    // Master volume sits on the main pair, unless a further output was given the volume keys.
    if (!chain || chain->mainHasVolumeKeys) {
        applyKeys(mainL_.data(), mainR_.data(), true);
    } else {
        const float g = chain->mainMuted ? 0.f : loadGain(chain->mainGain, 1.f);
        if (g != 1.f)
            for (int f = 0; f < frames; ++f) { mainL_[size_t(f)] *= g; mainR_[size_t(f)] *= g; }
    }
    writePair(mainPair, mainL_.data(), mainR_.data());

    playHead_.samples.fetch_add(frames, std::memory_order_relaxed);
    health_.cycles.fetch_add(1, std::memory_order_relaxed);
    const uint64_t used = uint64_t(double(mach_absolute_time() - t0) * nsPerTick_);
    uint64_t m = health_.maxCallbackNs.load(std::memory_order_relaxed);
    while (used > m && !health_.maxCallbackNs.compare_exchange_weak(m, used, std::memory_order_relaxed)) {}
}

}  // namespace zh::engine
