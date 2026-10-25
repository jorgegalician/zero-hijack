// Phase 1: round-trip latency probe.
// Plays an impulse through the default output (a normal app, so it goes through the tap when Zero Hijack
// runs) and listens on the Babyface's Loopback input. Run it with the app off and on; the added latency is
// the difference between the two medians.
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <mach/mach_time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

double gNsPerTick = 1.0;

double hostToNs(uint64_t t) { return double(t) * gNsPerTick; }

// Single-producer event log read by the main thread once the callbacks have stopped.
struct EventLog {
    static constexpr size_t kCap = 8192;
    double ns[kCap];
    double ns2[kCap];
    int channel[kCap];
    std::atomic<size_t> n{0};
    void push(double t, int ch, double t2 = 0) {
        size_t i = n.load(std::memory_order_relaxed);
        if (i < kCap) {
            ns[i] = t;
            ns2[i] = t2;
            channel[i] = ch;
            n.store(i + 1, std::memory_order_release);
        }
    }
};

struct Probe {
    double sampleRate = 48000;
    uint32_t periodFrames = 24000;      // one impulse every 0.5 s
    uint32_t sinceImpulse = 0;
    float amplitude = 0.5f;
    float threshold = 0.05f;
    int fixedChannel = -1;              // -1 = any
    uint32_t refractoryFrames = 9600;
    uint32_t sinceDetect = 1u << 30;
    std::atomic<bool> emitting{false};
    AudioUnit inUnit = nullptr;
    AudioBufferList* inList = nullptr;
    uint32_t inChannels = 0;
    uint32_t maxFrames = 4096;
    EventLog sent, heard;
    std::atomic<uint64_t> renderErrors{0};
};

OSStatus outputCallback(void* ref, AudioUnitRenderActionFlags*, const AudioTimeStamp* ts, UInt32, UInt32 frames,
                        AudioBufferList* io) {
    auto* p = static_cast<Probe*>(ref);
    const double nowNs = hostToNs(mach_absolute_time());
    float* out = static_cast<float*>(io->mBuffers[0].mData);
    std::memset(out, 0, io->mBuffers[0].mDataByteSize);
    if (!p->emitting.load(std::memory_order_acquire)) return noErr;
    for (UInt32 f = 0; f < frames; ++f) {
        if (++p->sinceImpulse >= p->periodFrames) {
            p->sinceImpulse = 0;
            out[2 * f] = out[2 * f + 1] = p->amplitude;
            p->sent.push(hostToNs(ts->mHostTime) + 1e9 * f / p->sampleRate, 0, nowNs);
        }
    }
    return noErr;
}

OSStatus inputCallback(void* ref, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32 bus,
                       UInt32 frames, AudioBufferList*) {
    auto* p = static_cast<Probe*>(ref);
    if (frames > p->maxFrames) return noErr;
    for (UInt32 c = 0; c < p->inChannels; ++c) p->inList->mBuffers[c].mDataByteSize = frames * sizeof(float);
    if (AudioUnitRender(p->inUnit, flags, ts, bus, frames, p->inList) != noErr) {
        p->renderErrors.fetch_add(1, std::memory_order_relaxed);
        return noErr;
    }
    for (UInt32 f = 0; f < frames; ++f) {
        if (p->sinceDetect < p->refractoryFrames) { ++p->sinceDetect; continue; }
        ++p->sinceDetect;
        for (UInt32 c = 0; c < p->inChannels; ++c) {
            if (p->fixedChannel >= 0 && int(c) != p->fixedChannel) continue;
            if (std::fabs(static_cast<float*>(p->inList->mBuffers[c].mData)[f]) >= p->threshold) {
                p->heard.push(hostToNs(ts->mHostTime) + 1e9 * f / p->sampleRate, int(c));
                p->sinceDetect = 0;
                break;
            }
        }
    }
    return noErr;
}

bool check(OSStatus st, const char* what) {
    if (st == noErr) return true;
    std::fprintf(stderr, "error: %s (OSStatus %d)\n", what, int(st));
    return false;
}

template <typename T>
bool getProp(AudioObjectID obj, AudioObjectPropertySelector sel, T& out,
             AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    AudioObjectPropertyAddress a{sel, scope, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, &out) == noErr;
}

std::string deviceName(AudioObjectID dev) {
    CFStringRef s = nullptr;
    if (!getProp(dev, kAudioObjectPropertyName, s) || !s) return {};
    char buf[256] = {};
    CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8);
    CFRelease(s);
    return buf;
}

AudioObjectID findInputDevice(const std::string& needle) {
    AudioObjectPropertyAddress a{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
                                 kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size);
    std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data());
    for (AudioObjectID id : ids) {
        if (deviceName(id).find(needle) == std::string::npos) continue;
        AudioObjectPropertyAddress ca{kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput,
                                      kAudioObjectPropertyElementMain};
        UInt32 cs = 0;
        if (AudioObjectGetPropertyDataSize(id, &ca, 0, nullptr, &cs) == noErr && cs >= sizeof(AudioBufferList))
            return id;
    }
    return kAudioObjectUnknown;
}

uint32_t inputChannelCount(AudioObjectID dev) {
    AudioObjectPropertyAddress ca{kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput,
                                  kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    AudioObjectGetPropertyDataSize(dev, &ca, 0, nullptr, &size);
    std::vector<uint8_t> raw(size);
    auto* list = reinterpret_cast<AudioBufferList*>(raw.data());
    AudioObjectGetPropertyData(dev, &ca, 0, nullptr, &size, list);
    uint32_t n = 0;
    for (UInt32 i = 0; i < list->mNumberBuffers; ++i) n += list->mBuffers[i].mNumberChannels;
    return n;
}

struct Summary {
    int n = 0;
    double median = 0, mean = 0, stddev = 0, min = 0, max = 0;
};

Summary summarize(std::vector<double> v) {
    Summary s;
    s.n = int(v.size());
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    s.min = v.front();
    s.max = v.back();
    s.median = v.size() % 2 ? v[v.size() / 2] : 0.5 * (v[v.size() / 2 - 1] + v[v.size() / 2]);
    s.mean = std::accumulate(v.begin(), v.end(), 0.0) / v.size();
    double acc = 0;
    for (double x : v) acc += (x - s.mean) * (x - s.mean);
    s.stddev = std::sqrt(acc / v.size());
    return s;
}

void usage() {
    std::puts("uso: latency-probe run --events enviados.txt [--count 40]\n"
              "         emite impulsos y registra cuándo los programa (sin entrada, no necesita TotalMix)\n"
              "     latency-probe pair enviados.txt reproducidos.txt FS [directo.txt]\n"
              "         empareja con el log de vdev-proto --log; con directo.txt (run --events tocando directo en la\n"
              "         interfaz) da la latencia añadida\n"
              "     latency-probe run --label NOMBRE [--device Babyface] [--count 40] [--in-channel N] [--threshold 0.05]\n"
              "         ida y vuelta real por una entrada de la interfaz (requiere un bucle físico o de TotalMix)\n"
              "     latency-probe compare ETIQUETA_SIN ETIQUETA_CON [--csv ruta]");
}

std::string defaultCsv() { return std::string(getenv("HOME")) + "/zero-hijack/latency-results.csv"; }

int compare(const std::string& a, const std::string& b, const std::string& csv) {
    std::ifstream in(csv);
    std::map<std::string, std::vector<std::string>> rows;
    std::string line;
    while (std::getline(in, line)) {
        std::stringstream ss(line);
        std::vector<std::string> f;
        std::string x;
        while (std::getline(ss, x, ',')) f.push_back(x);
        if (f.size() >= 8) rows[f[0]] = f;   // last run per label wins
    }
    if (!rows.count(a) || !rows.count(b)) {
        std::fprintf(stderr, "faltan medidas en %s para \"%s\" o \"%s\"\n", csv.c_str(), a.c_str(), b.c_str());
        return 1;
    }
    double ma = std::atof(rows[a][4].c_str()), mb = std::atof(rows[b][4].c_str());
    double sa = std::atof(rows[a][5].c_str()), sb = std::atof(rows[b][5].c_str());
    double rate = std::atof(rows[a][1].c_str());
    double d = mb - ma;
    std::printf("%s: %.3f ms (σ %.3f)   %s: %.3f ms (σ %.3f)\n", a.c_str(), ma, sa, b.c_str(), mb, sb);
    std::printf("latencia añadida: %.3f ms = %.1f muestras a %.0f Hz (buffer %s)\n", d, d * rate / 1000.0, rate,
                rows[a][2].c_str());
    std::printf("objetivo 1,5–3 ms: %s\n", d >= 0 && d <= 3.0 ? "CUMPLE" : "NO CUMPLE");
    return d >= 0 && d <= 3.0 ? 0 : 3;
}

std::vector<std::vector<double>> readColumns(const std::string& path, size_t cols) {
    std::ifstream in(path);
    std::vector<std::vector<double>> rows;
    std::string line;
    while (std::getline(in, line)) {
        std::stringstream ss(line);
        std::vector<double> r(cols);
        for (size_t c = 0; c < cols; ++c) ss >> r[c];
        if (ss) rows.push_back(r);
    }
    return rows;
}

// sent: "now out" per impulse: when the probe's render callback ran and when the device it plays to says the
// sample will sound. played: when the app actually writes each click to the interface (host ns).
// direct (optional): a run of `--events` with the interface itself as default output, i.e. the baseline lead.
int pairEvents(const std::string& sentPath, const std::string& playedPath, double rate, const std::string& directPath) {
    auto sent = readColumns(sentPath, 2);
    auto played = readColumns(playedPath, 1);
    std::vector<double> viaApp, claimed;
    size_t p = 0;
    for (auto& s : sent) {
        while (p < played.size() && played[p][0] < s[0]) ++p;
        if (p < played.size() && played[p][0] - s[0] < 250e6) {
            viaApp.push_back((played[p][0] - s[0]) / 1e6);
            claimed.push_back((s[1] - s[0]) / 1e6);
        }
    }
    std::printf("impulsos programados %zu, escuchados por la app %zu, emparejados %zu\n", sent.size(), played.size(), viaApp.size());
    if (viaApp.size() < 5) { std::puts("Muy pocas parejas: ¿vdev-proto con --log corría a la vez que el probe?"); return 1; }
    Summary a = summarize(viaApp), c = summarize(claimed);
    std::printf("callback del probe -> suena por la app:   mediana %.3f ms (σ %.3f, mín %.3f, máx %.3f)\n", a.median, a.stddev, a.min, a.max);
    std::printf("callback del probe -> hora que declara su dispositivo: mediana %.3f ms\n", c.median);
    if (directPath.empty()) return 0;
    auto direct = readColumns(directPath, 2);
    std::vector<double> lead;
    for (auto& d : direct) lead.push_back((d[1] - d[0]) / 1e6);
    if (lead.empty()) { std::puts("el fichero directo está vacío"); return 1; }
    Summary d = summarize(lead);
    double added = a.median - d.median;
    std::printf("callback del probe -> suena, tocando directo en la interfaz: mediana %.3f ms\n", d.median);
    std::printf("latencia añadida por Zero Hijack: %.3f ms = %.1f muestras a %.0f Hz\n", added, added * rate / 1000.0, rate);
    std::printf("objetivo 1,5–3 ms: %s\n", added <= 3.0 ? "CUMPLE" : "NO CUMPLE");
    return added <= 3.0 ? 0 : 3;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    gNsPerTick = double(tb.numer) / double(tb.denom);

    if (argc < 2) { usage(); return 2; }
    std::string mode = argv[1];
    std::string label, deviceNeedle = "Babyface", csv = defaultCsv(), eventsPath;
    int count = 40, inChannel = -1;
    uint32_t probeBuffer = 0;
    float threshold = 0.05f;
    int firstOpt = 2;
    std::vector<std::string> positional;
    if (mode == "compare") {
        for (; firstOpt < argc; ++firstOpt) {
            std::string a = argv[firstOpt];
            if (a == "--csv" && firstOpt + 1 < argc) csv = argv[++firstOpt];
            else positional.push_back(a);
        }
        if (positional.size() != 2) { usage(); return 2; }
        return compare(positional[0], positional[1], csv);
    }
    if (mode == "pair") {
        if (argc < 5) { usage(); return 2; }
        return pairEvents(argv[2], argv[3], std::atof(argv[4]), argc > 5 ? argv[5] : "");
    }
    if (mode != "run") { usage(); return mode == "--help" ? 0 : 2; }
    for (int i = firstOpt; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--label" && i + 1 < argc) label = argv[++i];
        else if (a == "--device" && i + 1 < argc) deviceNeedle = argv[++i];
        else if (a == "--count" && i + 1 < argc) count = std::atoi(argv[++i]);
        else if (a == "--in-channel" && i + 1 < argc) inChannel = std::atoi(argv[++i]) - 1;
        else if (a == "--threshold" && i + 1 < argc) threshold = float(std::atof(argv[++i]));
        else if (a == "--csv" && i + 1 < argc) csv = argv[++i];
        else if (a == "--events" && i + 1 < argc) eventsPath = argv[++i];
        else if (a == "--buffer" && i + 1 < argc) probeBuffer = uint32_t(std::atoi(argv[++i]));
        else { usage(); return 2; }
    }
    const bool noInput = !eventsPath.empty();
    if (label.empty() && !noInput) { usage(); return 2; }

    AudioObjectID dev = findInputDevice(deviceNeedle);
    if (dev == kAudioObjectUnknown) {
        std::fprintf(stderr, "no encuentro un dispositivo con entradas que contenga \"%s\"\n", deviceNeedle.c_str());
        return 1;
    }
    AudioObjectID defOut = kAudioObjectUnknown;
    getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, defOut);
    if (defOut != dev)
        std::printf("AVISO: la salida por defecto es \"%s\"; el impulso no saldrá por %s.\n", deviceName(defOut).c_str(),
                    deviceName(dev).c_str());

    Probe probe;
    if (probeBuffer) {
        // Ask the default output device for the same buffer in every run, so leads are comparable.
        AudioObjectPropertyAddress ba{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        UInt32 want = probeBuffer;
        OSStatus bs = AudioObjectSetPropertyData(defOut, &ba, 0, nullptr, sizeof want, &want);
        UInt32 got = 0;
        getProp(defOut, kAudioDevicePropertyBufferFrameSize, got);
        std::printf("buffer de la salida por defecto (%s): pedido %u, resultado %u (status %d)\n", deviceName(defOut).c_str(), want, got, int(bs));
    }
    getProp(dev, kAudioDevicePropertyNominalSampleRate, probe.sampleRate);
    UInt32 bufFrames = 0;
    getProp(dev, kAudioDevicePropertyBufferFrameSize, bufFrames);
    probe.periodFrames = uint32_t(probe.sampleRate * 0.5);
    probe.refractoryFrames = uint32_t(probe.sampleRate * 0.2);
    probe.threshold = threshold;
    probe.fixedChannel = inChannel;
    probe.inChannels = inputChannelCount(dev);
    UInt32 outLat = 0, outSafety = 0;
    getProp(dev, kAudioDevicePropertyLatency, outLat, kAudioObjectPropertyScopeOutput);
    getProp(dev, kAudioDevicePropertySafetyOffset, outSafety, kAudioObjectPropertyScopeOutput);
    std::printf("dispositivo %s: %.0f Hz, buffer %u, %u entradas, salida directa: latencia %u + safety %u\n",
                deviceName(dev).c_str(), probe.sampleRate, bufFrames, probe.inChannels, outLat, outSafety);

    // Output unit: a plain default-output client, exactly what any app looks like to the tap.
    AudioComponentDescription od{kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput, kAudioUnitManufacturer_Apple, 0, 0};
    AudioUnit outUnit = nullptr;
    if (!check(AudioComponentInstanceNew(AudioComponentFindNext(nullptr, &od), &outUnit), "crear unidad de salida")) return 1;
    AudioStreamBasicDescription of{};
    of.mSampleRate = probe.sampleRate;
    of.mFormatID = kAudioFormatLinearPCM;
    of.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    of.mChannelsPerFrame = 2;
    of.mBitsPerChannel = 32;
    of.mBytesPerFrame = 8;
    of.mFramesPerPacket = 1;
    of.mBytesPerPacket = 8;
    AURenderCallbackStruct oc{outputCallback, &probe};
    if (!check(AudioUnitSetProperty(outUnit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &of, sizeof of), "formato de salida") ||
        !check(AudioUnitSetProperty(outUnit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &oc, sizeof oc), "callback de salida") ||
        !check(AudioUnitInitialize(outUnit), "inicializar salida"))
        return 1;

    std::vector<uint8_t> raw;
    std::vector<std::vector<float>> storage;
    if (!noInput) {
    // Input unit on the Babyface, all channels, so the Loopback channel can be found automatically.
    AudioComponentDescription id{kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple, 0, 0};
    if (!check(AudioComponentInstanceNew(AudioComponentFindNext(nullptr, &id), &probe.inUnit), "crear unidad de entrada")) return 1;
    UInt32 on = 1, off = 0;
    AudioStreamBasicDescription inFmt{};
    inFmt.mSampleRate = probe.sampleRate;
    inFmt.mFormatID = kAudioFormatLinearPCM;
    inFmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
    inFmt.mChannelsPerFrame = probe.inChannels;
    inFmt.mBitsPerChannel = 32;
    inFmt.mBytesPerFrame = 4;
    inFmt.mFramesPerPacket = 1;
    inFmt.mBytesPerPacket = 4;
    AURenderCallbackStruct ic{inputCallback, &probe};
    if (!check(AudioUnitSetProperty(probe.inUnit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, &on, sizeof on), "activar entrada") ||
        !check(AudioUnitSetProperty(probe.inUnit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, &off, sizeof off), "desactivar salida") ||
        !check(AudioUnitSetProperty(probe.inUnit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &dev, sizeof dev), "fijar dispositivo") ||
        !check(AudioUnitSetProperty(probe.inUnit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, &inFmt, sizeof inFmt), "formato de entrada") ||
        !check(AudioUnitSetProperty(probe.inUnit, kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, 0, &ic, sizeof ic), "callback de entrada") ||
        !check(AudioUnitInitialize(probe.inUnit), "inicializar entrada"))
        return 1;
    raw.resize(sizeof(AudioBufferList) + sizeof(AudioBuffer) * (probe.inChannels - 1));
    probe.inList = reinterpret_cast<AudioBufferList*>(raw.data());
    probe.inList->mNumberBuffers = probe.inChannels;
    storage.assign(probe.inChannels, std::vector<float>(probe.maxFrames));
    for (uint32_t c = 0; c < probe.inChannels; ++c) {
        probe.inList->mBuffers[c].mNumberChannels = 1;
        probe.inList->mBuffers[c].mData = storage[c].data();
        probe.inList->mBuffers[c].mDataByteSize = probe.maxFrames * sizeof(float);
    }

    }

    if ((!noInput && !check(AudioOutputUnitStart(probe.inUnit), "arrancar entrada")) || !check(AudioOutputUnitStart(outUnit), "arrancar salida")) return 1;
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    probe.emitting.store(true, std::memory_order_release);
    std::printf("midiendo %d impulsos (%.0f s)…\n", count, count * 0.5);
    std::this_thread::sleep_for(std::chrono::milliseconds(int(count * 500 + 600)));
    probe.emitting.store(false, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    AudioOutputUnitStop(outUnit);
    if (!noInput) AudioOutputUnitStop(probe.inUnit);

    if (noInput) {
        std::ofstream ev(eventsPath);
        for (size_t i = 0; i < probe.sent.n.load(); ++i) ev << std::fixed << probe.sent.ns2[i] << ' ' << probe.sent.ns[i] << '\n';
        std::printf("%zu impulsos programados, guardados en %s\n", probe.sent.n.load(), eventsPath.c_str());
        return 0;
    }

    // Pair every impulse sent with the first detection after it (within 100 ms).
    size_t ns = probe.sent.n.load(), nh = probe.heard.n.load();
    std::vector<double> delaysMs;
    std::map<int, int> perChannel;
    size_t h = 0;
    for (size_t s = 0; s < ns; ++s) {
        while (h < nh && probe.heard.ns[h] < probe.sent.ns[s]) ++h;
        if (h < nh && probe.heard.ns[h] - probe.sent.ns[s] < 100e6) {
            delaysMs.push_back((probe.heard.ns[h] - probe.sent.ns[s]) / 1e6);
            ++perChannel[probe.heard.channel[h]];
        }
    }
    std::printf("impulsos enviados %zu, detectados %zu, emparejados %zu, errores de render %llu\n", ns, nh, delaysMs.size(),
                (unsigned long long)probe.renderErrors.load());
    if (delaysMs.size() < 5) {
        std::puts("Casi no hay detecciones: activa Loopback en la salida 1/2 de TotalMix y comprueba que la salida por\n"
                  "defecto del Mac es la Babyface. Con --threshold puedes bajar el umbral.");
        return 1;
    }
    int bestCh = std::max_element(perChannel.begin(), perChannel.end(),
                                  [](auto& a, auto& b) { return a.second < b.second; })->first;
    std::printf("canal de entrada con loopback: %d (%d impulsos)\n", bestCh + 1, perChannel[bestCh]);
    Summary s = summarize(delaysMs);
    std::printf("ida y vuelta: mediana %.3f ms (%.1f muestras)  media %.3f  σ %.3f  mín %.3f  máx %.3f\n", s.median,
                s.median * probe.sampleRate / 1000.0, s.mean, s.stddev, s.min, s.max);

    bool fresh = !std::ifstream(csv).good();
    std::ofstream out(csv, std::ios::app);
    if (fresh) out << "";
    out << label << ',' << probe.sampleRate << ',' << bufFrames << ',' << s.n << ',' << s.median << ',' << s.stddev << ','
        << s.min << ',' << s.max << '\n';
    std::printf("guardado en %s como \"%s\"\n", csv.c_str(), label.c_str());
    return 0;
}
