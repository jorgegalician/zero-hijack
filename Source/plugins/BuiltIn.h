#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace zh::plugins {

// Zero Hijack's own plug-ins. They are a plug-in format of their own, so the chain loads, saves and opens them exactly
// like an AU or a VST3, but they exist only inside the app.
inline constexpr const char* kFormatName = "Built-in";

class BuiltInFormat : public juce::AudioPluginFormat {
public:
    // Every built-in plug-in, for the plug-in browser.
    static juce::Array<juce::PluginDescription> descriptions();

    juce::String getName() const override { return kFormatName; }
    void findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>&, const juce::String&) override;
    bool fileMightContainThisPluginType(const juce::String& id) override;
    juce::String getNameOfPluginFromIdentifier(const juce::String& id) override;
    bool pluginNeedsRescanning(const juce::PluginDescription&) override { return false; }
    bool doesPluginStillExist(const juce::PluginDescription& d) override { return fileMightContainThisPluginType(d.fileOrIdentifier); }
    bool canScanForPlugins() const override { return false; }
    bool isTrivialToScan() const override { return true; }
    juce::StringArray searchPathsForPlugins(const juce::FileSearchPath&, bool, bool) override { return {}; }
    juce::FileSearchPath getDefaultLocationsToSearch() override { return {}; }
    bool requiresUnblockedMessageThreadDuringCreation(const juce::PluginDescription&) const override { return false; }

private:
    void createPluginInstance(const juce::PluginDescription&, double rate, int block, PluginCreationCallback) override;
};

}  // namespace zh::plugins
