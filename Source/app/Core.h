#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

#include <array>
#include <map>
#include <memory>
#include <mutex>

#include "control/HttpServer.h"
#include "engine/Engine.h"
#include "hosting/PluginHost.h"
#include "platform/Platform.h"

namespace zh::app {

struct ChainInfo {
    juce::String name;
    juce::String summary;   // "Pro-Q 4, Sonarworks SoundID Reference"
    int plugins = 0;
};

// How the level meters behave (UI only, saved in state.json).
struct MeterSettings {
    double holdSeconds = 1.2;         // how long the peak marker stays before falling; >= 1000 = never
    double diffWindowSeconds = 1.0;   // the out-in peak difference looks at this much recent signal
    int rangeDb = 60;                 // the bars span -rangeDb .. 0 dBFS
};

// What the interface shows: everything by default, each piece can be hidden in Settings. Hiding something never
// turns it off: it is still measured and applied.
struct UiPrefs {
    int language = 0;   // 0 as the system, 1 Spanish, 2 English
    bool latencyBreakdown = true, samples = true, delta = true, lufs = true, outsideRows = true, appLevel = true;
    bool driverHealth = false, rawCopyInChain = true, crossovers = false, formatMaker = true, trayFull = true;
    bool trayMeter = true;   // the menu-bar icon's bars follow the output level
    bool trayLatency = true;   // the total latency as the menu-bar item's title
};

// An app in the volume list: pinned ones stay listed while silent; others show while they play.
struct AppRow {
    juce::String name, bundleID;
    bool playing = false;    // producing audio right now
    bool pinned = false;
    bool viaDriver = false;  // its audio goes through Zero Hijack
    float gainDb = 0.f;      // -60 or below is silence
    bool muted = false;
};

struct SlotView {
    int id;
    std::string name;         // what the UI shows: the alias when there is one
    std::string pluginName;   // the plugin's own name
    std::string maker;
    std::string format;
    bool active;
    int latency;
    bool failed;
};

// Owns everything and is the single place the UI, the tray and the HTTP server act through.
class Core : private juce::Timer, public juce::ChangeBroadcaster {
public:
    Core();
    ~Core() override;

    void start();
    void startPreview();   // no engine, no HTTP, demo data: used to render the UI offline (`--preview`)
    void shutdown();

    // ---- chain (message thread unless noted)
    void addPlugin(const juce::PluginDescription& d, int afterId = -1);   // -1: at the end
    void retrySlot(int id);   // loads a failed plugin again, in place
    void removeSlot(int id);
    void moveSlot(int id, int delta);
    void setAlias(int id, const juce::String& alias);   // empty restores the plugin's own name
    void openEditor(int id);
    void setActive(int id, bool active);   // any thread
    bool toggleActive(int id);             // any thread; returns the new state
    void setAllActive(bool active);        // any thread
    std::vector<SlotView> slots() const;   // any thread

    // ---- plugin browser
    juce::StringArray favoritePlugins() const { return favorites_; }   // fileOrIdentifier
    juce::StringArray recentPlugins() const { return recents_; }       // most recent first
    void toggleFavoritePlugin(const juce::String& identifier);

    // ---- safe mode: plugins blocked after they took the app down
    bool safeMode() const { return !blocked_.isEmpty(); }
    void unblockPlugins();
    int totalLatencySamples() const;       // active plugins only; any thread
    // Linear in / out peak of each slot (by id) since the last call. Message thread.
    std::map<int, std::pair<float, float>> takeSlotPeaks();

    // ---- isolated listening (main output, after the whole chain; never persisted)
    // Names: mono left right side | lows lowmids mids highs veryhighs. Pressing the active one again turns it off;
    // "off" clears both groups. A channel and a band can be combined.
    void toggleMonitor(const juce::String& name);   // any thread
    juce::String monitorChannel() const;            // "" when stereo
    juce::String monitorBand() const;               // "" when full range

    // ---- master volume: the driver's volume control (the volume keys), applied after the chain. Message thread.
    float masterVolume() const { return preview_ ? 0.72f : engine_.masterVolume(); }   // 0..1
    bool masterMuted() const { return !preview_ && engine_.masterMuted(); }
    void setMasterVolume(float scalar) { if (!preview_) engine_.setMasterVolume(scalar); }
    void setMasterMuted(bool muted) { if (!preview_) engine_.setMasterMuted(muted); }
    static float volumeDb(float scalar) { return scalar <= 0.f ? -1000.f : -64.f + 64.f * std::sqrt(scalar); }   // as the driver maps it

    // ---- global bypass: audio skips every plugin (and their latency), which plugins are active is kept
    void setBypass(bool on);   // any thread
    bool bypass() const { return engine_.bypass(); }

    // ---- per-app volume, applied by the driver before the chain (message thread)
    std::vector<AppRow> appRows() const;                    // pinned first, then other apps playing into Zero Hijack
    std::vector<platform::AudioApp> outsideApps() const;    // playing, but not through Zero Hijack
    void setAppGain(const juce::String& name, float db);
    void setAppMuted(const juce::String& name, bool muted);
    void setAppPinned(const juce::String& name, const juce::String& bundleID, bool pinned);
    std::map<juce::String, float> takeAppPeaks();           // linear peak per app since the last call (shared by window and panel)
    static constexpr float kAppMinDb = -60.f, kAppMaxDb = 12.f;

    // ---- interface preferences
    UiPrefs uiPrefs() const { return ui_; }
    void setUiPrefs(const UiPrefs& p);   // also applies the language at once

    // ---- control by URL (the local HTTP server), off unless turned on
    bool httpEnabled() const { return httpEnabled_; }
    void setHttpEnabled(bool on);

    // ---- what Shortcuts actions call (message thread). Return false when there is nothing to do it to.
    bool loadChainRelative(int delta);   // +1 next, -1 previous saved chain

    // ---- saved chains: the plugins, their order, which are active and their exact settings
    void saveChain(const juce::String& name);
    void loadChain(const juce::String& name);      // asynchronous: plugins load in the background, then swap in at once
    void deleteChain(const juce::String& name);
    void newChain();                               // no plugins, not saved; the saved chain that was loaded stays saved
    std::vector<ChainInfo> chainInfos() const;     // sorted by name
    juce::String currentChain() const;             // "" when the chain is not a saved one
    bool chainModified() const;                    // plugins added, removed or reordered since it was loaded
    juce::String chainLoadStatus() const;          // "" when nothing is loading

    // ---- outputs and settings
    engine::Config engineConfig() const { return engine_.config(); }
    void setOutputs(int mainOut, bool analyzerOn, int analyzerOut);

    // ---- output device: the chosen one, or the previous one while the chosen one is away (AirPods off, unplugged)
    std::vector<juce::String> outputDevices() const;   // what the system offers now
    juce::String preferredDevice() const { return preferredDevice_; }
    juce::String activeDevice() const { return juce::String::fromUTF8(engine_.config().deviceName.c_str()); }   // what is playing now
    void setOutputDevice(const juce::String& name);
    std::vector<double> sampleRates() const;   // what the active device accepts
    void setSampleRate(double rate);
    // Device for the unprocessed copy: "" sends it out of the listening device, as before.
    juce::String analyzerDevice() const { return juce::String::fromUTF8(engine_.config().analyzerDevice.c_str()); }
    void setAnalyzerDevice(const juce::String& name);
    uint32_t outputChannels(const juce::String& device) const;
    void setBuffer(uint32_t frames);
    void setTakeDefault(bool on);
    bool takeDefault() const { return takeDefault_; }
    void takeDefaultNow();
    int httpPort() const { return httpPort_; }
    juce::String token() const { return token_; }
    juce::String httpError() const { return httpError_; }
    void regenerateToken();

    // ---- application settings
    void setReadDelay(uint32_t frames);                  // extra safety against dropouts, adds that much latency
    void setHttpPort(int port);                          // saved now, in effect after restarting the app
    MeterSettings meterSettings() const { return meters_; }
    void setMeterSettings(const MeterSettings& s);
    std::array<double, 4> monitorEdges() const { return edges_; }
    // Crossovers between lows | low mids | mids | highs | very highs. Returns false (and changes nothing) unless
    // they are ascending, at least a third of an octave apart, and between 30 Hz and 18 kHz.
    bool setMonitorEdges(const std::array<double, 4>& hz);
    void resetMonitorEdges();

    // ---- status
    engine::Engine& engine() { return engine_; }
    hosting::PluginHost& plugins() { return *host_; }
    juce::String statusLine() const;
    juce::String lastError() const { return lastError_; }
    engine::DeviceInfo deviceInfo() const;
    uint32_t driverAddedFrames() const;
    // Chain + driver + the interface's buffer and declared output latency: the header's and menu bar's Total.
    double totalFrames() const;
    bool running() const;
    bool isPreview() const { return preview_; }
    std::vector<platform::AudioApp> audioApps() const;
    std::vector<std::string> conflicts() const;
    bool driverIsDefault() const { return preview_ || engine_.driverIsDefaultOutput(); }
    juce::String statusJson() const;   // any thread

    void saveState();
    void restartEngine();
    void resetCounters();   // cuts (late callbacks), silent frames and the margin readout, to measure again from zero

    // Window requests from outside the UI (HTTP) and the window's visibility, mirrored for /status.
    std::function<void(bool)> onWindowRequest;
    std::function<std::vector<std::string>()> trayDump;   // titles of the menu-bar menu, for /status diagnostics
    std::atomic<bool> windowVisible{false};
    static juce::File markerFile();   // exists while the app runs; still there after a crash

    // Best effort when the process is being killed or crashes: leave the system with a working default output.
    void emergencyRestore();

private:
    std::map<juce::String, float> appPeakCache_;
    double appPeakTime_ = 0;
    void timerCallback() override;
    void reconcile();
    void rebuildChainFrom(std::vector<engine::SlotPtr> slots);
    std::shared_ptr<engine::Chain> chainCopy() const;
    void noteRisk(const engine::SlotPtr& s);   // remember what was just activated, in case it takes the app down
    void checkPreviousCrash();
    juce::File chainsDir() const;
    juce::File chainFile(const juce::String& name) const;
    bool chainIsPristine(const juce::String& name, const std::vector<engine::SlotPtr>& slots) const;
    void applyChain(const juce::String& name, std::vector<engine::SlotPtr> slots);
    void ensurePrepared(const engine::SlotPtr& slot);
    void loadState();
    void instantiateSaved();
    control::HttpResponse handleHttp(const control::HttpRequest& r);
    void changed();   // any thread: notifies listeners on the message thread
    void pushAppGains();
    void applyLanguage();
    void startHttp();
    juce::File dataDir() const;
    engine::SlotPtr findSlot(int id) const;

    class EditorWindow;

    engine::Engine engine_;
    std::unique_ptr<hosting::PluginHost> host_;
    control::HttpServer http_;

    mutable juce::CriticalSection lock_;   // guards chain_
    std::shared_ptr<engine::Chain> chain_ = std::make_shared<engine::Chain>();
    int nextId_ = 1;

    struct SavedSlot {
        int id;
        juce::String descriptionXml;
        juce::MemoryBlock state;
        bool active;
        juce::String alias;
    };
    std::vector<SavedSlot> pending_;   // slots still being instantiated at startup

    // Chains already loaded and untouched since: switching back to one is instant.
    std::map<juce::String, std::vector<engine::SlotPtr>> chainCache_;
    std::vector<juce::String> cacheOrder_;
    juce::String chainName_, chainLoadStatus_;
    bool chainModified_ = false;
    MeterSettings meters_;
    std::array<double, 4> edges_ = {150.0, 600.0, 2500.0, 8000.0};
    int loadToken_ = 0;

    std::map<int, std::unique_ptr<EditorWindow>> editors_;
    bool takeDefault_ = true;
    int httpPort_ = 47831;
    juce::String token_;
    juce::String httpError_, lastError_;
    mutable std::mutex appsMutex_;
    std::vector<platform::AudioApp> apps_;
    std::vector<std::string> conflicts_;
    uint64_t lastCycles_ = 0;
    int tuneQuiet_ = 0, tuneSlack_ = 0, tuneHold_ = 0, tuneBad_ = 0;   // auto-tuning of the driver's safety offset
    int stalledTicks_ = 0, retryTicks_ = 0, saveTicks_ = 0, reconcileDelay_ = 0;
    bool preview_ = false;
    std::vector<SlotView> demoSlots_;
    std::vector<platform::AudioApp> demoApps_;
    bool started_ = false;
    bool safeMode_ = false;
    juce::StringArray riskLog_;   // "identifier|unix-seconds" of recent activations
    bool stateDirty_ = false;

    struct AppPref { juce::String bundleID; bool pinned = false; float gainDb = 0.f; bool muted = false; };
    std::map<juce::String, AppPref> appPrefs_;   // by app name
    UiPrefs ui_;
    bool httpEnabled_ = false;
    juce::String preferredDevice_ = "Babyface", fallbackDevice_;
    std::map<juce::String, int> learntSafety_;   // per output device: the driver safety offset the tuner settled on
    void pickDevice();   // points the engine at the preferred device, or the fallback when it is missing
    juce::StringArray favorites_, recents_, blocked_;
};

}  // namespace zh::app
