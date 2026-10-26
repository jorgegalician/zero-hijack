#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <functional>
#include <memory>

#include "common/Error.h"

namespace zh::hosting {

// Plugin discovery and instantiation (AU and VST3). Each candidate is probed in a child process of this
// same executable (`--scan`), so a plugin that crashes while loading cannot take the app down.
class PluginHost {
public:
    explicit PluginHost(const juce::File& dataDir);
    ~PluginHost();

    juce::AudioPluginFormatManager& formats() { return formats_; }
    juce::KnownPluginList& known() { return known_; }

    // Effects only (instruments make no sense on a system-wide stereo chain), sorted by manufacturer and name.
    juce::Array<juce::PluginDescription> effects() const;

    // Instant: lists the installed Audio Units from macOS' own registry without loading any of them.
    // Returns how many were new. A plugin that fails to load later is reported when it is added.
    int quickListAudioUnits();

    // Slow and opt-in: loads every candidate of one format in child processes to read its full description.
    // `progress(done, total)` is reported on the message thread.
    void scanAsync(bool force, const juce::String& onlyFormat, std::function<void(int done, int total)> progress, std::function<void()> done);
    bool scanning() const { return scanning_.load(); }

    // The error is PluginIntelOnly for a plug-in with no Apple Silicon code; otherwise PluginLoad with the plug-in's own message.
    using Callback = std::function<void(std::unique_ptr<juce::AudioPluginInstance>, const Error&)>;
    void instantiate(const juce::PluginDescription& d, double sampleRate, int blockSize, Callback cb);
    // Synchronous: a second instance of a plug-in already known to load (message thread only).
    std::unique_ptr<juce::AudioPluginInstance> instantiateNow(const juce::PluginDescription& d, double sampleRate, int blockSize);
    // True when the file at the plug-in's path has no arm64 code; AUs found in the system registry have no path and pass.
    static bool intelOnly(const juce::PluginDescription& d);

    void save();

    // Entry point of the `--scan <format> <identifier> <outfile>` child mode; returns the exit code.
    static int runScanChild(const juce::StringArray& args);

private:
    class ScanThread;

    juce::File dataDir_;
    juce::AudioPluginFormatManager formats_;
    juce::KnownPluginList known_;
    std::atomic<bool> scanning_{false};
    std::unique_ptr<ScanThread> thread_;
};

}  // namespace zh::hosting
