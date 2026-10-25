#include "TapCapture.h"

#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <Foundation/Foundation.h>

#include <mach/mach_time.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>

namespace zh::capture {
namespace {

AudioObjectPropertyAddress addr(AudioObjectPropertySelector sel,
                                AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    return {sel, scope, kAudioObjectPropertyElementMain};
}

template <typename T>
bool getProp(AudioObjectID obj, AudioObjectPropertySelector sel, T& out,
             AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    auto a = addr(sel, scope);
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, &out) == noErr;
}

std::string toStd(CFStringRef s) {
    if (!s) return {};
    char buf[512];
    if (!CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8)) return {};
    return buf;
}

std::string deviceString(AudioObjectID dev, AudioObjectPropertySelector sel) {
    CFStringRef s = nullptr;
    if (!getProp(dev, sel, s) || !s) return {};
    std::string r = toStd(s);
    CFRelease(s);
    return r;
}

std::vector<AudioObjectID> allDevices() {
    auto a = addr(kAudioHardwarePropertyDevices);
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr) return {};
    std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data());
    return ids;
}

// Buffers (streams) of a device in one scope, as seen by an IOProc.
std::vector<uint32_t> bufferChannels(AudioObjectID dev, AudioObjectPropertyScope scope) {
    auto a = addr(kAudioDevicePropertyStreamConfiguration, scope);
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &a, 0, nullptr, &size) != noErr || size == 0) return {};
    std::vector<uint8_t> raw(size);
    auto* list = reinterpret_cast<AudioBufferList*>(raw.data());
    if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, list) != noErr) return {};
    std::vector<uint32_t> out;
    for (UInt32 i = 0; i < list->mNumberBuffers; ++i) out.push_back(list->mBuffers[i].mNumberChannels);
    return out;
}

uint32_t u32Prop(AudioObjectID dev, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope) {
    UInt32 v = 0;
    getProp(dev, sel, v, scope);
    return v;
}

}  // namespace

std::string TapSession::findDeviceUID(const std::string& needle, std::string* foundName) {
    for (AudioObjectID dev : allDevices()) {
        std::string name = deviceString(dev, kAudioObjectPropertyName);
        if (name.find(needle) == std::string::npos) continue;
        if (bufferChannels(dev, kAudioObjectPropertyScopeOutput).empty()) continue;
        if (foundName) *foundName = name;
        return deviceString(dev, kAudioDevicePropertyDeviceUID);
    }
    return {};
}

std::string TapSession::defaultOutputUID(std::string* name) {
    AudioObjectID dev = kAudioObjectUnknown;
    if (!getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, dev)) return {};
    if (name) *name = deviceString(dev, kAudioObjectPropertyName);
    return deviceString(dev, kAudioDevicePropertyDeviceUID);
}

TapSession::~TapSession() { stop(); }

// The tap description is read once at creation (updating it afterwards is refused with '!hog'),
// so our own process object has to exist before the tap does.
static AudioObjectID ownProcessObject() {
    pid_t pid = getpid();
    auto a = addr(kAudioHardwarePropertyTranslatePIDToProcessObject);
    AudioObjectID proc = kAudioObjectUnknown;
    UInt32 size = sizeof proc;
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof pid, &pid, &size, &proc);
    return proc;
}

std::string TapSession::start(const Config& cfg, RenderFn fn, void* ctx) {
    stop();
    fn_ = fn;
    ctx_ = ctx;
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    ticksToNs_ = double(tb.numer) / double(tb.denom);

    @autoreleasepool {
        NSArray<NSNumber*>* excluded = @[];
        if (cfg.excludeSelf) {
            AudioObjectID self = ownProcessObject();
            if (self == kAudioObjectUnknown) return "el proceso propio no es todavía un objeto de audio; no se puede excluir del tap";
            excluded = @[ @(self) ];
            selfExcluded_ = true;
        }
        CATapDescription* desc;
        if (cfg.deviceTap) {
            NSString* uid = [NSString stringWithUTF8String:cfg.outputDeviceUID.c_str()];
            desc = [[CATapDescription alloc] initExcludingProcesses:excluded andDeviceUID:uid withStream:0];
            desc.mixdown = YES;
        } else {
            desc = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses:excluded];
        }
        desc.name = @"Zero Hijack";
        desc.UUID = [NSUUID UUID];
        desc.privateTap = YES;
        desc.muteBehavior = cfg.muteOriginal ? CATapMutedWhenTapped : CATapUnmuted;
        tapDescription_ = (void*)CFBridgingRetain(desc);

        OSStatus st = AudioHardwareCreateProcessTap(desc, &tap_);
        if (st != noErr) {
            teardown();
            return "AudioHardwareCreateProcessTap falló (OSStatus " + std::to_string(st) +
                   "): ¿permiso de grabación de audio del sistema concedido?";
        }

        NSString* devUID = [NSString stringWithUTF8String:cfg.outputDeviceUID.c_str()];
        NSString* tapUID = desc.UUID.UUIDString;
        NSDictionary* dict = @{
            @kAudioAggregateDeviceNameKey : @"Zero Hijack",
            @kAudioAggregateDeviceUIDKey : [NSString stringWithFormat:@"com.zerohijack.aggregate.%@", tapUID],
            @kAudioAggregateDeviceMainSubDeviceKey : devUID,
            @kAudioAggregateDeviceClockDeviceKey : devUID,
            @kAudioAggregateDeviceIsPrivateKey : @YES,
            @kAudioAggregateDeviceIsStackedKey : @NO,
            @kAudioAggregateDeviceTapAutoStartKey : @YES,
            @kAudioAggregateDeviceSubDeviceListKey : @[ @{@kAudioSubDeviceUIDKey : devUID} ],
            @kAudioAggregateDeviceTapListKey :
                @[ @{@kAudioSubTapUIDKey : tapUID, @kAudioSubTapDriftCompensationKey : @NO} ],
        };
        st = AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)dict, &aggregate_);
        if (st != noErr) {
            teardown();
            return "AudioHardwareCreateAggregateDevice falló (OSStatus " + std::to_string(st) + ")";
        }
    }

    AudioStreamBasicDescription fmt{};
    if (!getProp(tap_, kAudioTapPropertyFormat, fmt)) {
        teardown();
        return "no se pudo leer el formato del tap";
    }
    if ((fmt.mFormatFlags & kAudioFormatFlagIsNonInterleaved) || fmt.mFormatID != kAudioFormatLinearPCM ||
        fmt.mBitsPerChannel != 32) {
        teardown();
        return "formato de tap inesperado (se espera float32 intercalado)";
    }
    info_.tapChannels = fmt.mChannelsPerFrame;
    info_.sampleRate = fmt.mSampleRate;

    // The aggregate lists the sub-device's input streams first and the tap's stream last.
    auto inBufs = bufferChannels(aggregate_, kAudioObjectPropertyScopeInput);
    auto outBufs = bufferChannels(aggregate_, kAudioObjectPropertyScopeOutput);
    if (inBufs.empty() || inBufs.back() != info_.tapChannels || outBufs.empty()) {
        teardown();
        return "el aggregate device no expone el stream del tap o ninguna salida";
    }
    tapBuffer_ = uint32_t(inBufs.size() - 1);
    outMap_.clear();
    uint32_t global = 0;
    for (uint32_t b = 0; b < outBufs.size(); ++b)
        for (uint32_t c = 0; c < outBufs[b]; ++c, ++global) outMap_.push_back({b, c, outBufs[b]});
    info_.outChannels = global;
    for (uint32_t n : inBufs) info_.inChannels += n;
    info_.inChannels -= info_.tapChannels;

    getProp(aggregate_, kAudioDevicePropertyNominalSampleRate, info_.sampleRate);
    if (cfg.bufferFrames) {
        auto ba = addr(kAudioDevicePropertyBufferFrameSize);
        UInt32 want = cfg.bufferFrames;
        AudioObjectSetPropertyData(aggregate_, &ba, 0, nullptr, sizeof want, &want);
    }
    {
        AudioObjectID sub = kAudioObjectUnknown;
        CFStringRef uidRef = (__bridge CFStringRef)[NSString stringWithUTF8String:cfg.outputDeviceUID.c_str()];
        auto ta = addr(kAudioHardwarePropertyTranslateUIDToDevice);
        UInt32 size = sizeof sub;
        AudioObjectGetPropertyData(kAudioObjectSystemObject, &ta, sizeof uidRef, &uidRef, &size, &sub);
        if (sub != kAudioObjectUnknown)
            info_.subDeviceBufferFrames = u32Prop(sub, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal);
    }
    info_.bufferFrames = u32Prop(aggregate_, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal);
    info_.deviceLatency = u32Prop(aggregate_, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput);
    info_.safetyOffset = u32Prop(aggregate_, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput);
    info_.inLatency = u32Prop(aggregate_, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeInput);
    info_.inSafetyOffset = u32Prop(aggregate_, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeInput);
    info_.deviceName = deviceString(aggregate_, kAudioObjectPropertyName);

    lastEndSample_ = -1;
    OSStatus st = AudioDeviceCreateIOProcID(aggregate_, &TapSession::ioProc, this, &procID_);
    if (st != noErr) {
        teardown();
        return "AudioDeviceCreateIOProcID falló (OSStatus " + std::to_string(st) + ")";
    }

    // The callback stays silent until the caller arms it.
    running_ = false;
    st = AudioDeviceStart(aggregate_, procID_);
    if (st != noErr) {
        teardown();
        return "AudioDeviceStart falló (OSStatus " + std::to_string(st) + ")";
    }
    return {};
}

OutChannel TapSession::outChannel(uint32_t ch) const {
    return ch < outMap_.size() ? outMap_[ch] : OutChannel{};
}

OSStatus TapSession::ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList* in,
                            const AudioTimeStamp* inTime, AudioBufferList* out, const AudioTimeStamp* outTime,
                            void* self_) {
    auto* self = static_cast<TapSession*>(self_);
    const uint64_t t0 = mach_absolute_time();

    for (UInt32 i = 0; i < out->mNumberBuffers; ++i)
        std::fill_n(static_cast<uint8_t*>(out->mBuffers[i].mData), out->mBuffers[i].mDataByteSize, uint8_t{0});

    if (self->tapBuffer_ >= in->mNumberBuffers) return noErr;
    const AudioBuffer& tapBuf = in->mBuffers[self->tapBuffer_];
    const uint32_t chans = self->info_.tapChannels;
    const uint32_t frames = tapBuf.mDataByteSize / (sizeof(float) * chans);

    Stats& s = self->stats_;
    if (self->lastEndSample_ >= 0 && inTime->mSampleTime != self->lastEndSample_)
        s.discontinuities.fetch_add(1, std::memory_order_relaxed);
    self->lastEndSample_ = inTime->mSampleTime + frames;

    if (self->running_.load(std::memory_order_acquire) && self->fn_) {
        Cycle c{in, out, frames, inTime, outTime, self->tapBuffer_, chans};
        self->fn_(self->ctx_, c);
    }

    const float* x = static_cast<const float*>(tapBuf.mData);
    float pk[2] = {0.f, 0.f};
    for (uint32_t f = 0; f < frames; ++f)
        for (uint32_t c = 0; c < std::min(chans, 2u); ++c) pk[c] = std::max(pk[c], std::fabs(x[f * chans + c]));
    for (int c = 0; c < 2; ++c) {
        float cur = s.peak[c].load(std::memory_order_relaxed);
        while (pk[c] > cur && !s.peak[c].compare_exchange_weak(cur, pk[c], std::memory_order_relaxed)) {}
    }

    s.cycles.fetch_add(1, std::memory_order_relaxed);
    s.frames.fetch_add(frames, std::memory_order_relaxed);
    const double usedNs = double(mach_absolute_time() - t0) * self->ticksToNs_;
    const double budgetNs = 1e9 * frames / self->info_.sampleRate;
    const uint32_t load = uint32_t(1000.0 * usedNs / budgetNs);
    uint32_t cur = s.maxLoadPermille.load(std::memory_order_relaxed);
    while (load > cur && !s.maxLoadPermille.compare_exchange_weak(cur, load, std::memory_order_relaxed)) {}
    if (usedNs > budgetNs) s.overruns.fetch_add(1, std::memory_order_relaxed);
    return noErr;
}

void TapSession::stop() { teardown(); }

void TapSession::teardown() {
    running_ = false;
    if (aggregate_ != kAudioObjectUnknown && procID_) {
        AudioDeviceStop(aggregate_, procID_);
        AudioDeviceDestroyIOProcID(aggregate_, procID_);
    }
    procID_ = nullptr;
    if (aggregate_ != kAudioObjectUnknown) AudioHardwareDestroyAggregateDevice(aggregate_);
    aggregate_ = kAudioObjectUnknown;
    if (tap_ != kAudioObjectUnknown) AudioHardwareDestroyProcessTap(tap_);
    tap_ = kAudioObjectUnknown;
    if (tapDescription_) CFRelease(tapDescription_);
    tapDescription_ = nullptr;
    selfExcluded_ = false;
}

}  // namespace zh::capture
