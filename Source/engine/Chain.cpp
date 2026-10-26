#include "Chain.h"

namespace zh::engine {

namespace {
bool offer(juce::AudioProcessor& p, const juce::AudioChannelSet& in, const juce::AudioChannelSet& out) {
    auto layout = p.getBusesLayout();
    if (layout.inputBuses.size() > 0) layout.inputBuses.getReference(0) = in;
    if (layout.outputBuses.size() > 0) layout.outputBuses.getReference(0) = out;
    return p.setBusesLayout(layout);
}
}  // namespace

Error Slot::prepare(double sampleRate, int maxBlockSize) {
    if (!plugin) return Error{Err::PluginNotLoaded, name};
    plugin->releaseResources();
    plugin->setNonRealtime(false);

    // Main buses stereo in and out when the plug-in allows it. Auxiliary buses (side-chain) are left as the plugin defines
    // them: forcing them off makes some AUs (FabFilter, Kilohearts) crash in render. They simply receive silence.
    const auto st = juce::AudioChannelSet::stereo(), mono = juce::AudioChannelSet::mono();
    const auto current = plugin->getBusesLayout();
    if (current.getMainInputChannelSet() == st && current.getMainOutputChannelSet() == st) layout = Layout::Stereo;
    else if (offer(*plugin, st, st)) layout = Layout::Stereo;
    else if (offer(*plugin, mono, mono)) layout = Layout::DualMono;
    else if (offer(*plugin, mono, st)) layout = Layout::MonoToStereo;
    else if (offer(*plugin, st, mono)) layout = Layout::StereoToMono;
    else return Error{Err::PluginNoLayout, name};

    const int channels = std::max({2, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()});
    plugin->setPlayConfigDetails(plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels(), sampleRate, maxBlockSize);
    plugin->prepareToPlay(sampleRate, maxBlockSize);
    work.setSize(channels, maxBlockSize, false, true, false);
    midi.ensureSize(256);
    if (layout != Layout::DualMono) {
        plugin2.reset();
        mirror.reset();
    }
    maxBlock = maxBlockSize;
    preparedRate = sampleRate;
    latency.store(plugin->getLatencySamples(), std::memory_order_relaxed);
    wet = wantActive.load() ? 1.f : 0.f;
    return {};
}

Error Slot::preparePair(double sampleRate, int maxBlockSize) {
    if (!plugin2) return Error{Err::PluginNotLoaded, name};
    plugin2->releaseResources();
    plugin2->setNonRealtime(false);
    if (!offer(*plugin2, juce::AudioChannelSet::mono(), juce::AudioChannelSet::mono())) return Error{Err::PluginNoLayout, name};
    plugin2->setPlayConfigDetails(plugin2->getTotalNumInputChannels(), plugin2->getTotalNumOutputChannels(), sampleRate, maxBlockSize);
    plugin2->prepareToPlay(sampleRate, maxBlockSize);
    work2.setSize(std::max({1, plugin2->getTotalNumInputChannels(), plugin2->getTotalNumOutputChannels()}), maxBlockSize, false, true, false);
    midi2.ensureSize(256);
    return {};
}

void Slot::release() {
    if (plugin) plugin->releaseResources();
    if (plugin2) plugin2->releaseResources();
}

}  // namespace zh::engine
