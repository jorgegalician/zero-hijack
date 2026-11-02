#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "Loudness.h"
#include "SideInput.h"
#include "SideOutput.h"
#include "common/Error.h"

namespace zh::engine {

// What a plugin sees when it asks the host about transport: a stopped transport at a fixed tempo.
// The sample counter advances with the audio so time-based plugins keep a steady clock.
class HostPlayHead : public juce::AudioPlayHead {
public:
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo info;
        const int64_t n = samples.load(std::memory_order_relaxed);
        info.setTimeInSamples(n);
        info.setTimeInSeconds(double(n) / rate.load(std::memory_order_relaxed));
        info.setBpm(120.0);
        info.setTimeSignature(TimeSignature{4, 4});
        info.setPpqPosition(2.0 * double(n) / rate.load(std::memory_order_relaxed));
        info.setIsPlaying(false);
        info.setIsRecording(false);
        info.setIsLooping(false);
        return info;
    }
    std::atomic<int64_t> samples{0};
    std::atomic<double> rate{48000.0};
};

// How the stereo mix is presented to a plug-in. Most effects take a stereo pair. Mono-only ones are run twice, one
// instance for each side (dual mono), so the stereo image survives; mono-in / stereo-out and stereo-in / mono-out ones
// get the mix folded down or the mono output spread over both sides.
enum class Layout { Stereo, DualMono, MonoToStereo, StereoToMono };

// One plugin in the chain. Everything the audio thread touches is either atomic or only ever touched by it.
struct Slot {
    int id = 0;
    juce::PluginDescription description;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::unique_ptr<juce::AudioPluginInstance> plugin2;   // the right-hand instance of a dual-mono plug-in
    std::unique_ptr<juce::AudioProcessorListener> mirror;  // keeps plugin2's parameters equal to plugin's
    Layout layout = Layout::Stereo;
    std::string name;
    std::string alias;   // user-chosen label; empty = show the plugin's own name (message thread only)

    std::atomic<bool> wantActive{true};   // set from UI / Stream Deck, read by the audio thread
    std::atomic<int> latency{0};          // plugin-reported samples, refreshed off the audio thread
    // Silence gate: once the input has been exactly zero for this long (the plug-in's tail, at least 2 s) and its output
    // has been inaudible for a quarter of a second, the audio thread stops calling processBlock until sound arrives.
    std::atomic<float> sleepAfterSeconds{3.f};   // refreshed off the audio thread
    // Linear peak per channel entering / leaving this slot since the UI last read it.
    std::atomic<float> peakInL{0.f}, peakInR{0.f}, peakOutL{0.f}, peakOutR{0.f};

    // Loudness match. The message thread asks (1); the audio thread then measures what enters and leaves this slot over
    // kMatchBlocks x 100 ms (2) and publishes it. The message thread sets 0 to stop.
    static constexpr int kMatchBlocks = 50;
    std::atomic<int> matchState{0};
    std::atomic<int> matchFilled{0};
    std::atomic<float> matchIn{ShortTermLoudness::kSilence}, matchOut{ShortTermLoudness::kSilence};

    // Audio thread only.
    ShortTermLoudness loudIn, loudOut;
    float wet = 1.f;                      // 0 = bypassed (plugin skipped), 1 = fully processed
    int64_t silentIn = 0, quietOut = 0;   // frames of exactly-zero input / inaudible output in a row (silence gate)
    juce::AudioBuffer<float> work, work2;
    juce::MidiBuffer midi, midi2;
    int maxBlock = 0;
    uint32_t workgroupSeen = 0;   // the audio workgroup this plug-in was last told about
    double preparedRate = 0;   // rate of the last prepare(); an idle cached slot is re-prepared if the rate moved

    // Message thread, with the engine stopped. Chooses the layout (stereo, else mono variants); no error on success.
    // A dual-mono plug-in is ready only once `plugin2` exists (Core creates it) and has been prepared with preparePair().
    Error prepare(double sampleRate, int maxBlockSize);
    Error preparePair(double sampleRate, int maxBlockSize);   // plugin2 of a dual-mono slot
    void release();
};

using SlotPtr = std::shared_ptr<Slot>;

// Immutable once published to the engine. `slots` is the monitor chain; `lanes[i]` is the chain of the app the driver
// plays into lane i, run before its audio joins the mix (empty: nothing routed there).
//
// `outputs` are further output pairs on the same interface, each with its own chain: they take the mix after the apps'
// chains and before `slots`, so two pairs of monitors can carry different corrections (docs/DESIGN.md §3). A pair equal
// to the main one is ignored.
// Peak of one endpoint since the UI last took it (linear, after its chain and gain). Raised by the audio thread.
struct PathMeter { std::atomic<float> l{0.f}, r{0.f}; };
using PathMeterPtr = std::shared_ptr<PathMeter>;

// A gain the message thread can move while a fader is dragged, without publishing a new chain.
inline float loadGain(const std::shared_ptr<std::atomic<float>>& a, float fallback = 0.f) {
    return a ? a->load(std::memory_order_relaxed) : fallback;
}

struct OutputPath {
    int pair = 0;                  // first channel (0-based) of the pair on the interface
    std::vector<SlotPtr> slots;
    std::shared_ptr<std::atomic<float>> gain;        // linear, after the chain
    std::shared_ptr<std::atomic<float>> fromSystem;  // linear amount of system sound this pair receives (1 = 0 dB)
    bool muted = false;
    bool volumeKeys = false;      // the Mac volume keys (and their mute) move this pair instead of the main one
    bool bypass = false;           // this path's chain skipped (with its latency)
    // Set when the pair is on another device: the path goes out through it (resampled, its own clock) instead of a pair
    // of the interface. Opened on the message thread by Engine::openSideOutput.
    std::shared_ptr<SideOutput> side;
    PathMeterPtr meter;
};

// A hardware input with its own chain (docs/DESIGN.md §3). After its chain, each destination takes its own send:
// `toMain` and `toOutput` (parallel to Chain::outputs) into the mixes, `toMicGain` into the virtual mic.
struct InputPath {
    std::shared_ptr<SideInput> source;
    std::vector<SlotPtr> slots;
    std::shared_ptr<std::atomic<float>> gain;       // the input's own fader, linear
    bool toMix = false;                             // legacy: a destination with no send of its own is on at unity
    bool toMic = false;
    bool muted = false;
    bool bypass = false;
    PathMeterPtr meter;
    std::shared_ptr<std::atomic<float>> toMain;     // extra send into the main pair, linear; 0 is off
    std::shared_ptr<std::atomic<float>> toMicGain;  // extra send into the virtual mic
    std::vector<std::shared_ptr<std::atomic<float>>> toOutput;
};

struct Chain {
    bool mainBypass = false, appsBypass = false;   // the main output's chain / every app chain skipped
    bool mainHasVolumeKeys = true;                 // false: an OutputPath::volumeKeys pair has them, and the main pair uses mainGain
    bool mainMuted = false;                        // the main pair's own mute, while the volume keys sit on another output
    std::vector<SlotPtr> slots;
    std::vector<std::vector<SlotPtr>> lanes;
    std::vector<SlotPtr> system;                   // the System input's chain: on the app mix, before it goes to any output
    std::vector<OutputPath> outputs;
    std::vector<InputPath> inputs;
    std::shared_ptr<std::atomic<float>> mainFromSystem;  // how much system sound the main pair receives
    std::shared_ptr<std::atomic<float>> mainGain;        // the main pair's own fader, while the volume keys sit elsewhere
};

}  // namespace zh::engine
