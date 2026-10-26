// Phase 0, driver edition: one IOProc straight on the interface, reading what apps played into the
// Zero Hijack device from the shared ring and writing it to 1/2. No aggregate device, no resampling.
#include <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "link/DriverLink.h"

using namespace zh;

namespace {

std::atomic<bool> gStop{false};

template <typename T>
bool getProp(AudioObjectID obj, AudioObjectPropertySelector sel, T& out,
             AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    AudioObjectPropertyAddress a{sel, scope, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, &out) == noErr;
}

std::string str(AudioObjectID dev, AudioObjectPropertySelector sel) {
    CFStringRef s = nullptr;
    if (!getProp(dev, sel, s) || !s) return {};
    char buf[512] = {};
    CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8);
    CFRelease(s);
    return buf;
}

AudioObjectID findOutputDevice(const std::string& needle, bool byUID) {
    AudioObjectPropertyAddress a{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size);
    std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data());
    for (AudioObjectID id : ids) {
        std::string s = byUID ? str(id, kAudioDevicePropertyDeviceUID) : str(id, kAudioObjectPropertyName);
        if (s.find(needle) == std::string::npos) continue;
        AudioObjectPropertyAddress ca{kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
        UInt32 cs = 0;
        if (AudioObjectGetPropertyDataSize(id, &ca, 0, nullptr, &cs) == noErr && cs >= sizeof(AudioBufferList)) {
            std::vector<uint8_t> raw(cs);
            auto* l = reinterpret_cast<AudioBufferList*>(raw.data());
            AudioObjectGetPropertyData(id, &ca, 0, nullptr, &cs, l);
            if (l->mNumberBuffers > 0) return id;
        }
    }
    return kAudioObjectUnknown;
}

struct OutBuf { uint32_t buffer, offset, stride; };

struct State {
    link::DriverLink* link = nullptr;
    double sampleRate = 48000;
    double nominalTpf = 0;
    uint32_t delay = 0;           // frames the read is held back from the device's own output time
    OutBuf outL{}, outR{};
    double nsPerTick = 1.0;

    // clock publication
    bool haveFirst = false;
    double firstSample = 0;
    uint64_t firstHost = 0, lastPublish = 0, publishEvery = 0;

    // statistics (audio thread writes, main thread reads)
    std::atomic<uint64_t> cycles{0}, late{0}, silent{0};
    std::atomic<int64_t> minMargin{INT64_MAX};
    std::atomic<float> peak{0.f};
    std::atomic<uint64_t> maxCallbackNs{0};

    // impulse log for latency-probe pair
    bool log = false;
    uint32_t sinceHit = 1u << 30;
    static constexpr size_t kCap = 8192;
    double playedNs[kCap];
    size_t hits = 0;
};

OSStatus ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList*, const AudioTimeStamp*,
                AudioBufferList* out, const AudioTimeStamp* outTime, void* ctx) {
    auto* st = static_cast<State*>(ctx);
    const uint64_t t0 = mach_absolute_time();
    shared::Block* b = st->link->block();

    for (UInt32 i = 0; i < out->mNumberBuffers; ++i)
        std::memset(out->mBuffers[i].mData, 0, out->mBuffers[i].mDataByteSize);

    // Clock model for the driver: where the device is, and how fast it runs.
    if (!st->haveFirst) {
        st->haveFirst = true;
        st->firstSample = outTime->mSampleTime;
        st->firstHost = outTime->mHostTime;
        st->lastPublish = 0;
    }
    if (outTime->mHostTime - st->lastPublish >= st->publishEvery) {
        double ds = outTime->mSampleTime - st->firstSample;
        double tpf = st->nominalTpf;
        if (ds >= 2.0 * st->sampleRate) tpf = double(outTime->mHostTime - st->firstHost) / ds;
        st->link->publishClock(outTime->mSampleTime, outTime->mHostTime, tpf);
        st->lastPublish = outTime->mHostTime;
    }

    const auto& ob = out->mBuffers[st->outL.buffer];
    const uint32_t frames = ob.mDataByteSize / (sizeof(float) * st->outL.stride);
    auto* oL = static_cast<float*>(out->mBuffers[st->outL.buffer].mData) + st->outL.offset;
    auto* oR = static_cast<float*>(out->mBuffers[st->outR.buffer].mData) + st->outR.offset;

    const int64_t start = int64_t(outTime->mSampleTime) - int64_t(st->delay);
    const int64_t end = start + frames;
    const int64_t writeEnd = b->writeEnd.load(std::memory_order_acquire);
    const bool running = b->ioRunning.load(std::memory_order_acquire) != 0;
    const int64_t margin = writeEnd - end;
    if (running) {
        int64_t cur = st->minMargin.load(std::memory_order_relaxed);
        while (margin < cur && !st->minMargin.compare_exchange_weak(cur, margin, std::memory_order_relaxed)) {}
        if (margin < 0) st->late.fetch_add(1, std::memory_order_relaxed);
    }

    float pk = 0.f;
    const uint32_t mask = shared::kRingFrames - 1;
    for (uint32_t f = 0; f < frames; ++f) {
        const int64_t s = start + f;
        // Frames the driver has not written (yet, or ever) and frames it already overwrote are silence.
        if (s >= writeEnd || s < writeEnd - int64_t(shared::kRingFrames) + frames) {
            if (running) st->silent.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        const float l = b->ring[size_t(uint32_t(s) & mask) * shared::kChannels];
        const float r = b->ring[size_t(uint32_t(s) & mask) * shared::kChannels + 1];
        oL[f * st->outL.stride] = l;
        oR[f * st->outR.stride] = r;
        pk = std::max(pk, std::max(std::fabs(l), std::fabs(r)));
        if (st->log) {
            if (st->sinceHit < uint32_t(st->sampleRate * 0.2)) ++st->sinceHit;
            else if (std::fabs(l) >= 0.02f && st->hits < State::kCap) {
                st->playedNs[st->hits++] = double(outTime->mHostTime) * st->nsPerTick + 1e9 * f / st->sampleRate;
                st->sinceHit = 0;
            }
        }
    }
    float cur = st->peak.load(std::memory_order_relaxed);
    while (pk > cur && !st->peak.compare_exchange_weak(cur, pk, std::memory_order_relaxed)) {}
    st->cycles.fetch_add(1, std::memory_order_relaxed);
    const uint64_t used = uint64_t(double(mach_absolute_time() - t0) * st->nsPerTick);
    uint64_t m = st->maxCallbackNs.load(std::memory_order_relaxed);
    while (used > m && !st->maxCallbackNs.compare_exchange_weak(m, used, std::memory_order_relaxed)) {}
    return noErr;
}

void usage() {
    std::puts("uso: vdev-proto [--device Babyface] [--out-channel N] [--delay MUESTRAS] [--buffer N]\n"
              "                [--seconds S] [--take-default] [--log FICHERO]\n"
              "  --delay         muestras que se retrasa la lectura del anillo (por defecto 0)\n"
              "  --buffer        buffer de la interfaz mientras corre (por defecto, el actual)\n"
              "  --take-default  pone Zero Hijack como salida por defecto y la restaura al salir\n"
              "  --log           registra cuándo suena cada clic (para latency-probe pair)");
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string needle = "Babyface", logPath;
    uint32_t outCh = 1, delay = 0, buffer = 0;
    double seconds = 0;
    bool takeDefault = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--device" && i + 1 < argc) needle = argv[++i];
        else if (a == "--out-channel" && i + 1 < argc) outCh = uint32_t(std::atoi(argv[++i]));
        else if (a == "--delay" && i + 1 < argc) delay = uint32_t(std::atoi(argv[++i]));
        else if (a == "--buffer" && i + 1 < argc) buffer = uint32_t(std::atoi(argv[++i]));
        else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (a == "--take-default") takeDefault = true;
        else if (a == "--log" && i + 1 < argc) logPath = argv[++i];
        else { usage(); return a == "--help" ? 0 : 2; }
    }

    AudioObjectID dev = findOutputDevice(needle, false);
    if (dev == kAudioObjectUnknown) { std::fprintf(stderr, "no encuentro la salida \"%s\"\n", needle.c_str()); return 1; }

    link::DriverLink link;
    if (const auto err = link.attach()) { std::fprintf(stderr, "attach failed (error %d %s)\n", int(err.code), err.detail.c_str()); return 1; }

    State st;
    st.link = &link;
    getProp(dev, kAudioDevicePropertyNominalSampleRate, st.sampleRate);
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    st.nsPerTick = double(tb.numer) / double(tb.denom);
    st.nominalTpf = 1e9 / st.nsPerTick / st.sampleRate;
    st.publishEvery = uint64_t(0.1e9 / st.nsPerTick);
    st.delay = delay;
    st.log = !logPath.empty();

    if (buffer) {
        AudioObjectPropertyAddress ba{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 want = buffer;
        AudioObjectSetPropertyData(dev, &ba, 0, nullptr, sizeof want, &want);
    }
    UInt32 bufFrames = 0, outLat = 0, outSafety = 0;
    getProp(dev, kAudioDevicePropertyBufferFrameSize, bufFrames);
    getProp(dev, kAudioDevicePropertyLatency, outLat, kAudioObjectPropertyScopeOutput);
    getProp(dev, kAudioDevicePropertySafetyOffset, outSafety, kAudioObjectPropertyScopeOutput);

    // Where outputs 1/2 live in the interface's output buffers.
    AudioObjectPropertyAddress ca{kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
    UInt32 cs = 0;
    AudioObjectGetPropertyDataSize(dev, &ca, 0, nullptr, &cs);
    std::vector<uint8_t> raw(cs);
    auto* cfg = reinterpret_cast<AudioBufferList*>(raw.data());
    AudioObjectGetPropertyData(dev, &ca, 0, nullptr, &cs, cfg);
    std::vector<OutBuf> map;
    for (uint32_t bi = 0; bi < cfg->mNumberBuffers; ++bi)
        for (uint32_t c = 0; c < cfg->mBuffers[bi].mNumberChannels; ++c) map.push_back({bi, c, cfg->mBuffers[bi].mNumberChannels});
    if (outCh < 1 || outCh + 1 > map.size()) { std::fprintf(stderr, "canal de salida fuera de rango (%zu canales)\n", map.size()); return 1; }
    st.outL = map[outCh - 1];
    st.outR = map[outCh];

    std::printf("interfaz %s: %.0f Hz, buffer %u, salida latencia %u + safety %u, %zu canales\n", str(dev, kAudioObjectPropertyName).c_str(),
                st.sampleRate, bufFrames, outLat, outSafety, map.size());
    std::printf("lectura del anillo retrasada %u muestras (%.2f ms)\n", st.delay, 1000.0 * st.delay / st.sampleRate);

    AudioDeviceIOProcID proc = nullptr;
    if (AudioDeviceCreateIOProcID(dev, ioProc, &st, &proc) != noErr || AudioDeviceStart(dev, proc) != noErr) {
        std::fprintf(stderr, "no se pudo arrancar el IOProc en la interfaz\n");
        return 1;
    }

    AudioObjectID vdev = findOutputDevice("com.zerohijack.device", true);
    AudioObjectID prevDefault = kAudioObjectUnknown;
    getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, prevDefault);
    std::signal(SIGINT, [](int) { gStop = true; });
    std::signal(SIGTERM, [](int) { gStop = true; });
    if (takeDefault) {
        if (vdev == kAudioObjectUnknown) std::puts("AVISO: no veo el dispositivo Zero Hijack, no cambio la salida por defecto");
        else {
            AudioObjectPropertyAddress da{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
            AudioObjectSetPropertyData(kAudioObjectSystemObject, &da, 0, nullptr, sizeof vdev, &vdev);
            std::puts("salida por defecto del sistema: Zero Hijack (se restaura al salir)");
        }
    }

    auto begin = std::chrono::steady_clock::now();
    while (!gStop) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        int64_t mm = st.minMargin.exchange(INT64_MAX);
        std::printf("\r%6.0fs pico %.3f  ciclos %llu  tarde %llu  muestras mudas %llu  margen mín %lld muestras  ioRunning %u  cb máx %.0f us   ",
                    elapsed, st.peak.exchange(0.f), (unsigned long long)st.cycles.load(), (unsigned long long)st.late.load(),
                    (unsigned long long)st.silent.load(), (long long)(mm == INT64_MAX ? 0 : mm), link.block()->ioRunning.load(),
                    st.maxCallbackNs.load() / 1000.0);
        if (seconds > 0 && elapsed >= seconds) break;
    }
    std::puts("\nparando…");
    if (takeDefault && vdev != kAudioObjectUnknown) {
        AudioObjectPropertyAddress da{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectSetPropertyData(kAudioObjectSystemObject, &da, 0, nullptr, sizeof prevDefault, &prevDefault);
    }
    AudioDeviceStop(dev, proc);
    AudioDeviceDestroyIOProcID(dev, proc);
    if (st.log) {
        std::ofstream o(logPath);
        for (size_t i = 0; i < st.hits; ++i) o << std::fixed << st.playedNs[i] << '\n';
        std::printf("%zu impulsos registrados en %s\n", st.hits, logPath.c_str());
    }
    std::printf("resumen: %llu ciclos, %llu llegaron tarde, %llu muestras mudas con IO activo\n", (unsigned long long)st.cycles.load(),
                (unsigned long long)st.late.load(), (unsigned long long)st.silent.load());
    return st.late.load() == 0 ? 0 : 3;
}
