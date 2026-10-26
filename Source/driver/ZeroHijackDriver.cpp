// Zero Hijack virtual output device: an AudioServerPlugIn that runs inside coreaudiod.
// It owns no clock of its own while the app is attached: sample times come from the app's model of the
// physical interface's clock, so the app can read the ring at the same sample numbers with no resampling.
#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <servers/bootstrap.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include "shared/ZHShared.h"

using namespace zh::shared;

namespace {

enum : AudioObjectID { kObjPlugIn = kAudioObjectPlugInObject, kObjDevice = 2, kObjStream = 3, kObjVolume = 4, kObjMute = 5 };

// Output volume and mute, so macOS' volume keys and menu-bar slider work while Zero Hijack is the system output.
// The driver only stores them; the app applies the gain after the plugin chain.
constexpr Float32 kMinDb = -64.f, kMaxDb = 0.f;
std::atomic<Float32> gVolume{1.f};   // scalar 0..1
std::atomic<UInt32> gMute{0};
Float32 scalarToDb(Float32 s) { return s <= 0.f ? kMinDb : kMinDb + (kMaxDb - kMinDb) * std::sqrt(std::clamp(s, 0.f, 1.f)); }
Float32 dbToScalar(Float32 db) { const Float32 t = (std::clamp(db, kMinDb, kMaxDb) - kMinDb) / (kMaxDb - kMinDb); return t * t; }
Float32 scalarToGain(Float32 s) { return s <= 0.f ? 0.f : std::pow(10.f, scalarToDb(s) / 20.f); }

constexpr UInt32 kZeroTimeStampPeriod = 4096;
// Frames the HAL must stay ahead of the physical interface's own lead so the ring is full when the app reads.
// The app knows the interface's buffer size and asks for the value it needs; this is only the starting point.
std::atomic<UInt32> gSafety{96};
constexpr UInt64 kChangeSafety = 1;   // RequestDeviceConfigurationChange action: apply the app's requested safety offset
constexpr Float64 kRates[] = {44100.0, 48000.0, 96000.0};

AudioServerPlugInHostRef gHost = nullptr;
std::atomic<UInt32> gRefCount{1};
pthread_mutex_t gMutex = PTHREAD_MUTEX_INITIALIZER;
UInt64 gIOCount = 0;
Float64 gRate = 48000.0;
Float64 gPendingRate = 0.0;

// Free-running clock, used while no app is attached.
UInt64 gFreeAnchorHost = 0;
UInt64 gFreeZeroCount = 0;
UInt64 gSeed = 1;
bool gWasSlaved = false;
UInt32 gLastEpoch = 0;
double gTicksPerSecond = 1e9;

std::atomic<Block*> gBlock{nullptr};

// Clients of the device (one per stream a process opens), so the IO thread can map a client to its process.
struct Client {
    std::atomic<UInt32> id{0};   // 0 = free
    std::atomic<pid_t> pid{0};
    float gain = 1.f;            // IO thread only: last gain applied, ramped towards the wanted one
};
Client gClients[kMaxClients];

float floatFromBits(uint32_t b) {
    float f;
    std::memcpy(&f, &b, sizeof f);
    return f;
}
uint32_t bitsFromFloat(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof b);
    return b;
}

void publishVolume(Block* b) {
    if (!b) return;
    const Float32 v = gVolume.load();
    b->volumeScalarBits.store(bitsFromFloat(v), std::memory_order_relaxed);
    b->volumeGainBits.store(bitsFromFloat(scalarToGain(v)), std::memory_order_relaxed);
    b->muted.store(gMute.load(), std::memory_order_release);
}

double hostTicksPerFrame(double rate) { return gTicksPerSecond / rate; }

double fromBits(uint64_t b) {
    double d;
    std::memcpy(&d, &b, sizeof d);
    return d;
}

// ---------------------------------------------------------------- Mach attach service
void* attachThread(void*) {
    mach_port_t port = MACH_PORT_NULL;
    if (bootstrap_check_in(bootstrap_port, kServiceName, &port) != KERN_SUCCESS) return nullptr;
    for (;;) {
        AttachReceive m{};
        kern_return_t kr = mach_msg(&m.msg.header, MACH_RCV_MSG, 0, sizeof m, port, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        if (kr != KERN_SUCCESS) continue;

        Block* fresh = nullptr;
        const bool complex = (m.msg.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0;
        if (complex && m.msg.body.msgh_descriptor_count == 1 && m.msg.magic == kMagic &&
            m.msg.size >= sizeof(Block) && m.msg.memory.name != MACH_PORT_NULL) {
            mach_vm_address_t addr = 0;
            kr = mach_vm_map(mach_task_self(), &addr, m.msg.size, 0, VM_FLAGS_ANYWHERE, m.msg.memory.name, 0, FALSE,
                             VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE);
            if (kr == KERN_SUCCESS) {
                auto* b = reinterpret_cast<Block*>(addr);
                if (b->magic == kMagic && b->version == kVersion && b->ringFrames == kRingFrames &&
                    b->channels == kChannels) {
                    fresh = b;
                } else {
                    mach_vm_deallocate(mach_task_self(), addr, m.msg.size);
                }
            }
        }
        if (complex && m.msg.memory.name != MACH_PORT_NULL) mach_port_deallocate(mach_task_self(), m.msg.memory.name);

        static mach_vm_size_t currentSize = 0;
        Block* old = gBlock.exchange(fresh, std::memory_order_acq_rel);
        mach_vm_size_t oldSize = currentSize;
        currentSize = fresh ? m.msg.size : 0;
        if (fresh) {
            fresh->sampleRateBits.store(0, std::memory_order_relaxed);
            double r = gRate;
            uint64_t bits;
            std::memcpy(&bits, &r, sizeof bits);
            fresh->sampleRateBits.store(bits, std::memory_order_relaxed);
            fresh->appliedSafety.store(gSafety.load(), std::memory_order_relaxed);
            publishVolume(fresh);
            fresh->driverAttached.store(1, std::memory_order_release);
        }
        if (old) {
            usleep(100'000);   // the IO thread may still be inside the old mapping
            mach_vm_deallocate(mach_task_self(), reinterpret_cast<mach_vm_address_t>(old), oldSize);
        }
    }
    return nullptr;
}

// Watches for the app asking for a different safety offset. Changing it needs a configuration change, which
// the HAL performs with IO stopped, so it is requested only when the value really differs.
void* safetyThread(void*) {
    for (;;) {
        usleep(250'000);
        Block* b = gBlock.load(std::memory_order_acquire);
        if (!b || !gHost) continue;
        const UInt32 want = b->requestedSafety.load(std::memory_order_acquire);
        if (b->appliedSafety.load() == 0) b->appliedSafety.store(gSafety.load());
        if (want >= 16 && want <= 16384 && want != gSafety.load()) gHost->RequestDeviceConfigurationChange(gHost, kObjDevice, kChangeSafety, nullptr);
    }
    return nullptr;
}

// ---------------------------------------------------------------- property helpers
struct Out {
    UInt32 capacity;
    void* data;     // null while answering a size query
    UInt32* size;

    template <typename T>
    OSStatus value(const T& v) {
        *size = sizeof(T);
        if (!data) return kAudioHardwareNoError;
        if (capacity < sizeof(T)) return kAudioHardwareBadPropertySizeError;
        std::memcpy(data, &v, sizeof(T));
        return kAudioHardwareNoError;
    }
    template <typename T>
    OSStatus array(const T* p, UInt32 n) {
        UInt32 fit = data ? std::min<UInt32>(n, capacity / sizeof(T)) : n;
        *size = fit * sizeof(T);
        if (data && fit) std::memcpy(data, p, *size);
        return kAudioHardwareNoError;
    }
    OSStatus string(CFStringRef s) { return value<CFStringRef>(s); }
};

AudioStreamBasicDescription streamFormat(Float64 rate) {
    AudioStreamBasicDescription f{};
    f.mSampleRate = rate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagsNativeEndian | kAudioFormatFlagIsPacked;
    f.mBytesPerPacket = kChannels * sizeof(float);
    f.mFramesPerPacket = 1;
    f.mBytesPerFrame = kChannels * sizeof(float);
    f.mChannelsPerFrame = kChannels;
    f.mBitsPerChannel = 32;
    return f;
}

OSStatus getProperty(AudioObjectID obj, const AudioObjectPropertyAddress* a, UInt32 qualSize, const void* qual,
                     Out out) {
    const UInt32 sel = a->mSelector;
    // Properties every object answers.
    switch (obj) {
    case kObjPlugIn:
        switch (sel) {
        case kAudioObjectPropertyBaseClass: return out.value<AudioClassID>(kAudioObjectClassID);
        case kAudioObjectPropertyClass: return out.value<AudioClassID>(kAudioPlugInClassID);
        case kAudioObjectPropertyOwner: return out.value<AudioObjectID>(kAudioObjectUnknown);
        case kAudioObjectPropertyManufacturer: return out.string(CFSTR("Zero Hijack"));
        case kAudioObjectPropertyOwnedObjects:
        case kAudioPlugInPropertyDeviceList: {
            AudioObjectID d = kObjDevice;
            return out.array(&d, 1);
        }
        case kAudioPlugInPropertyTranslateUIDToDevice: {
            if (qualSize != sizeof(CFStringRef) || !qual) return kAudioHardwareBadPropertySizeError;
            CFStringRef uid = *static_cast<const CFStringRef*>(qual);
            AudioObjectID d = (uid && CFStringCompare(uid, CFSTR("com.zerohijack.device"), 0) == kCFCompareEqualTo)
                                  ? AudioObjectID(kObjDevice) : AudioObjectID(kAudioObjectUnknown);
            return out.value(d);
        }
        case kAudioPlugInPropertyResourceBundle: return out.string(CFSTR(""));
        }
        break;
    case kObjDevice:
        switch (sel) {
        case kAudioObjectPropertyBaseClass: return out.value<AudioClassID>(kAudioObjectClassID);
        case kAudioObjectPropertyClass: return out.value<AudioClassID>(kAudioDeviceClassID);
        case kAudioObjectPropertyOwner: return out.value<AudioObjectID>(kObjPlugIn);
        case kAudioObjectPropertyName: return out.string(CFSTR("Zero Hijack"));
        case kAudioObjectPropertyManufacturer: return out.string(CFSTR("Zero Hijack"));
        case kAudioObjectPropertyOwnedObjects: {
            if (a->mScope == kAudioObjectPropertyScopeInput) return out.array<AudioObjectID>(nullptr, 0);
            AudioObjectID owned[3] = {kObjStream, kObjVolume, kObjMute};
            return out.array(owned, 3);
        }
        case kAudioDevicePropertyDeviceUID: return out.string(CFSTR("com.zerohijack.device"));
        case kAudioDevicePropertyModelUID: return out.string(CFSTR("com.zerohijack.device.model"));
        case kAudioDevicePropertyTransportType: return out.value<UInt32>(kAudioDeviceTransportTypeVirtual);
        case kAudioDevicePropertyRelatedDevices: {
            AudioObjectID d = kObjDevice;
            return out.array(&d, 1);
        }
        case kAudioDevicePropertyClockDomain: return out.value<UInt32>(0);
        case kAudioDevicePropertyDeviceIsAlive: return out.value<UInt32>(1);
        case kAudioDevicePropertyDeviceIsRunning: {
            pthread_mutex_lock(&gMutex);
            UInt32 running = gIOCount > 0;
            pthread_mutex_unlock(&gMutex);
            return out.value(running);
        }
        case kAudioDevicePropertyDeviceCanBeDefaultDevice: return out.value<UInt32>(1);
        case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice: return out.value<UInt32>(1);
        case kAudioDevicePropertyLatency: return out.value<UInt32>(0);
        case kAudioDevicePropertyStreams: {
            if (a->mScope == kAudioObjectPropertyScopeInput) return out.array<AudioObjectID>(nullptr, 0);
            AudioObjectID s = kObjStream;
            return out.array(&s, 1);
        }
        case kAudioObjectPropertyControlList: {
            AudioObjectID controls[2] = {kObjVolume, kObjMute};
            return out.array(controls, 2);
        }
        case kAudioDevicePropertySafetyOffset: return out.value<UInt32>(a->mScope == kAudioObjectPropertyScopeInput ? 0 : gSafety.load());
        case kAudioDevicePropertyNominalSampleRate: {
            pthread_mutex_lock(&gMutex);
            Float64 r = gRate;
            pthread_mutex_unlock(&gMutex);
            return out.value(r);
        }
        case kAudioDevicePropertyAvailableNominalSampleRates: {
            AudioValueRange r[3];
            for (int i = 0; i < 3; ++i) r[i] = {kRates[i], kRates[i]};
            return out.array(r, 3);
        }
        case kAudioDevicePropertyIsHidden: return out.value<UInt32>(0);
        case kAudioDevicePropertyZeroTimeStampPeriod: return out.value<UInt32>(kZeroTimeStampPeriod);
        case kAudioDevicePropertyPreferredChannelsForStereo: {
            UInt32 ch[2] = {1, 2};
            return out.array(ch, 2);
        }
        }
        break;
    case kObjVolume:
        switch (sel) {
        case kAudioObjectPropertyBaseClass: return out.value<AudioClassID>(kAudioLevelControlClassID);
        case kAudioObjectPropertyClass: return out.value<AudioClassID>(kAudioVolumeControlClassID);
        case kAudioObjectPropertyOwner: return out.value<AudioObjectID>(kObjDevice);
        case kAudioObjectPropertyOwnedObjects: return out.array<AudioObjectID>(nullptr, 0);
        case kAudioControlPropertyScope: return out.value<AudioObjectPropertyScope>(kAudioObjectPropertyScopeOutput);
        case kAudioControlPropertyElement: return out.value<AudioObjectPropertyElement>(kAudioObjectPropertyElementMain);
        case kAudioLevelControlPropertyScalarValue: return out.value<Float32>(gVolume.load());
        case kAudioLevelControlPropertyDecibelValue: return out.value<Float32>(scalarToDb(gVolume.load()));
        case kAudioLevelControlPropertyDecibelRange: return out.value<AudioValueRange>({kMinDb, kMaxDb});
        case kAudioLevelControlPropertyConvertScalarToDecibels:
        case kAudioLevelControlPropertyConvertDecibelsToScalar: {
            // In-out: the value to convert arrives in the same buffer the answer goes to.
            *out.size = sizeof(Float32);
            if (!out.data) return kAudioHardwareNoError;
            if (out.capacity < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
            Float32 v;
            std::memcpy(&v, out.data, sizeof v);
            v = sel == kAudioLevelControlPropertyConvertScalarToDecibels ? scalarToDb(v) : dbToScalar(v);
            std::memcpy(out.data, &v, sizeof v);
            return kAudioHardwareNoError;
        }
        }
        break;
    case kObjMute:
        switch (sel) {
        case kAudioObjectPropertyBaseClass: return out.value<AudioClassID>(kAudioBooleanControlClassID);
        case kAudioObjectPropertyClass: return out.value<AudioClassID>(kAudioMuteControlClassID);
        case kAudioObjectPropertyOwner: return out.value<AudioObjectID>(kObjDevice);
        case kAudioObjectPropertyOwnedObjects: return out.array<AudioObjectID>(nullptr, 0);
        case kAudioControlPropertyScope: return out.value<AudioObjectPropertyScope>(kAudioObjectPropertyScopeOutput);
        case kAudioControlPropertyElement: return out.value<AudioObjectPropertyElement>(kAudioObjectPropertyElementMain);
        case kAudioBooleanControlPropertyValue: return out.value<UInt32>(gMute.load());
        }
        break;
    case kObjStream:
        switch (sel) {
        case kAudioObjectPropertyBaseClass: return out.value<AudioClassID>(kAudioObjectClassID);
        case kAudioObjectPropertyClass: return out.value<AudioClassID>(kAudioStreamClassID);
        case kAudioObjectPropertyOwner: return out.value<AudioObjectID>(kObjDevice);
        case kAudioObjectPropertyOwnedObjects: return out.array<AudioObjectID>(nullptr, 0);
        case kAudioStreamPropertyIsActive: return out.value<UInt32>(1);
        case kAudioStreamPropertyDirection: return out.value<UInt32>(0);   // output
        case kAudioStreamPropertyTerminalType: return out.value<UInt32>(kAudioStreamTerminalTypeLine);
        case kAudioStreamPropertyStartingChannel: return out.value<UInt32>(1);
        case kAudioStreamPropertyLatency: return out.value<UInt32>(0);
        case kAudioStreamPropertyVirtualFormat:
        case kAudioStreamPropertyPhysicalFormat: {
            pthread_mutex_lock(&gMutex);
            Float64 r = gRate;
            pthread_mutex_unlock(&gMutex);
            return out.value(streamFormat(r));
        }
        case kAudioStreamPropertyAvailableVirtualFormats:
        case kAudioStreamPropertyAvailablePhysicalFormats: {
            AudioStreamRangedDescription f[3];
            for (int i = 0; i < 3; ++i) f[i] = {streamFormat(kRates[i]), {kRates[i], kRates[i]}};
            return out.array(f, 3);
        }
        }
        break;
    }
    return kAudioHardwareUnknownPropertyError;
}

// ---------------------------------------------------------------- driver interface
HRESULT QueryInterface(void* driver, REFIID uuid, LPVOID* out) {
    CFUUIDRef req = CFUUIDCreateFromUUIDBytes(nullptr, uuid);
    HRESULT result = E_NOINTERFACE;
    if (CFEqual(req, IUnknownUUID) || CFEqual(req, kAudioServerPlugInDriverInterfaceUUID)) {
        gRefCount.fetch_add(1);
        *out = driver;
        result = S_OK;
    }
    CFRelease(req);
    return result;
}
ULONG AddRef(void*) { return gRefCount.fetch_add(1) + 1; }
ULONG Release(void*) { return gRefCount.fetch_sub(1) - 1; }

OSStatus Initialize(AudioServerPlugInDriverRef, AudioServerPlugInHostRef host) {
    gHost = host;
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    gTicksPerSecond = 1e9 * double(tb.denom) / double(tb.numer);
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_create(&t, &attr, attachThread, nullptr);
    pthread_create(&t, &attr, safetyThread, nullptr);
    pthread_attr_destroy(&attr);
    return kAudioHardwareNoError;
}

OSStatus CreateDevice(AudioServerPlugInDriverRef, CFDictionaryRef, const AudioServerPlugInClientInfo*, AudioObjectID*) {
    return kAudioHardwareUnsupportedOperationError;
}
OSStatus DestroyDevice(AudioServerPlugInDriverRef, AudioObjectID) { return kAudioHardwareUnsupportedOperationError; }
OSStatus AddDeviceClient(AudioServerPlugInDriverRef, AudioObjectID, const AudioServerPlugInClientInfo* info) {
    if (!info) return kAudioHardwareNoError;
    for (auto& c : gClients) {
        UInt32 expected = 0;
        if (c.id.load() != 0) continue;
        c.pid.store(info->mProcessID);
        c.gain = 1.f;
        if (c.id.compare_exchange_strong(expected, info->mClientID)) break;
    }
    return kAudioHardwareNoError;
}
OSStatus RemoveDeviceClient(AudioServerPlugInDriverRef, AudioObjectID, const AudioServerPlugInClientInfo* info) {
    if (!info) return kAudioHardwareNoError;
    for (auto& c : gClients)
        if (c.id.load() == info->mClientID) c.id.store(0);
    return kAudioHardwareNoError;
}

OSStatus PerformDeviceConfigurationChange(AudioServerPlugInDriverRef, AudioObjectID dev, UInt64 action, void*) {
    if (dev != kObjDevice) return kAudioHardwareBadObjectError;
    if (action == kChangeSafety) {
        if (Block* b = gBlock.load()) {
            const UInt32 want = b->requestedSafety.load();
            if (want >= 16 && want <= 16384) gSafety = want;
            b->appliedSafety.store(gSafety.load(), std::memory_order_release);
        }
        return kAudioHardwareNoError;
    }
    // A rate change also takes the safety offset the app asked for: one configuration change instead of two.
    if (Block* b = gBlock.load()) {
        const UInt32 want = b->requestedSafety.load();
        if (want >= 16 && want <= 16384) gSafety = want;
        b->appliedSafety.store(gSafety.load(), std::memory_order_release);
    }
    pthread_mutex_lock(&gMutex);
    if (gPendingRate > 0) gRate = gPendingRate;
    gPendingRate = 0;
    gFreeAnchorHost = mach_absolute_time();
    gFreeZeroCount = 0;
    ++gSeed;
    Float64 r = gRate;
    pthread_mutex_unlock(&gMutex);
    if (Block* b = gBlock.load()) {
        uint64_t bits;
        std::memcpy(&bits, &r, sizeof bits);
        b->sampleRateBits.store(bits, std::memory_order_release);
    }
    return kAudioHardwareNoError;
}
OSStatus AbortDeviceConfigurationChange(AudioServerPlugInDriverRef, AudioObjectID, UInt64, void*) {
    pthread_mutex_lock(&gMutex);
    gPendingRate = 0;
    pthread_mutex_unlock(&gMutex);
    return kAudioHardwareNoError;
}

Boolean HasProperty(AudioServerPlugInDriverRef, AudioObjectID obj, pid_t, const AudioObjectPropertyAddress* a) {
    UInt32 size = 0;
    return getProperty(obj, a, 0, nullptr, Out{0, nullptr, &size}) != kAudioHardwareUnknownPropertyError;
}

OSStatus IsPropertySettable(AudioServerPlugInDriverRef, AudioObjectID obj, pid_t, const AudioObjectPropertyAddress* a,
                            Boolean* settable) {
    UInt32 size = 0;
    if (getProperty(obj, a, 0, nullptr, Out{0, nullptr, &size}) == kAudioHardwareUnknownPropertyError)
        return kAudioHardwareUnknownPropertyError;
    switch (a->mSelector) {
    case kAudioDevicePropertyNominalSampleRate:
    case kAudioStreamPropertyVirtualFormat:
    case kAudioStreamPropertyPhysicalFormat: *settable = true; break;
    case kAudioLevelControlPropertyScalarValue:
    case kAudioLevelControlPropertyDecibelValue: *settable = obj == kObjVolume; break;
    case kAudioBooleanControlPropertyValue: *settable = obj == kObjMute; break;
    default: *settable = false;
    }
    return kAudioHardwareNoError;
}

OSStatus GetPropertyDataSize(AudioServerPlugInDriverRef, AudioObjectID obj, pid_t, const AudioObjectPropertyAddress* a,
                             UInt32 qualSize, const void* qual, UInt32* size) {
    return getProperty(obj, a, qualSize, qual, Out{0, nullptr, size});
}

OSStatus GetPropertyData(AudioServerPlugInDriverRef, AudioObjectID obj, pid_t, const AudioObjectPropertyAddress* a,
                         UInt32 qualSize, const void* qual, UInt32 capacity, UInt32* size, void* data) {
    return getProperty(obj, a, qualSize, qual, Out{capacity, data, size});
}

OSStatus SetPropertyData(AudioServerPlugInDriverRef, AudioObjectID obj, pid_t, const AudioObjectPropertyAddress* a,
                         UInt32 qualSize, const void*, UInt32 size, const void* data) {
    // Volume and mute: store, hand to the app through the shared block, tell the HAL so every client sees the change.
    if (obj == kObjVolume && (a->mSelector == kAudioLevelControlPropertyScalarValue || a->mSelector == kAudioLevelControlPropertyDecibelValue)) {
        if (size != sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
        Float32 v = *static_cast<const Float32*>(data);
        v = a->mSelector == kAudioLevelControlPropertyDecibelValue ? dbToScalar(v) : std::clamp(v, 0.f, 1.f);
        if (v != gVolume.load()) {
            gVolume = v;
            publishVolume(gBlock.load());
            if (gHost) {
                const AudioObjectPropertyAddress changed[2] = {
                    {kAudioLevelControlPropertyScalarValue, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain},
                    {kAudioLevelControlPropertyDecibelValue, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain}};
                gHost->PropertiesChanged(gHost, kObjVolume, 2, changed);
            }
        }
        return kAudioHardwareNoError;
    }
    if (obj == kObjMute && a->mSelector == kAudioBooleanControlPropertyValue) {
        if (size != sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
        const UInt32 m = *static_cast<const UInt32*>(data) ? 1 : 0;
        if (m != gMute.load()) {
            gMute = m;
            publishVolume(gBlock.load());
            if (gHost) {
                const AudioObjectPropertyAddress changed{kAudioBooleanControlPropertyValue, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
                gHost->PropertiesChanged(gHost, kObjMute, 1, &changed);
            }
        }
        return kAudioHardwareNoError;
    }
    Float64 want = 0;
    if (obj == kObjDevice && a->mSelector == kAudioDevicePropertyNominalSampleRate) {
        if (size != sizeof(Float64)) return kAudioHardwareBadPropertySizeError;
        want = *static_cast<const Float64*>(data);
    } else if (obj == kObjStream &&
               (a->mSelector == kAudioStreamPropertyVirtualFormat || a->mSelector == kAudioStreamPropertyPhysicalFormat)) {
        if (size != sizeof(AudioStreamBasicDescription)) return kAudioHardwareBadPropertySizeError;
        const auto* f = static_cast<const AudioStreamBasicDescription*>(data);
        if (f->mFormatID != kAudioFormatLinearPCM || f->mChannelsPerFrame != kChannels || f->mBitsPerChannel != 32 ||
            !(f->mFormatFlags & kAudioFormatFlagIsFloat))
            return kAudioDeviceUnsupportedFormatError;
        want = f->mSampleRate;
    } else {
        return kAudioHardwareUnknownPropertyError;
    }
    if (std::none_of(std::begin(kRates), std::end(kRates), [&](Float64 r) { return r == want; }))
        return kAudioDeviceUnsupportedFormatError;
    pthread_mutex_lock(&gMutex);
    gPendingRate = want;
    bool changed = want != gRate;
    pthread_mutex_unlock(&gMutex);
    if (changed && gHost) gHost->RequestDeviceConfigurationChange(gHost, kObjDevice, 0, nullptr);
    return kAudioHardwareNoError;
}

OSStatus StartIO(AudioServerPlugInDriverRef, AudioObjectID dev, UInt32) {
    if (dev != kObjDevice) return kAudioHardwareBadObjectError;
    pthread_mutex_lock(&gMutex);
    if (gIOCount == 0) {
        gFreeAnchorHost = mach_absolute_time();
        gFreeZeroCount = 0;
        ++gSeed;
        if (Block* b = gBlock.load()) b->ioRunning.store(0, std::memory_order_release);
    }
    ++gIOCount;
    pthread_mutex_unlock(&gMutex);
    return kAudioHardwareNoError;
}

OSStatus StopIO(AudioServerPlugInDriverRef, AudioObjectID dev, UInt32) {
    if (dev != kObjDevice) return kAudioHardwareBadObjectError;
    pthread_mutex_lock(&gMutex);
    if (gIOCount > 0 && --gIOCount == 0) {
        if (Block* b = gBlock.load()) b->ioRunning.store(0, std::memory_order_release);
    }
    pthread_mutex_unlock(&gMutex);
    return kAudioHardwareNoError;
}

OSStatus GetZeroTimeStamp(AudioServerPlugInDriverRef, AudioObjectID dev, UInt32, Float64* outSample, UInt64* outHost,
                          UInt64* outSeed) {
    if (dev != kObjDevice) return kAudioHardwareBadObjectError;
    pthread_mutex_lock(&gMutex);
    const UInt64 now = mach_absolute_time();
    Block* b = gBlock.load(std::memory_order_acquire);

    bool slaved = false;
    double aSample = 0, tpf = 0;
    UInt64 aHost = 0;
    UInt32 epoch = 0;
    if (b && now - b->heartbeatHost.load(std::memory_order_acquire) < UInt64(gTicksPerSecond)) {
        for (int tries = 0; tries < 4 && !slaved; ++tries) {
            uint32_t s1 = b->anchorSeq.load(std::memory_order_acquire);
            if (s1 & 1) continue;
            aSample = fromBits(b->anchorSampleBits.load(std::memory_order_relaxed));
            aHost = b->anchorHost.load(std::memory_order_relaxed);
            tpf = fromBits(b->ticksPerFrameBits.load(std::memory_order_relaxed));
            epoch = b->epoch.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            slaved = s1 == b->anchorSeq.load(std::memory_order_relaxed) && tpf > 0;
        }
    }
    if (slaved != gWasSlaved || (slaved && epoch != gLastEpoch)) {
        ++gSeed;
        gWasSlaved = slaved;
        gLastEpoch = epoch;
    }

    if (slaved) {
        const double nowSample = aSample + (double(now) - double(aHost)) / tpf;
        const double k = std::floor(nowSample / kZeroTimeStampPeriod);
        const double zeroSample = k * kZeroTimeStampPeriod;
        *outSample = zeroSample;
        *outHost = UInt64(double(aHost) + (zeroSample - aSample) * tpf);
    } else {
        const double ticksPerPeriod = hostTicksPerFrame(gRate) * kZeroTimeStampPeriod;
        UInt64 count = UInt64(double(now - gFreeAnchorHost) / ticksPerPeriod);
        if (count > gFreeZeroCount) gFreeZeroCount = count;
        *outSample = double(gFreeZeroCount * kZeroTimeStampPeriod);
        *outHost = gFreeAnchorHost + UInt64(double(gFreeZeroCount) * ticksPerPeriod);
    }
    *outSeed = gSeed;
    pthread_mutex_unlock(&gMutex);
    return kAudioHardwareNoError;
}

OSStatus WillDoIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32 op, Boolean* willDo,
                           Boolean* inPlace) {
    *willDo = op == kAudioServerPlugInIOOperationWriteMix || op == kAudioServerPlugInIOOperationProcessOutput;
    *inPlace = true;
    return kAudioHardwareNoError;
}
OSStatus BeginIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo*) {
    return kAudioHardwareNoError;
}
OSStatus EndIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo*) {
    return kAudioHardwareNoError;
}

// One client's audio before the mix: apply the gain the app set for its process and measure the result.
void processClient(Block* b, UInt32 clientID, float* data, UInt32 frames) {
    int slot = -1;
    for (int i = 0; i < int(kMaxClients); ++i)
        if (gClients[i].id.load(std::memory_order_relaxed) == clientID) { slot = i; break; }
    if (slot < 0) return;
    Client& c = gClients[slot];
    const pid_t pid = c.pid.load(std::memory_order_relaxed);
    float want = 1.f;
    for (auto& g : b->gains)
        if (g.pid.load(std::memory_order_acquire) == pid) { want = floatFromBits(g.gainBits.load(std::memory_order_relaxed)); break; }
    if (!(want >= 0.f && want <= 8.f)) want = 1.f;

    float peak = 0.f;
    if (want == 1.f && c.gain == 1.f) {
        for (UInt32 i = 0; i < frames * kChannels; ++i) peak = std::max(peak, std::fabs(data[i]));
    } else {
        // Ramp over the buffer so a volume change never clicks.
        const float from = c.gain, step = frames ? (want - from) / float(frames) : 0.f;
        for (UInt32 f = 0; f < frames; ++f) {
            const float g = from + step * float(f + 1);
            for (UInt32 ch = 0; ch < kChannels; ++ch) {
                float& v = data[f * kChannels + ch];
                v *= g;
                peak = std::max(peak, std::fabs(v));
            }
        }
        c.gain = want;
    }
    ClientPeak& p = b->peaks[slot];
    if (p.pid.load(std::memory_order_relaxed) != pid) {
        p.pid.store(pid, std::memory_order_relaxed);
        p.peakBits.store(bitsFromFloat(peak), std::memory_order_release);
    } else if (peak > floatFromBits(p.peakBits.load(std::memory_order_relaxed))) {
        p.peakBits.store(bitsFromFloat(peak), std::memory_order_release);
    }
}

OSStatus DoIOOperation(AudioServerPlugInDriverRef, AudioObjectID, AudioObjectID, UInt32 clientID, UInt32 op, UInt32 frames,
                       const AudioServerPlugInIOCycleInfo* info, void* main, void*) {
    Block* b = gBlock.load(std::memory_order_acquire);
    if (!b || !main) return kAudioHardwareNoError;
    if (op == kAudioServerPlugInIOOperationProcessOutput) {
        processClient(b, clientID, static_cast<float*>(main), frames);
        return kAudioHardwareNoError;
    }
    if (op != kAudioServerPlugInIOOperationWriteMix) return kAudioHardwareNoError;

    const float* in = static_cast<const float*>(main);
    int64_t start = int64_t(info->mOutputTime.mSampleTime);
    if (frames > kRingFrames) {
        in += size_t(frames - kRingFrames) * kChannels;
        start += frames - kRingFrames;
        frames = kRingFrames;
    }
    const uint32_t mask = kRingFrames - 1;
    const uint32_t idx = uint32_t(start) & mask;
    const uint32_t first = std::min<uint32_t>(frames, kRingFrames - idx);
    std::memcpy(&b->ring[size_t(idx) * kChannels], in, size_t(first) * kChannels * sizeof(float));
    if (first < frames)
        std::memcpy(&b->ring[0], in + size_t(first) * kChannels, size_t(frames - first) * kChannels * sizeof(float));
    b->lastCycleFrames.store(frames, std::memory_order_relaxed);
    b->cyclesWritten.fetch_add(1, std::memory_order_relaxed);
    b->writeEnd.store(start + frames, std::memory_order_release);
    b->ioRunning.store(1, std::memory_order_release);   // first write of this session
    return kAudioHardwareNoError;
}

AudioServerPlugInDriverInterface gInterface = {
    nullptr, QueryInterface, AddRef, Release, Initialize, CreateDevice, DestroyDevice, AddDeviceClient,
    RemoveDeviceClient, PerformDeviceConfigurationChange, AbortDeviceConfigurationChange, HasProperty,
    IsPropertySettable, GetPropertyDataSize, GetPropertyData, SetPropertyData, StartIO, StopIO, GetZeroTimeStamp,
    WillDoIOOperation, BeginIOOperation, DoIOOperation, EndIOOperation};
AudioServerPlugInDriverInterface* gInterfacePtr = &gInterface;
AudioServerPlugInDriverRef gDriverRef = &gInterfacePtr;

}  // namespace

extern "C" __attribute__((visibility("default"))) void* ZeroHijackDriverFactory(CFAllocatorRef, CFUUIDRef type) {
    if (!CFEqual(type, kAudioServerPlugInTypeUUID)) return nullptr;
    return gDriverRef;
}
