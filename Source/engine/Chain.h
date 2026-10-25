#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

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

// One plugin in the chain. Everything the audio thread touches is either atomic or only ever touched by it.
struct Slot {
    int id = 0;
    juce::PluginDescription description;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::string name;
    std::string alias;   // user-chosen label; empty = show the plugin's own name (message thread only)

    std::atomic<bool> wantActive{true};   // set from UI / Stream Deck, read by the audio thread
    std::atomic<int> latency{0};          // plugin-reported samples, refreshed off the audio thread
    std::atomic<float> peakIn{0.f}, peakOut{0.f};   // linear peak entering / leaving this slot since the UI last read it

    // Audio thread only.
    float wet = 1.f;                      // 0 = bypassed (plugin skipped), 1 = fully processed
    juce::AudioBuffer<float> work;
    juce::MidiBuffer midi;
    int maxBlock = 0;
    double preparedRate = 0;   // rate of the last prepare(); an idle cached slot is re-prepared if the rate moved

    // Message thread, with the engine stopped. Returns an empty string on success.
    std::string prepare(double sampleRate, int maxBlockSize);
    void release();
};

using SlotPtr = std::shared_ptr<Slot>;

// Immutable once published to the engine.
struct Chain {
    std::vector<SlotPtr> slots;
};

}  // namespace zh::engine
