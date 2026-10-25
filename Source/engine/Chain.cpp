#include "Chain.h"

namespace zh::engine {

std::string Slot::prepare(double sampleRate, int maxBlockSize) {
    if (!plugin) return "plugin no cargado";
    plugin->releaseResources();
    plugin->setNonRealtime(false);

    // Main buses stereo in and out. Auxiliary buses (side-chain) are left as the plugin defines them: forcing them
    // off makes some AUs (FabFilter, Kilohearts) crash in render. They simply receive silence.
    auto layout = plugin->getBusesLayout();
    if (layout.getMainInputChannelSet() != juce::AudioChannelSet::stereo() ||
        layout.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) {
        if (layout.inputBuses.size() > 0) layout.inputBuses.getReference(0) = juce::AudioChannelSet::stereo();
        if (layout.outputBuses.size() > 0) layout.outputBuses.getReference(0) = juce::AudioChannelSet::stereo();
        if (!plugin->setBusesLayout(layout)) return "no admite entrada y salida estéreo";
    }
    const int channels = std::max({2, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()});
    plugin->setPlayConfigDetails(plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels(), sampleRate,
                                 maxBlockSize);
    plugin->prepareToPlay(sampleRate, maxBlockSize);
    work.setSize(channels, maxBlockSize, false, true, false);
    midi.ensureSize(256);
    maxBlock = maxBlockSize;
    preparedRate = sampleRate;
    latency.store(plugin->getLatencySamples(), std::memory_order_relaxed);
    wet = wantActive.load() ? 1.f : 0.f;
    return {};
}

void Slot::release() {
    if (plugin) plugin->releaseResources();
}

}  // namespace zh::engine
