// Zero Hijack virtual output device: an AudioServerPlugIn that runs inside coreaudiod.
// It owns no clock of its own while the app is attached: sample times come from the app's model of the
// physical interface's clock, so the app can read the ring at the same sample numbers with no resampling.
#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <os/log.h>
#include <os/os_sync_wait_on_address.h>
#include <pthread.h>
#include <servers/bootstrap.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "shared/ZHShared.h"

using namespace zh::shared;

namespace {

enum : AudioObjectID { kObjPlugIn = kAudioObjectPlugInObject, kObjDevice = 2, kObjStream = 3, kObjVolume = 4, kObjMute = 5, kObjInStream = 6 };

// Output volume and mute, so macOS' volume keys and menu-bar slider work while Zero Hijack is the system output.
// The driver only stores them; the app applies the gain after the plugin chain.
constexpr Float32 kMinDb = -64.f, kMaxDb = 0.f;
std::atomic<Float32> gVolume{1.f};   // scalar 0..1
std::atomic<UInt32> gMute{0};
Float32 scalarToDb(Float32 s) { return s <= 0.f ? kMinDb : kMinDb + (kMaxDb - kMinDb) * std::sqrt(std::clamp(s, 0.f, 1.f)); }
Float32 dbToScalar(Float32 db) { const Float32 t = (std::clamp(db, kMinDb, kMaxDb) - kMinDb) / (kMaxDb - kMinDb); return t * t; }
Float32 scalarToGain(Float32 s) { return s <= 0.f ? 0.f : std::pow(10.f, scalarToDb(s) / 20.f); }

os_log_t gLog = os_log_create("com.zerohijack.driver", "driver");

// Frames between the device's zero time stamps. Short at low rates so a time stamp is never half a second apart.
UInt32 zeroPeriodFor(Float64 rate) { return rate < 32000.0 ? 1024 : 4096; }
// Frames the HAL must stay ahead of the physical interface's own lead so the ring is full when the app reads.
// The app knows the interface's buffer size and asks for the value it needs; this is only the starting point.
std::atomic<UInt32> gSafety{96};
constexpr UInt64 kChangeSafety = 1;   // RequestDeviceConfigurationChange action: apply the app's requested safety offset
// Every rate the HAL may ask of an interface (Bluetooth headsets drop to 16 or 24 kHz while their microphone is open):
// the device has to follow whatever the output device runs at, so it accepts them all.
constexpr Float64 kRates[] = {8000.0, 16000.0, 22050.0, 24000.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0};
constexpr UInt32 kRateCount = sizeof kRates / sizeof kRates[0];

AudioServerPlugInHostRef gHost = nullptr;
std::atomic<UInt32> gRefCount{1};
pthread_mutex_t gMutex = PTHREAD_MUTEX_INITIALIZER;
UInt64 gIOCount = 0;
// Written under gMutex (configuration changes, StartIO); atomic so that GetZeroTimeStamp, on the IO thread, takes no lock:
// a property write must never be able to delay an IO cycle.
std::atomic<Float64> gRate{48000.0};
Float64 gPendingRate = 0.0;
std::atomic<UInt32> gZeroPeriod{4096};

// Free-running clock, used while no app is attached. gFreeZeroCount, gSeed, gWasSlaved and gLastEpoch are also written
// by GetZeroTimeStamp, which is the only IO-thread caller.
std::atomic<UInt64> gFreeAnchorHost{0};
std::atomic<UInt64> gFreeZeroCount{0};
std::atomic<UInt64> gSeed{1};
std::atomic<bool> gWasSlaved{false};
std::atomic<UInt32> gLastEpoch{0};
double gTicksPerSecond = 1e9;

std::atomic<Block*> gBlock{nullptr};

// Clients of the device (one per stream a process opens), so the IO thread can map a client to its process.
struct Client {
    std::atomic<UInt32> id{0};   // 0 = free
    std::atomic<pid_t> pid{0};
    char bundleID[kBundleIDBytes] = {};   // written before id is published
    // IO thread only: last gain applied, ramped towards the wanted one; negative until the client's first buffer, which
    // starts at the wanted gain.
    float gain = -1.f;
    // IO thread only: where this process's entry in Block::gains was last found (-1: it has none), and under which
    // Block::routesVersion; the tables are scanned again only when the app changed them. Without a pid entry, the gain
    // and lane of the bundle entry that matched.
    int gainIdx = -1;
    uint32_t gainVersion = ~0u;
    Block* gainBlock = nullptr;
    float bundleGain = 1.f;
    int32_t bundleLane = -1;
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

// ---------------------------------------------------------------- who may attach
// The block the app hands over carries the audio of everything the Mac plays, and this code runs inside coreaudiod, so
// the Mach service must not be open to any local process: it would hand all system audio to whoever asks (without the
// system-audio-recording prompt macOS asks of taps) or knock the real app off. The kernel appends the sender's audit
// token to each message; it is checked against a code requirement stored in the driver bundle by the installer
// ("identifier ... and certificate leaf = H..."), so only the app signed with the release identity gets in.
std::atomic<bool> gHidden{true};
dispatch_semaphore_t gWatchWake = dispatch_semaphore_create(0);   // see watchThread()
std::atomic<pid_t> gOwnerPid{0};
std::atomic<uid_t> gOwnerUid{0};
std::atomic<UInt64> gAttachTick{0};
CFStringRef gRequirementText = nullptr;
SecRequirementRef gRequirement = nullptr;

constexpr UInt64 kAppStaleSeconds = 2;     // without a pulse for this long the app counts as gone
constexpr UInt64 kAttachGraceSeconds = 3;  // a fresh attach has until its engine starts to pulse

void loadRequirement() {
    CFBundleRef bundle = CFBundleGetBundleWithIdentifier(CFSTR("com.zerohijack.driver"));
    CFURLRef url = bundle ? CFBundleCopyResourceURL(bundle, CFSTR("AppRequirement"), CFSTR("txt"), nullptr) : nullptr;
    char path[1024] = {};
    const bool havePath = url && CFURLGetFileSystemRepresentation(url, true, reinterpret_cast<UInt8*>(path), sizeof path);
    if (url) CFRelease(url);
    char text[1024] = {};
    if (havePath) {
        if (FILE* f = fopen(path, "r")) {
            const size_t n = fread(text, 1, sizeof text - 1, f);
            fclose(f);
            text[n] = 0;
        }
    }
    CFStringRef raw = text[0] ? CFStringCreateWithCString(nullptr, text, kCFStringEncodingUTF8) : nullptr;
    if (raw) {
        CFMutableStringRef trimmed = CFStringCreateMutableCopy(nullptr, 0, raw);
        CFRelease(raw);
        CFStringTrimWhitespace(trimmed);
        SecRequirementRef req = nullptr;
        if (CFStringGetLength(trimmed) > 0 && SecRequirementCreateWithString(trimmed, kSecCSDefaultFlags, &req) == errSecSuccess) {
            gRequirement = req;
            gRequirementText = trimmed;
            return;
        }
        CFRelease(trimmed);
    }
    os_log_error(gLog, "no usable AppRequirement.txt in the driver bundle: every attach will be refused");
}

bool senderIsTheApp(const audit_token_t& token) {
    if (!gRequirement) return false;
    CFDataRef tokenData = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(&token), sizeof token);
    const void* keys[] = {kSecGuestAttributeAudit};
    const void* values[] = {tokenData};
    CFDictionaryRef attrs = CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    SecCodeRef guest = nullptr;
    OSStatus st = SecCodeCopyGuestWithAttributes(nullptr, attrs, kSecCSDefaultFlags, &guest);
    bool ok = false;
    if (st == errSecSuccess && guest) {
        st = SecCodeCheckValidity(guest, kSecCSDefaultFlags, gRequirement);
        ok = st == errSecSuccess;
        if (!ok) os_log_error(gLog, "attach refused: code requirement not met (OSStatus %d)", int(st));
        CFRelease(guest);
    } else {
        os_log_error(gLog, "attach refused: cannot identify the sender (OSStatus %d)", int(st));
    }
    CFRelease(attrs);
    CFRelease(tokenData);
    return ok;
}

pid_t tokenPid(const audit_token_t& t) { return pid_t(t.val[5]); }
uid_t tokenUid(const audit_token_t& t) { return uid_t(t.val[1]); }

// The app pulses from its own thread, so an engine restart does not look like a dead app; a killed app stops at once.
bool appAlive(Block* b) {
    if (!b) return false;
    const UInt64 now = mach_absolute_time();
    const UInt64 pulse = b->appPulseHost.load(std::memory_order_acquire);
    if (pulse && now >= pulse && now - pulse < kAppStaleSeconds * UInt64(gTicksPerSecond)) return true;
    const UInt64 attached = gAttachTick.load(std::memory_order_acquire);
    return attached && now - attached < kAttachGraceSeconds * UInt64(gTicksPerSecond);
}

void updateVisibility() {
    const bool alive = appAlive(gBlock.load(std::memory_order_acquire));
    if (gHidden.load() != alive) return;   // already in the right state (hidden == !alive)
    gHidden.store(!alive);
    os_log(gLog, "device %{public}s", alive ? "visible" : "hidden");
    if (!gHost) return;
    const AudioObjectPropertyAddress changed{kAudioDevicePropertyIsHidden, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    gHost->PropertiesChanged(gHost, kObjDevice, 1, &changed);
}

void sendReply(const mach_msg_header_t& in, AttachStatus status, uint32_t ownerUid = 0) {
    if (in.msgh_remote_port == MACH_PORT_NULL) return;
    AttachReply r{};
    r.header.msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(in.msgh_bits), 0);
    r.header.msgh_size = sizeof r;
    r.header.msgh_remote_port = in.msgh_remote_port;
    r.header.msgh_id = in.msgh_id + 100;
    r.magic = kMagic;
    r.status = uint32_t(status);
    r.driverVersion = kVersion;
    r.ownerUid = ownerUid;
    if (mach_msg(&r.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof r, 0, MACH_PORT_NULL, 200, MACH_PORT_NULL) != KERN_SUCCESS)
        mach_msg_destroy(&r.header);
}

// ---------------------------------------------------------------- refused senders
// The service is open to every local process and the signature check costs about half a millisecond on a single thread,
// so a process that keeps sending would slow the real app's attach (measured: 45 times slower under 8 flooding threads).
// A sender that was refused is remembered for a few seconds (by pid and pid version, which the kernel puts in the audit
// token and which a reused pid does not share), and its messages are answered without the check or a log line.
constexpr UInt64 kRefusalMemorySeconds = 5;
constexpr int kRefusalSlots = 32;
struct Refusal { pid_t pid = 0; int pidVersion = 0; UInt64 tick = 0; };
Refusal gRefused[kRefusalSlots];   // only the attach thread touches it
int gRefusedNext = 0;

int tokenPidVersion(const audit_token_t& t) { return int(t.val[7]); }

bool recentlyRefused(const audit_token_t& t) {
    const UInt64 now = mach_absolute_time();
    for (auto& r : gRefused)
        if (r.pid == pid_t(t.val[5]) && r.pidVersion == tokenPidVersion(t) && r.tick && now - r.tick < kRefusalMemorySeconds * UInt64(gTicksPerSecond)) return true;
    return false;
}

void rememberRefusal(const audit_token_t& t) {
    gRefused[gRefusedNext] = {pid_t(t.val[5]), tokenPidVersion(t), mach_absolute_time()};
    gRefusedNext = (gRefusedNext + 1) % kRefusalSlots;
}

// ---------------------------------------------------------------- Mach attach service
void* attachThread(void*) {
    mach_port_t port = MACH_PORT_NULL;
    if (bootstrap_check_in(bootstrap_port, kServiceName, &port) != KERN_SUCCESS) {
        os_log_error(gLog, "bootstrap_check_in failed: the Mach service is not available");
        return nullptr;
    }
    static mach_vm_size_t currentSize = 0;
    for (;;) {
        AttachReceive m{};
        kern_return_t kr = mach_msg(&m.msg.header,
                                    MACH_RCV_MSG | MACH_RCV_TRAILER_TYPE(MACH_MSG_TRAILER_FORMAT_0) | MACH_RCV_TRAILER_ELEMENTS(MACH_RCV_TRAILER_AUDIT),
                                    0, sizeof m, port, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
        if (kr != KERN_SUCCESS) continue;

        const bool complex = (m.msg.header.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0;
        const bool hasMemory = complex && m.msg.body.msgh_descriptor_count == 1 && m.msg.memory.name != MACH_PORT_NULL;
        auto finish = [&](AttachStatus st, uint32_t ownerUid = 0) {
            if (hasMemory) mach_port_deallocate(mach_task_self(), m.msg.memory.name);
            sendReply(m.msg.header, st, ownerUid);
        };

        const bool trailerOk = m.trailer.msgh_trailer_type == MACH_MSG_TRAILER_FORMAT_0 && m.trailer.msgh_trailer_size >= sizeof(mach_msg_audit_trailer_t);
        if (!trailerOk || m.msg.magic != kMagic) { finish(AttachStatus::BadMessage); continue; }
        const audit_token_t token = m.trailer.msgh_audit;
        const pid_t senderPid = tokenPid(token);
        const uid_t senderUid = tokenUid(token);

        // The app asks with a send-once reply right; anything else is not the app, and costs no signature check.
        if (MACH_MSGH_BITS_REMOTE(m.msg.header.msgh_bits) != MACH_MSG_TYPE_PORT_SEND_ONCE || recentlyRefused(token)) { finish(AttachStatus::Refused); continue; }
        if (!senderIsTheApp(token)) { rememberRefusal(token); finish(AttachStatus::Refused); continue; }

        Block* current = gBlock.load(std::memory_order_acquire);
        const pid_t owner = gOwnerPid.load();
        const bool ownerGone = !current || owner == 0 || (::kill(owner, 0) != 0 && errno == ESRCH) || !appAlive(current);
        if (current && !ownerGone && owner != senderPid) {
            finish(AttachStatus::Busy, gOwnerUid.load());
            continue;
        }

        Block* fresh = nullptr;
        const bool detach = !hasMemory && m.msg.size == 0;
        if (!detach) {
            if (!hasMemory || m.msg.appVersion != kVersion || m.msg.size != mach_vm_round_page(sizeof(Block))) {
                finish(m.msg.appVersion != kVersion ? AttachStatus::BadVersion : AttachStatus::BadMessage);
                continue;
            }
            mach_vm_address_t addr = 0;
            kr = mach_vm_map(mach_task_self(), &addr, m.msg.size, 0, VM_FLAGS_ANYWHERE, m.msg.memory.name, 0, FALSE,
                             VM_PROT_READ | VM_PROT_WRITE, VM_PROT_READ | VM_PROT_WRITE, VM_INHERIT_NONE);
            if (kr != KERN_SUCCESS) { finish(AttachStatus::BadMessage); continue; }
            auto* b = reinterpret_cast<Block*>(addr);
            if (b->magic == kMagic && b->version == kVersion && b->ringFrames == kRingFrames && b->channels == kChannels) {
                fresh = b;
            } else {
                mach_vm_deallocate(mach_task_self(), addr, m.msg.size);
                finish(AttachStatus::BadVersion);
                continue;
            }
        }
        if (hasMemory) mach_port_deallocate(mach_task_self(), m.msg.memory.name);

        Block* old = gBlock.exchange(fresh, std::memory_order_acq_rel);
        mach_vm_size_t oldSize = currentSize;
        currentSize = fresh ? m.msg.size : 0;
        if (fresh) {
            gOwnerPid.store(senderPid);
            gOwnerUid.store(senderUid);
            gAttachTick.store(mach_absolute_time(), std::memory_order_release);
            double r;
            pthread_mutex_lock(&gMutex);
            r = gRate;
            pthread_mutex_unlock(&gMutex);
            uint64_t bits;
            std::memcpy(&bits, &r, sizeof bits);
            fresh->sampleRateBits.store(bits, std::memory_order_relaxed);
            fresh->appliedSafety.store(gSafety.load(), std::memory_order_relaxed);
            fresh->driverPulseHost.store(mach_absolute_time(), std::memory_order_relaxed);
            publishVolume(fresh);
            fresh->driverAttached.store(1, std::memory_order_release);
            os_log(gLog, "attached: pid %d, uid %u", int(senderPid), unsigned(senderUid));
        } else {
            gOwnerPid.store(0);
            gOwnerUid.store(0);
            gAttachTick.store(0, std::memory_order_release);
            os_log(gLog, "detached by pid %d", int(senderPid));
        }
        updateVisibility();
        dispatch_semaphore_signal(gWatchWake);
        sendReply(m.msg.header, AttachStatus::Ok);
        if (old) {
            usleep(100'000);   // the IO thread may still be inside the old mapping
            mach_vm_deallocate(mach_task_self(), reinterpret_cast<mach_vm_address_t>(old), oldSize);
        }
    }
    return nullptr;
}

// Watches over the block four times a second: shows or hides the device depending on whether a live app is attached,
// lets the app know the driver still has its block, and applies a different safety offset when the app asks for one
// (changing it needs a configuration change, which the HAL performs with IO stopped).
// With nothing attached there is nothing to watch: the thread sleeps until an attach signals it. With an app that is gone (the
// device hidden), it only looks every few seconds, in case the app was merely suspended and pulses again.
void* watchThread(void*) {
    for (;;) {
        Block* peek = gBlock.load(std::memory_order_acquire);
        if (!peek) dispatch_semaphore_wait(gWatchWake, DISPATCH_TIME_FOREVER);
        else if (gHidden.load()) dispatch_semaphore_wait(gWatchWake, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
        else usleep(250'000);
        Block* b = gBlock.load(std::memory_order_acquire);
        if (b) b->driverPulseHost.store(mach_absolute_time(), std::memory_order_release);
        updateVisibility();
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
            if (a->mScope == kAudioObjectPropertyScopeInput) { AudioObjectID s = kObjInStream; return out.array(&s, 1); }
            if (a->mScope == kAudioObjectPropertyScopeOutput) {
                AudioObjectID owned[3] = {kObjStream, kObjVolume, kObjMute};
                return out.array(owned, 3);
            }
            AudioObjectID owned[4] = {kObjStream, kObjInStream, kObjVolume, kObjMute};
            return out.array(owned, 4);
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
            if (a->mScope == kAudioObjectPropertyScopeInput) { AudioObjectID s = kObjInStream; return out.array(&s, 1); }
            if (a->mScope == kAudioObjectPropertyScopeOutput) { AudioObjectID s = kObjStream; return out.array(&s, 1); }
            AudioObjectID s[2] = {kObjStream, kObjInStream};
            return out.array(s, 2);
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
            AudioValueRange r[kRateCount];
            for (UInt32 i = 0; i < kRateCount; ++i) r[i] = {kRates[i], kRates[i]};
            return out.array(r, kRateCount);
        }
        // Hidden while no live app is attached, so macOS never keeps the system output on a device nobody is playing.
        case kAudioDevicePropertyIsHidden: return out.value<UInt32>(gHidden.load() ? 1 : 0);
        case kAudioDevicePropertyZeroTimeStampPeriod: {
            pthread_mutex_lock(&gMutex);
            UInt32 period = gZeroPeriod;
            pthread_mutex_unlock(&gMutex);
            return out.value(period);
        }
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
    case kObjInStream:
        switch (sel) {
        case kAudioObjectPropertyBaseClass: return out.value<AudioClassID>(kAudioObjectClassID);
        case kAudioObjectPropertyClass: return out.value<AudioClassID>(kAudioStreamClassID);
        case kAudioObjectPropertyOwner: return out.value<AudioObjectID>(kObjDevice);
        case kAudioObjectPropertyOwnedObjects: return out.array<AudioObjectID>(nullptr, 0);
        case kAudioStreamPropertyIsActive: return out.value<UInt32>(1);
        case kAudioStreamPropertyDirection: return out.value<UInt32>(obj == kObjInStream ? 1 : 0);   // 1 input: the virtual mic
        case kAudioStreamPropertyTerminalType:
            return out.value<UInt32>(obj == kObjInStream ? kAudioStreamTerminalTypeMicrophone : kAudioStreamTerminalTypeLine);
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
            AudioStreamRangedDescription f[kRateCount];
            for (UInt32 i = 0; i < kRateCount; ++i) f[i] = {streamFormat(kRates[i]), {kRates[i], kRates[i]}};
            return out.array(f, kRateCount);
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
    loadRequirement();
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    gTicksPerSecond = 1e9 * double(tb.denom) / double(tb.numer);
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_create(&t, &attr, attachThread, nullptr);
    pthread_create(&t, &attr, watchThread, nullptr);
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
        c.bundleID[0] = 0;
        if (info->mBundleID) CFStringGetCString(info->mBundleID, c.bundleID, sizeof c.bundleID, kCFStringEncodingUTF8);
        c.gain = -1.f;
        c.gainVersion = ~0u;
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
    gZeroPeriod = zeroPeriodFor(gRate);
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
    } else if ((obj == kObjStream || obj == kObjInStream) &&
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

// The app stops its output while nothing plays. A client starting now would play into a clock nobody reads until the app's
// output is back, and that first stretch of its sound would be lost: as a hardware driver does while its device powers up,
// StartIO asks the app to start and returns once the app's clock is live (or after kStartWaitSeconds).
constexpr double kStartWaitSeconds = 1.5;
void waitForPausedApp() {
    pthread_mutex_lock(&gMutex);
    const bool first = gIOCount == 0;
    pthread_mutex_unlock(&gMutex);
    Block* b = gBlock.load(std::memory_order_acquire);
    if (!first || !b || !b->appPaused.load(std::memory_order_acquire) || !appAlive(b)) return;
    const UInt64 asked = mach_absolute_time();
    b->startRequests.fetch_add(1, std::memory_order_release);
    os_sync_wake_by_address_all(&b->startRequests, sizeof(uint32_t), OS_SYNC_WAKE_BY_ADDRESS_SHARED);
    const UInt64 deadline = asked + UInt64(kStartWaitSeconds * gTicksPerSecond);
    while (gBlock.load(std::memory_order_acquire) == b && b->heartbeatHost.load(std::memory_order_acquire) < asked) {
        if (mach_absolute_time() > deadline) {
            os_log(gLog, "StartIO: the app did not start its output in time");
            return;
        }
        usleep(1000);
    }
}

OSStatus StartIO(AudioServerPlugInDriverRef, AudioObjectID dev, UInt32) {
    if (dev != kObjDevice) return kAudioHardwareBadObjectError;
    waitForPausedApp();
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
    const UInt64 now = mach_absolute_time();
    Block* b = gBlock.load(std::memory_order_acquire);
    const Float64 rate = gRate.load();
    const UInt32 period = gZeroPeriod.load();

    bool slaved = false;
    double aSample = 0, tpf = 0;
    UInt64 aHost = 0;
    UInt32 epoch = 0;
    if (b && now - b->heartbeatHost.load(std::memory_order_acquire) < UInt64(gTicksPerSecond)) {
        const double nominal = hostTicksPerFrame(rate);
        for (int tries = 0; tries < 4 && !slaved; ++tries) {
            uint32_t s1 = b->anchorSeq.load(std::memory_order_acquire);
            if (s1 & 1) continue;
            aSample = fromBits(b->anchorSampleBits.load(std::memory_order_relaxed));
            aHost = b->anchorHost.load(std::memory_order_relaxed);
            tpf = fromBits(b->ticksPerFrameBits.load(std::memory_order_relaxed));
            epoch = b->epoch.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            // The app writes these numbers and this code runs inside coreaudiod: anything that is not a plausible clock
            // (not finite, a rate far from the nominal one, an anchor in the far future or past) is not used.
            const bool sane = std::isfinite(aSample) && std::isfinite(tpf) && tpf > nominal * 0.9 && tpf < nominal * 1.1 &&
                              aHost <= now + UInt64(gTicksPerSecond) && now - std::min(now, aHost) < UInt64(gTicksPerSecond) * 5;
            slaved = s1 == b->anchorSeq.load(std::memory_order_relaxed) && sane;
        }
    }
    if (slaved != gWasSlaved.load() || (slaved && epoch != gLastEpoch.load())) {
        ++gSeed;
        gWasSlaved = slaved;
        gLastEpoch = epoch;
    }

    if (slaved) {
        const double nowSample = aSample + (double(now) - double(aHost)) / tpf;
        const double k = std::floor(nowSample / period);
        const double zeroSample = k * period;
        const double hostD = double(aHost) + (zeroSample - aSample) * tpf;
        if (std::isfinite(zeroSample) && std::isfinite(hostD) && hostD > 0 && hostD < 9.0e18) {
            *outSample = zeroSample;
            *outHost = UInt64(hostD);
        } else {
            slaved = false;
        }
    }
    if (!slaved) {
        const double ticksPerPeriod = hostTicksPerFrame(rate) * period;
        const UInt64 anchor = gFreeAnchorHost.load();
        UInt64 zeros = gFreeZeroCount.load();
        const UInt64 count = UInt64(double(now - anchor) / ticksPerPeriod);
        if (count > zeros) gFreeZeroCount = zeros = count;
        *outSample = double(zeros * period);
        *outHost = anchor + UInt64(double(zeros) * ticksPerPeriod);
    }
    *outSeed = gSeed.load();
    return kAudioHardwareNoError;
}

OSStatus WillDoIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32 op, Boolean* willDo,
                           Boolean* inPlace) {
    *willDo = op == kAudioServerPlugInIOOperationWriteMix || op == kAudioServerPlugInIOOperationProcessOutput ||
              op == kAudioServerPlugInIOOperationReadInput;
    *inPlace = true;
    return kAudioHardwareNoError;
}
OSStatus BeginIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo*) {
    return kAudioHardwareNoError;
}
OSStatus EndIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo*) {
    return kAudioHardwareNoError;
}

// IO cycle in which each lane was last written. A lane nobody played into this cycle is cleared at WriteMix time, so a
// lane never plays stale audio. IO thread only.
UInt64 gLaneCycle[kMaxLanes] = {};

// Adds one client's audio into its lane at the cycle's sample times; the first client of a cycle clears the span first.
void addToLane(Block* b, uint32_t lane, const float* data, UInt32 frames, const AudioServerPlugInIOCycleInfo* info) {
    if (!info || !std::isfinite(info->mOutputTime.mSampleTime) || frames > kRingFrames) return;
    float* ring = b->lanes[lane];
    const bool first = gLaneCycle[lane] != info->mIOCycleCounter;
    gLaneCycle[lane] = info->mIOCycleCounter;
    const uint32_t mask = kRingFrames - 1;
    const int64_t start = int64_t(info->mOutputTime.mSampleTime);
    for (UInt32 f = 0; f < frames; ++f) {
        float* dst = &ring[size_t(uint32_t(start + f) & mask) * kChannels];
        for (UInt32 ch = 0; ch < kChannels; ++ch) dst[ch] = first ? data[f * kChannels + ch] : dst[ch] + data[f * kChannels + ch];
    }
}

// Lanes in use: a lane enters the mask when a client plays into it and leaves it once it has been idle for kLaneHoldFrames
// (the app reads the ring a little behind the driver, so the tail of the last write must stay readable), cleared as a whole
// at that moment. Lanes outside the mask are never touched, which keeps their 256 KB pages clean and lets the app skip
// reading them.
constexpr int64_t kLaneHoldFrames = 8192;
int64_t gLaneLastEnd[kMaxLanes] = {};   // first frame after the lane's last write; IO thread only
uint32_t gLaneMask = 0;                 // IO thread only; mirrored in Block::laneMask

// WriteMix: lanes in the mask that no client played into this cycle get silence over the cycle's span.
void updateLanes(Block* b, int64_t start, uint32_t frames, UInt64 cycle) {
    const uint32_t mask = kRingFrames - 1;
    const uint32_t idx = uint32_t(start) & mask;
    const uint32_t first = std::min<uint32_t>(frames, kRingFrames - idx);
    const uint32_t before = gLaneMask;
    for (uint32_t l = 0; l < kMaxLanes; ++l) {
        const uint32_t bit = 1u << l;
        if (gLaneCycle[l] == cycle) {
            gLaneMask |= bit;
            gLaneLastEnd[l] = start + frames;
            continue;
        }
        if (!(gLaneMask & bit)) continue;
        const int64_t idle = start - gLaneLastEnd[l];
        if (idle > kLaneHoldFrames || idle < 0) {   // idle for long enough, or the sample numbering started over
            std::memset(b->lanes[l], 0, sizeof b->lanes[l]);
            gLaneMask &= ~bit;
            continue;
        }
        std::memset(&b->lanes[l][size_t(idx) * kChannels], 0, size_t(first) * kChannels * sizeof(float));
        if (first < frames) std::memset(&b->lanes[l][0], 0, size_t(frames - first) * kChannels * sizeof(float));
    }
    if (gLaneMask != before || b->laneMask.load(std::memory_order_relaxed) != gLaneMask) b->laneMask.store(gLaneMask, std::memory_order_release);
}

// The app's entry for the client's bundle id (the longest that matches), into c.bundleGain and c.bundleLane. False when
// the app was rewriting the table.
bool lookUpBundle(Block* b, Client& c) {
    const uint32_t seq = b->bundleGainsSeq.load(std::memory_order_acquire);
    if (seq & 1) return false;
    float gain = 1.f;
    int32_t lane = -1;
    size_t best = 0;
    const size_t own = strnlen(c.bundleID, sizeof c.bundleID);
    for (const BundleGain& e : b->bundleGains) {
        const size_t n = strnlen(e.bundleID, sizeof e.bundleID);
        if (n == 0 || n == sizeof e.bundleID || n > own || n <= best) continue;
        if (std::memcmp(e.bundleID, c.bundleID, n) != 0 || (n < own && c.bundleID[n] != '.')) continue;
        best = n;
        gain = floatFromBits(e.gainBits);
        lane = e.lane;
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (b->bundleGainsSeq.load(std::memory_order_relaxed) != seq) return false;
    c.bundleGain = gain;
    c.bundleLane = lane;
    return true;
}

// One client's audio before the mix: apply the gain the app set for its process and measure the result. A process the
// app gave a lane goes there instead of into the mix.
void processClient(Block* b, UInt32 clientID, float* data, UInt32 frames, const AudioServerPlugInIOCycleInfo* info) {
    int slot = -1;
    for (int i = 0; i < int(kMaxClients); ++i)
        if (gClients[i].id.load(std::memory_order_relaxed) == clientID) { slot = i; break; }
    if (slot < 0) return;
    Client& c = gClients[slot];
    const pid_t pid = c.pid.load(std::memory_order_relaxed);
    float want = 1.f;
    int32_t lane = -1;
    const uint32_t version = b->routesVersion.load(std::memory_order_acquire);
    if (c.gainBlock != b || c.gainVersion != version || (c.gainIdx >= 0 && b->gains[c.gainIdx].pid.load(std::memory_order_acquire) != pid)) {
        c.gainIdx = -1;
        for (int i = 0; i < int(kMaxClients); ++i)
            if (b->gains[i].pid.load(std::memory_order_acquire) == pid) { c.gainIdx = i; break; }
        // The app is rewriting the bundle table: keep what was found and look again next cycle.
        if (c.gainIdx >= 0 || lookUpBundle(b, c)) {
            c.gainBlock = b;
            c.gainVersion = version;
        }
    }
    if (c.gainIdx >= 0) {
        const AppGain& g = b->gains[c.gainIdx];
        want = floatFromBits(g.gainBits.load(std::memory_order_relaxed));
        lane = g.lane.load(std::memory_order_relaxed);
    } else {
        want = c.bundleGain;
        lane = c.bundleLane;
    }
    if (!(want >= 0.f && want <= 8.f)) want = 1.f;
    if (c.gain < 0.f) c.gain = want;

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
    if (lane >= 0 && lane < int32_t(kMaxLanes)) {
        addToLane(b, uint32_t(lane), data, frames, info);
        std::memset(data, 0, size_t(frames) * kChannels * sizeof(float));   // out of the mix: the app adds it after its chain
    }
}


OSStatus DoIOOperation(AudioServerPlugInDriverRef, AudioObjectID, AudioObjectID, UInt32 clientID, UInt32 op, UInt32 frames,
                       const AudioServerPlugInIOCycleInfo* info, void* main, void*) {
    Block* b = gBlock.load(std::memory_order_acquire);
    if (!b || !main) return kAudioHardwareNoError;
    if (op == kAudioServerPlugInIOOperationProcessOutput) {
        processClient(b, clientID, static_cast<float*>(main), frames, info);
        return kAudioHardwareNoError;
    }
    if (op == kAudioServerPlugInIOOperationReadInput) {
        // The virtual mic: what the app wrote at these sample numbers, silence where it has not (or no longer holds it).
        auto* dst = static_cast<float*>(main);
        std::memset(dst, 0, size_t(frames) * kChannels * sizeof(float));
        if (!info || !std::isfinite(info->mInputTime.mSampleTime)) return kAudioHardwareNoError;
        const int64_t start = int64_t(info->mInputTime.mSampleTime);
        const int64_t end = b->micWriteEnd.load(std::memory_order_acquire);
        const int64_t lo = std::max(start, end - int64_t(kRingFrames)), hi = std::min(start + int64_t(frames), end);
        const uint32_t mask = kRingFrames - 1;
        for (int64_t s = lo; s < hi; ++s) {
            const float* src = &b->mic[size_t(uint32_t(s) & mask) * kChannels];
            for (UInt32 ch = 0; ch < kChannels; ++ch) dst[size_t(s - start) * kChannels + ch] = src[ch];
        }
        return kAudioHardwareNoError;
    }
    if (op != kAudioServerPlugInIOOperationWriteMix) return kAudioHardwareNoError;

    if (!std::isfinite(info->mOutputTime.mSampleTime)) return kAudioHardwareNoError;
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
    updateLanes(b, start, frames, info->mIOCycleCounter);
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
