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

struct Preset {
    juce::String name;
    std::map<int, bool> active;   // slot id -> active
};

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
    void addPlugin(const juce::PluginDescription& d);
    void removeSlot(int id);
    void moveSlot(int id, int delta);
    void setAlias(int id, const juce::String& alias);   // empty restores the plugin's own name
    void openEditor(int id);
    void setActive(int id, bool active);   // any thread
    bool toggleActive(int id);             // any thread; returns the new state
    void setAllActive(bool active);        // any thread
    std::vector<SlotView> slots() const;   // any thread
    int totalLatencySamples() const;       // active plugins only; any thread

    // ---- isolated listening (main output, after the whole chain; never persisted)
    // Names: mono left right side | lows lowmids mids highs veryhighs. Pressing the active one again turns it off;
    // "off" clears both groups. A channel and a band can be combined.
    void toggleMonitor(const juce::String& name);   // any thread
    juce::String monitorChannel() const;            // "" when stereo
    juce::String monitorBand() const;               // "" when full range

    // ---- presets
    void savePreset(const juce::String& name);
    bool applyPreset(const juce::String& name);   // any thread
    void deletePreset(const juce::String& name);
    juce::StringArray presetNames() const;
    juce::String currentPreset() const;

    // ---- saved chains: the plugins, their order and exact settings, and the listening presets of that chain
    void saveChain(const juce::String& name);
    void loadChain(const juce::String& name);      // asynchronous: plugins load in the background, then swap in at once
    void deleteChain(const juce::String& name);
    std::vector<ChainInfo> chainInfos() const;     // sorted by name
    juce::String currentChain() const;             // "" when the chain is not a saved one
    bool chainModified() const;                    // plugins added, removed or reordered since it was loaded
    juce::String chainLoadStatus() const;          // "" when nothing is loading

    // ---- outputs and settings
    engine::Config engineConfig() const { return engine_.config(); }
    void setOutputs(int mainOut, bool analyzerOn, int analyzerOut);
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
    bool running() const;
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
    void timerCallback() override;
    void reconcile();
    void rebuildChainFrom(std::vector<engine::SlotPtr> slots);
    std::shared_ptr<engine::Chain> chainCopy() const;
    void noteRisk(const engine::SlotPtr& s);   // remember what was just activated, in case it takes the app down
    void checkPreviousCrash();
    juce::File chainsDir() const;
    juce::File chainFile(const juce::String& name) const;
    bool chainIsPristine(const juce::String& name, const std::vector<engine::SlotPtr>& slots) const;
    void applyChain(const juce::String& name, std::vector<engine::SlotPtr> slots, std::vector<Preset> presets);
    void ensurePrepared(const engine::SlotPtr& slot);
    void loadState();
    void instantiateSaved();
    control::HttpResponse handleHttp(const control::HttpRequest& r);
    void changed();   // any thread: notifies listeners on the message thread
    juce::File dataDir() const;
    engine::SlotPtr findSlot(int id) const;

    class EditorWindow;

    engine::Engine engine_;
    std::unique_ptr<hosting::PluginHost> host_;
    control::HttpServer http_;

    mutable juce::CriticalSection lock_;   // guards chain_, presets_, current_
    std::shared_ptr<engine::Chain> chain_ = std::make_shared<engine::Chain>();
    std::vector<Preset> presets_;
    juce::String current_;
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
};

}  // namespace zh::app
