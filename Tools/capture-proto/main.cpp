// Phase 0: global tap (muted while tapped) -> private aggregate on the Babyface -> passthrough to 1/2.
#include "capture/TapCapture.h"

#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <mach/mach_time.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

using namespace zh::capture;

namespace {

std::atomic<bool> gStop{false};

struct Route {
    OutChannel l, r;
    // Optional impulse log (--log): input and output host times of every click seen in the tap.
    bool log = false;
    double sampleRate = 48000;
    uint32_t sinceHit = 1u << 30;
    static constexpr size_t kCap = 8192;
    double heardNs[kCap], playedNs[kCap];
    size_t hits = 0;
    double nsPerTick = 1.0;
};

void passthrough(void* ctx, const Cycle& c) {
    Route& route = *static_cast<Route*>(ctx);
    const float* x = static_cast<const float*>(c.in->mBuffers[c.tapBuffer].mData);
    auto* outL = static_cast<float*>(c.out->mBuffers[route.l.buffer].mData) + route.l.offset;
    auto* outR = static_cast<float*>(c.out->mBuffers[route.r.buffer].mData) + route.r.offset;
    const uint32_t n = std::min(c.frames, c.out->mBuffers[route.l.buffer].mDataByteSize /
                                              uint32_t(sizeof(float) * route.l.stride));
    for (uint32_t f = 0; f < n; ++f) {
        outL[f * route.l.stride] = x[f * c.tapChannels];
        outR[f * route.r.stride] = x[f * c.tapChannels + (c.tapChannels > 1 ? 1 : 0)];
        if (route.log) {
            if (route.sinceHit < uint32_t(route.sampleRate * 0.2)) ++route.sinceHit;
            else if (std::fabs(x[f * c.tapChannels]) >= 0.02f && route.hits < Route::kCap) {
                const double off = 1e9 * f / route.sampleRate;
                route.heardNs[route.hits] = double(c.inTime->mHostTime) * route.nsPerTick + off;
                route.playedNs[route.hits] = double(c.outTime->mHostTime) * route.nsPerTick + off;
                ++route.hits;
                route.sinceHit = 0;
            }
        }
    }
}

void usage() {
    std::puts("uso: capture-proto [--device NOMBRE] [--out-channel N] [--seconds S] [--no-mute]\n"
              "  --device       subcadena del nombre del dispositivo (por defecto \"Babyface\")\n"
              "  --out-channel  primer canal de salida, base 1 (por defecto 1 = salidas 1/2)\n"
              "  --seconds      duración; 0 = hasta Ctrl+C (por defecto 0)\n"
              "  --buffer       buffer de IO del aggregate en muestras (por defecto, el del dispositivo)\n"
              "  --log FICHERO  registra los tiempos de los clics que ve en el tap (para latency-probe pair)\n"
              "  --device-tap   tap solo del audio dirigido al dispositivo, en vez del global\n"
              "  --no-mute      no silencia el audio original (para depurar)");
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string deviceNeedle = "Babyface";
    uint32_t outCh = 1;
    double seconds = 0;
    bool mute = true;
    uint32_t buffer = 0;
    std::string logPath;
    bool deviceTap = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--device" && i + 1 < argc) deviceNeedle = argv[++i];
        else if (a == "--out-channel" && i + 1 < argc) outCh = uint32_t(std::atoi(argv[++i]));
        else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (a == "--buffer" && i + 1 < argc) buffer = uint32_t(std::atoi(argv[++i]));
        else if (a == "--device-tap") deviceTap = true;
        else if (a == "--log" && i + 1 < argc) logPath = argv[++i];
        else if (a == "--no-mute") mute = false;
        else { usage(); return a == "--help" ? 0 : 2; }
    }
    if (outCh < 1) { usage(); return 2; }

    std::string name;
    std::string uid = TapSession::findDeviceUID(deviceNeedle, &name);
    if (uid.empty()) {
        std::fprintf(stderr, "no encuentro ningún dispositivo de salida que contenga \"%s\"\n", deviceNeedle.c_str());
        return 1;
    }
    std::string defName;
    std::string defUID = TapSession::defaultOutputUID(&defName);
    std::printf("dispositivo: %s (%s)\n", name.c_str(), uid.c_str());
    if (defUID != uid)
        std::printf("AVISO: la salida por defecto del sistema es \"%s\", no %s; el tap y la salida irían a relojes "
                    "distintos. Ponla en %s.\n", defName.c_str(), name.c_str(), name.c_str());

    std::signal(SIGINT, [](int) { gStop = true; });
    std::signal(SIGTERM, [](int) { gStop = true; });

    TapSession session;
    Config cfg;
    cfg.outputDeviceUID = uid;
    cfg.muteOriginal = mute;
    cfg.bufferFrames = buffer;
    cfg.deviceTap = deviceTap;
    Route route;

    // start() leaves the callback silent until arm(); the route comes from the aggregate's stream layout.
    std::string err = session.start(cfg, passthrough, &route);
    if (!err.empty()) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    route.l = session.outChannel(outCh - 1);
    route.r = session.outChannel(outCh);
    const Info& info = session.info();
    if (outCh + 1 > info.outChannels) {
        std::fprintf(stderr, "el dispositivo solo tiene %u canales de salida\n", info.outChannels);
        return 1;
    }
    if (!logPath.empty()) {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        route.nsPerTick = double(tb.numer) / double(tb.denom);
        route.sampleRate = info.sampleRate;
        route.log = true;
    }
    session.arm();
    std::printf("tap: %u canales, %.0f Hz, buffer del aggregate %u muestras (%.2f ms), del dispositivo %u\n",
                info.tapChannels, info.sampleRate, info.bufferFrames, 1000.0 * info.bufferFrames / info.sampleRate,
                info.subDeviceBufferFrames);
    std::printf("aggregate: %u entradas + tap, %u salidas, latencia salida %u + safety %u, entrada %u + safety %u\n",
                info.inChannels, info.outChannels, info.deviceLatency, info.safetyOffset, info.inLatency,
                info.inSafetyOffset);
    std::printf("proceso propio excluido del tap: %s\n", session.selfExcluded() ? "sí" : "no");
    std::printf("pasando a salidas %u/%u; Ctrl+C para parar\n", outCh, outCh + 1);

    Stats& st = session.stats();
    auto start = std::chrono::steady_clock::now();
    while (!gStop) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        float pl = st.peak[0].exchange(0.f), pr = st.peak[1].exchange(0.f);
        double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("\r%7.0fs  pico L %.3f R %.3f  ciclos %llu  discontinuidades %llu  overruns %llu  carga máx %.1f%%   ",
                    elapsed, pl, pr, (unsigned long long)st.cycles.load(), (unsigned long long)st.discontinuities.load(),
                    (unsigned long long)st.overruns.load(), st.maxLoadPermille.load() / 10.0);
        std::fflush(stdout);
        if (seconds > 0 && elapsed >= seconds) break;
    }
    std::puts("\nparando…");
    session.stop();
    if (!logPath.empty()) {
        std::ofstream out(logPath);
        for (size_t i = 0; i < route.hits; ++i) out << std::fixed << route.heardNs[i] << ' ' << route.playedNs[i] << '\n';
        std::printf("%zu impulsos registrados en %s\n", route.hits, logPath.c_str());
    }
    std::printf("resumen: %llu ciclos, %llu discontinuidades, %llu overruns, carga máx %.1f%%\n",
                (unsigned long long)st.cycles.load(), (unsigned long long)st.discontinuities.load(),
                (unsigned long long)st.overruns.load(), st.maxLoadPermille.load() / 10.0);
    return st.discontinuities.load() == 0 && st.overruns.load() == 0 ? 0 : 3;
}
