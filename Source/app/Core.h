#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

#include <array>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <optional>
#include <condition_variable>
#include <thread>

#include "app/EarDetection.h"
#include "common/Error.h"
#include "engine/Engine.h"
#include "engine/Latency.h"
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
    double lufsWindowSeconds = 3.0;   // how much signal the LUFS readings average (0.4 = momentary, 3 = short-term)
    int rangeDb = 60;                 // bars span -rangeDb .. topDb
    int topDb = 6;                    // highest scale mark, dBFS
};

// What the interface shows: everything by default, each piece can be hidden in Settings. Hiding something never
// turns it off: it is still measured and applied.
struct UiPrefs {
    int language = 0;   // 0 as the system, 1 Spanish, 2 English
    bool latencyBreakdown = true, samples = true, delta = true, lufs = true, outsideRows = true, appLevel = true;
    bool driverHealth = false, rawCopyInChain = true, crossovers = false, formatMaker = true, trayFull = true;
    bool trayMeter = true;   // the menu-bar icon's bars follow the output level
    bool trayLatency = true;   // the total latency as the menu-bar item's title
    int stripWidth = 0;   // 0: the design width. A drag on the gap between inputs and outputs sets it.
    std::map<juce::String, int> stripWidths;   // a strip dragged on its own edge, by name; others use stripWidth
    int faderHeight = 0;   // 0: the fader section fills the window. A drag on the line above the meters sets it.
};

// An app in the volume list: pinned ones stay listed while silent; others show while they play.
// Linear peaks of an app's left and right channel.
struct AppPeak { float l = 0.f, r = 0.f; };

struct AppRow {
    juce::String key;    // what settings are stored under: the bundle id, so renaming or translating the app keeps them
    juce::String name, bundleID;
    bool playing = false;    // producing audio right now
    bool pinned = false;
    bool viaDriver = false;  // its audio goes through Zero Hijack
    float gainDb = 0.f;      // -60 or below is silence
    bool muted = false;
    int plugins = 0;         // plug-ins in the app's own chain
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

// Owns everything and is the single place the UI, and the tray act through.
class Core : private juce::Timer, public juce::ChangeBroadcaster {
public:
    Core();
    ~Core() override;

    void start();
    void startPreview();   // no engine, demo data: used to render the UI offline (`--preview`)
    void shutdown();

    // ---- chain (message thread unless noted). Slot ids are unique across the monitor chain and every app's chain, so
    // everything that takes an id works on either.
    // `appKey` empty: the monitor chain; else that app's own chain (see AppRow::key).
    // `setup` runs on the new instance before it is prepared (to set its parameters).
    void addPlugin(const juce::PluginDescription& d, int afterId = -1, const juce::String& appKey = {},
                   std::function<void(juce::AudioPluginInstance&)> setup = {});   // -1: at the end
    // Loudness match: measures what enters and leaves a plug-in over 5 s of the signal that is playing. Poll
    // slotMatch(); when progress reaches 1 the readings are final. addGainAfter() inserts a built-in Gain after a plug-in.
    struct SlotMatch { float progress = 0.f, inLufs = -200.f, outLufs = -200.f; };
    void startSlotMatch(int id);
    SlotMatch slotMatch(int id) const;
    void stopSlotMatch(int id);
    void addGainAfter(int afterId, float db);   // -1: at the end of the monitor chain
    // The same for the whole monitor chain: what enters its first plug-in against what leaves its last.
    void startChainMatch() { if (!preview_) engine_.startChainMatch(); }
    void stopChainMatch() { engine_.stopChainMatch(); }
    SlotMatch chainMatch() const { auto m = engine_.chainMatch(); return {m.progress, m.inLufs, m.outLufs}; }
    void retrySlot(int id);   // loads a failed plugin again, in place
    void removeSlot(int id);
    void moveSlot(int id, int delta);
    void setAlias(int id, const juce::String& alias);   // empty restores the plugin's own name
    void openEditor(int id);
    void setActive(int id, bool active);   // message thread
    bool toggleActive(int id);             // message thread; returns the new state
    void setAllActive(bool active);        // message thread
    std::vector<SlotView> slots() const;   // the monitor chain; any thread
    // ---- app chains: an app's own plug-ins, run on its audio before it joins the mix and the monitor chain. Kept by the
    // app's key (bundle id), so they survive app restarts. At most kMaxAppChains apps have one (the driver's lanes).
    std::vector<SlotView> appSlots(const juce::String& appKey) const;
    int appChainCount() const;
    bool canAddToApp(const juce::String& appKey) const;   // it has a chain already, or there is room for one more
    void removeAppChain(const juce::String& appKey);
    static constexpr int kMaxAppChains = int(shared::kMaxLanes);

    // ---- device roles (docs/DESIGN.md §3): one main output (the device the engine plays through), one main input, and
    // secondaries of each. Strips belong to a device; only those on a main or secondary device play and are listed.
    enum class Dir { Input, Output };
    struct DeviceView { juce::String uid, name; uint32_t channels = 0; bool present = true; };
    DeviceView mainDevice(Dir d) const;                       // output: what plays now
    std::vector<DeviceView> secondaryDevices(Dir d) const;    // in the order they were added
    std::vector<DeviceView> availableDevices(Dir d) const;    // what the system offers now
    void setMainInput(const juce::String& uid);
    void setSecondary(Dir d, const juce::String& uid, bool on);
    bool devicePlays(Dir d, const juce::String& uid) const;
    std::set<int> usedPairs(const juce::String& uid) const;   // output pairs taken on a device, its listening pair too
    bool mainOutputAway() const;                              // the chosen main output is not there: another one plays meanwhile
    void setMainOutput(const juce::String& uid) { setOutputUID(uid.toStdString()); }
    int outputStripCount(const juce::String& uid) const;      // output strips that belong to a device
    std::vector<DeviceView> absentOutputs() const;            // devices with strips that are not connected and have no role

    // ---- output paths: further output pairs on the interface, each with a chain of its own (docs/DESIGN.md §3). Their
    // plug-ins are added, moved and removed like an app's, with outputOwner(name) as the owner key.
    // `deviceUID` empty: a pair of the main output; otherwise that device's pair (resampled unless it is the main one).
    struct OutputView { juce::String name; int pair = 0; float gainDb = 0.f; bool muted = false; int latency = 0; juce::String deviceUID; bool live = true; };
    std::vector<OutputView> outputPaths() const;   // the ones on a device that plays
    std::vector<SlotView> outputSlots(const juce::String& name) const { return appSlots(outputOwner(name)); }
    bool addOutputPath(const juce::String& name, int pair, const juce::String& deviceUID = {});   // false when the name or the pair is taken
    void removeOutputPath(const juce::String& name);
    bool outputRemovable(const juce::String& name) const;   // device channels 1/2 stay
    bool renameOutput(const juce::String& from, const juce::String& to);
    void setOutputPath(const juce::String& name, int pair, float gainDb, bool muted);
    void setOutputGainDb(const juce::String& name, float gainDb);   // live, while a fader moves: no chain publish
    // The device's own volume (0..1) when the output's device has one (Engine::hasOwnVolume): the strip's fader is then that,
    // and its digital gain stays at 0 dB. Empty for an interface. An empty name is the main output.
    std::optional<float> ownVolume(const juce::String& name) const;
    void setOwnVolume(const juce::String& name, float scalar);
    static juce::String outputOwner(const juce::String& name) { return "out:" + name; }
    static bool isOutputOwner(const juce::String& owner) { return owner.startsWith("out:"); }
    static constexpr const char* kSystemOwner = "system";   // the System input's own chain, on every app before the routes
    static bool isSystemOwner(const juce::String& owner) { return owner == kSystemOwner; }
    static bool isEndpointOwner(const juce::String& owner) { return isOutputOwner(owner) || isInputOwner(owner) || isSystemOwner(owner); }

    // ---- scenes: the routing and every chain (endpoints, app chains, plug-in states), saved under a name and recalled
    // in one go (docs/DESIGN.md §2). The output device itself is not part of a scene.
    juce::StringArray sceneNames() const;   // alphabetical
    juce::String currentScene() const { return currentScene_; }   // empty: none recalled or saved yet
    bool saveScene(const juce::String& name);
    bool recallScene(const juce::String& name);   // message thread
    void deleteScene(const juce::String& name);
    bool renameScene(const juce::String& from, const juce::String& to);   // false when the new name is taken or empty

    // ---- input paths: hardware inputs, each with its own chain, optionally joining the mix. Owner key inputOwner(name).
    struct InputView { juce::String name, deviceUID; int channel = 0; float gainDb = 0.f; bool muted = false, toMix = false, live = false; int latency = 0; bool toMic = false; bool mono = false; };
    std::vector<InputView> inputPaths() const;   // the ones on a device that plays
    std::vector<SlotView> inputSlots(const juce::String& name) const { return appSlots(inputOwner(name)); }
    bool addInputPath(const juce::String& name, const juce::String& deviceUID, int channel, bool mono = false);   // false when the name is taken
    void removeInputPath(const juce::String& name);
    bool renameInput(const juce::String& from, const juce::String& to);
    void setInputPath(const juce::String& name, float gainDb, bool muted, bool toMix, bool toMic);
    void setInputGainDb(const juce::String& name, float gainDb);   // live, while a fader moves
    // A send from one input to one destination: "main", an output's name, or "zh-mic".
    // Missing custom state follows the legacy toMix / toMic flags at 0 dB.
    bool routeOn(const juce::String& input, const juce::String& dest) const;
    float routeDb(const juce::String& input, const juce::String& dest) const;
    void setRouteDb(const juce::String& input, const juce::String& dest, float db);
    void setRouteOn(const juce::String& input, const juce::String& dest, bool on);
    // How much system sound a destination receives. "main" is the listening pair; otherwise an output's name.
    float systemSendDb(const juce::String& dest) const;
    void setSystemSendDb(const juce::String& dest, float db);
    void broadcast();   // one refresh after a live drag, so the other views catch up
    // The listening pair's name. Empty stored name shows "Output 1/2" (the pair in use). Preview keeps its own label.
    juce::String mainStripName() const;
    void setMainName(const juce::String& name);   // empty restores the default
    // The one strip the Mac volume keys move: "" none, "main" the listening pair, else an output's name.
    juce::String volumeKeysTarget() const;
    void setVolumeKeysTarget(const juce::String& target);
    float mainGainDb() const;
    void setMainGainDb(float gainDb);   // the listening pair's own fader
    bool mainOwnMuted() const;
    void setMainOwnMuted(bool muted);
    void setInputChannel(const juce::String& name, int channel, bool mono);
    static juce::String inputOwner(const juce::String& name) { return "in:" + name; }
    // Bypass of one endpoint's chain: "" the main output, "system" every app chain, or an output/input owner key.
    bool endpointBypassed(const juce::String& owner) const;
    void setEndpointBypassed(const juce::String& owner, bool on);
    // Peak (linear) of an output or input path since the last call; {0, 0} for anything else.
    std::pair<float, float> takePathPeak(const juce::String& owner);
    static bool isInputOwner(const juce::String& owner) { return owner.startsWith("in:"); }

    // ---- plugin browser
    juce::StringArray favoritePlugins() const { return favorites_; }   // fileOrIdentifier
    juce::StringArray recentPlugins() const { return recents_; }       // most recent first
    void toggleFavoritePlugin(const juce::String& identifier);

    // ---- safe mode: plugins blocked after they took the app down
    bool safeMode() const { return !blocked_.isEmpty(); }
    void unblockPlugins();
    int totalLatencySamples() const;       // active plugins only; any thread
    // Linear in / out peak per channel of each slot (by id) since the last call. Message thread.
    struct SlotPeaks { float inL = 0, inR = 0, outL = 0, outR = 0; };
    std::map<int, SlotPeaks> takeSlotPeaks();

    // ---- isolated listening (main output, after the whole chain; never persisted)
    // Names: mono left right side | lows lowmids mids highs veryhighs. Pressing the active one again turns it off;
    // "off" clears both groups. A channel and a band can be combined.
    void toggleMonitor(const juce::String& name);   // any thread
    juce::String monitorChannel() const;            // "" when stereo
    juce::String monitorBand() const;               // "" when full range

    // Message thread, every tick: the system volume (the driver's volume control, which the keys and macOS' slider move) and
    // the target strip's volume and mute are kept equal, whichever side moved. The driver's volume is never applied to audio.
    void syncVolumeKeys();
    void adoptOwnVolumes();    // a strip whose device has its own volume hands its digital gain to it, never louder
    void retireVolumeKeys();   // once: the volume the keys had set becomes the strip's own level, and the system volume goes back to unity

    // ---- the driver's volume control (the volume keys). Message thread.
    float masterVolume() const { return preview_ ? 0.72f : engine_.masterVolume(); }   // 0..1
    bool masterMuted() const { return !preview_ && engine_.masterMuted(); }
    void setMasterVolume(float scalar) { if (!preview_) engine_.setMasterVolume(scalar); }
    void setMasterMuted(bool muted) { if (!preview_) engine_.setMasterMuted(muted); }
    static float volumeDb(float scalar) { return scalar <= 0.f ? -1000.f : -64.f + 64.f * std::sqrt(scalar); }   // as the driver maps it
    static float volumeScalar(float db) { return db <= -64.f ? 0.f : std::pow((std::min(db, 0.f) + 64.f) / 64.f, 2.f); }

    // ---- global bypass: audio skips every plugin (and their latency), which plugins are active is kept
    void setBypass(bool on);   // any thread
    bool bypass() const { return engine_.bypass(); }

    // ---- per-app volume, applied by the driver before the chain (message thread)
    std::vector<AppRow> appRows() const;                    // pinned first, then other apps playing into Zero Hijack
    std::vector<platform::AudioApp> outsideApps() const;    // playing, but not through Zero Hijack
    void setAppGain(const juce::String& key, float db);
    void setAppGainLive(const juce::String& key, float db);   // while a fader moves: no view refresh
    void setAppMuted(const juce::String& key, bool muted);
    void setAppPinned(const juce::String& key, const juce::String& name, const juce::String& bundleID, bool pinned);
    std::map<juce::String, float> takeAppPeaks();           // linear peak per app (by AppRow::key) since the last call (shared by window and panel)
    // Left and right peak per app, for the stereo meters. The driver publishes one peak per app for now, so both sides show
    // it until it reports each channel.
    std::map<juce::String, AppPeak> takeAppPeaksStereo();
    static constexpr float kAppMinDb = -60.f, kAppMaxDb = 6.f;   // no fader goes above +6 dB

    // ---- interface preferences
    UiPrefs uiPrefs() const { return ui_; }          // a copy, to change and hand back
    const UiPrefs& ui() const { return ui_; }        // for reading while painting: no copy (UI thread only)
    void setUiPrefs(const UiPrefs& p);   // also applies the language at once

    // ---- what Shortcuts actions call (message thread). Return false when there is nothing to do it to.
    bool loadChainRelative(int delta);   // +1 next, -1 previous saved chain
    // Saved chains on an output or an input (owner = outputOwner(name) / inputOwner(name)): the same files as the listening pair's.
    juce::String endpointChain(const juce::String& owner) const;      // "" when the plug-ins are not a saved chain
    bool endpointChainModified(const juce::String& owner) const;
    void saveEndpointChain(const juce::String& owner, const juce::String& name);
    void loadEndpointChain(const juce::String& owner, const juce::String& name);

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

    // ---- output device: the chosen one, or the previous one while the chosen one is away (AirPods off, unplugged).
    // Devices are kept by UID; the names here are what the interface shows (two units of one model get a number).
    std::vector<juce::String> outputDevices() const;   // what the system offers now
    juce::String preferredDevice() const;              // the chosen one, even while it is away
    juce::String activeDevice() const { return juce::String::fromUTF8(engine_.deviceInfo().name.c_str()); }   // what is playing now
    void setOutputDevice(const juce::String& displayName);
    std::vector<double> sampleRates() const;   // what the active device accepts
    std::vector<uint32_t> bufferSizes() const;   // what the active device accepts; none when it chooses its own
    bool bufferSetByDevice() const;              // the active device runs at its own buffer (Bluetooth, AirPlay)
    void setSampleRate(double rate);
    // Device for the unprocessed copy: "" sends it out of the listening device, as before.
    juce::String analyzerDevice() const;
    void setAnalyzerDevice(const juce::String& displayName);
    uint32_t outputChannels(const juce::String& displayName) const;
    void setBuffer(uint32_t frames);
    // Adaptive buffer: the small buffer is held only while a latency-sensitive app (a DAW) plays; otherwise the device runs
    // at 512. Switches happen at silence, with a short restart of the engine.
    bool bufferAdaptive() const { return bufferAdaptive_; }
    void setBufferAdaptive(bool on);
    void setTakeDefault(bool on);
    bool takeDefault() const { return takeDefault_; }
    void takeDefaultNow();
    // When the user picks another output in macOS (Control Center, Sound settings, headphones plugged in), Zero Hijack's
    // own output moves to it and Zero Hijack stays the system output, instead of taking the choice back.
    bool followSystemOutput() const { return followSystemOutput_; }
    void setFollowSystemOutput(bool on);

    // ---- first run: nothing touches the system's sound output until the user has said so
    bool firstRun() const { return !onboarded_; }
    struct Setup {
        juce::String device;           // display name of the output ("" = the one preselected)
        bool takeSystemOutput = true;
        bool rawCopy = false;          // an unprocessed copy on a second pair: opt-in
        uint32_t bufferFrames = 0;     // 0 = leave the device's buffer alone
    };
    void completeSetup(const Setup& s);
    void skipSetup();

    // ---- driver and app maintenance (administrator prompt)
    Error installDriver();             // copies the driver bundled in the app to the system and restarts coreaudiod
    Error uninstallEverything();       // removes the driver, the login items and the app's data; the app then quits
    bool bundledDriverAvailable() const;
    bool driverNeedsInstall() const;   // the driver is missing, or too old to talk to this app

    // ---- diagnostics for support: versions, devices, driver state, recent log, last crash
    juce::String diagnostics() const;                                   // the part that is known at once
    void collectDiagnostics(std::function<void(juce::String)> done);    // adds the last 5 minutes of logs and the last crash; async
    juce::String describeError(const Error& e) const { return describe(e); }
    bool updateCheckConfigured() const { return !platform::updateManifestURL().empty(); }

    // ---- updates: a small JSON file on the releases host says what the latest version is
    struct UpdateInfo { bool available = false; juce::String version, url, notes; };   // the manifest's sha256 is for people checking a download by hand; the app only opens the page
    void checkForUpdate(bool silent);   // asynchronous; the result arrives through the change broadcaster
    UpdateInfo updateInfo() const { return update_; }
    bool autoUpdateCheck() const { return autoUpdateCheck_; }
    void setAutoUpdateCheck(bool on) { autoUpdateCheck_ = on; stateDirty_ = true; changed(); }

    // ---- application settings
    void setReadDelay(uint32_t frames);                  // extra safety against dropouts, adds that much latency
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
    juce::String lastError() const;                     // the last problem, in the interface language
    Err lastErrorCode() const { return lastError_.code; }
    void clearError() { lastError_ = {}; }
    engine::DeviceInfo deviceInfo() const;
    uint32_t driverAddedFrames() const;
    // Chain + driver + the interface's buffer and declared output latency: the header's and menu bar's Total.
    double totalFrames() const;
    bool running() const;
    bool isPreview() const { return preview_; }
    std::vector<platform::AudioApp> audioApps() const;
    std::vector<std::string> conflicts() const;
    bool driverIsDefault() const { return preview_ || engine_.driverIsDefaultOutput(); }
    juce::String driverOwnerNote() const;   // "in use by another user" and the like, for the banner
    juce::String statusJson(bool resetMargin = true) const;   // message thread: the state block of the diagnostics

    void saveState();
    void restartEngine();
    void updateIdle();
    void updateBuffer();
    bool bufferAdaptive_ = false;
    int bufferQuietTicks_ = 0;
    uint64_t bufferSignal_ = 0;
    void resetCounters();   // cuts (late callbacks), silent frames and the margin readout, to measure again from zero
    void resetLoudness(bool input, bool output);   // start the short-term loudness window over. Message thread.

    // The window's visibility, mirrored in the diagnostics.
    std::function<std::vector<std::string>()> trayDump;   // titles of the menu-bar menu, for the diagnostics
    std::atomic<bool> windowVisible{false};
    static juce::File markerFile();   // exists while the app runs; still there after a crash

    // Best effort when the process is being killed or crashes: leave the system with a working default output.
    void emergencyRestore();
    void systemWillSleep();
    void systemDidWake();

private:
    std::map<juce::String, float> appPeakCache_;
    double appPeakTime_ = 0;
    void timerCallback() override;
    int markerTicks_ = 0;
    void reconcile();
    void pollEarDetection();
    void rebuildChainFrom(std::vector<engine::SlotPtr> slots);
    // Where a slot lives: "" the monitor chain, else the app's key. False when no slot has that id.
    bool ownerOf(int id, juce::String& owner) const;
    std::vector<engine::SlotPtr> listOf(const juce::String& owner) const;
    void setList(const juce::String& owner, std::vector<engine::SlotPtr> slots);   // publishes; marks the monitor chain edited
    std::vector<engine::SlotPtr> allSlots() const;
    std::vector<std::vector<engine::SlotPtr>> laneChains() const;   // under lock_
    void markDirty() { stateDirty_ = true; }
    void setError(Err code, const juce::String& detail = {});
    juce::String describe(const Error& e) const;
    std::shared_ptr<engine::Chain> chainCopy() const;
    void noteRisk(const engine::SlotPtr& s);   // remember what was just activated, in case it takes the app down
    void checkPreviousCrash();
    juce::File chainsDir() const;
    juce::File chainFile(const juce::String& name) const;
    bool writeChainFile(const juce::String& name, const std::vector<engine::SlotPtr>& slots);   // false (and an error) when it cannot be written
    std::map<juce::String, int> endpointLoadTokens_;   // per owner: a newer load of its chain cancels an older one
    bool chainIsPristine(const juce::String& name, const std::vector<engine::SlotPtr>& slots) const;
    void applyChain(const juce::String& name, std::vector<engine::SlotPtr> slots);
    void ensurePrepared(const engine::SlotPtr& slot);
    void loadState();
    void writeEndpoints(juce::DynamicObject& root);
    juce::File scenesDir() const { return dataDir().getChildFile("Scenes"); }
    juce::String currentScene_;
    bool mainBypass_ = false, appsBypass_ = false;   // under lock_
    void readEndpoints(const juce::DynamicObject& o);
    void instantiateSaved();
    void changed();   // any thread: notifies listeners on the message thread
    void pushAppGains();
    void adoptNameKeyedPrefs();
    void applyLanguage();
    juce::File dataDir() const;
    engine::SlotPtr findSlot(int id) const;

    class EditorWindow;
    class ParamMirror;
    Error prepareSlot(engine::Slot& s, double rate);

    engine::Engine engine_;
    std::unique_ptr<hosting::PluginHost> host_;

    mutable juce::CriticalSection lock_;   // guards chain_, appChains_ and appLanes_
    std::shared_ptr<engine::Chain> chain_ = std::make_shared<engine::Chain>();
    std::map<juce::String, std::vector<engine::SlotPtr>> appChains_;   // by app key; never empty lists
    std::map<juce::String, int> appLanes_;
    struct OutputPathState {
        juce::String name; int pair = 2; float gainDb = 0.f; bool muted = false; std::vector<engine::SlotPtr> slots;
        juce::String deviceUID;                         // never empty: a strip stays with its device when the main one changes
        juce::String chainName;                         // the saved chain these plug-ins came from or were saved as; empty: unsaved
        bool chainModified = false;                     // plug-ins added, removed or moved since then
        bool bypass = false;
        float fromSystemDb = 0.f;                      // how much system sound this pair receives
        std::shared_ptr<std::atomic<float>> gainLin, fromSystemLin;
        std::shared_ptr<engine::SideOutput> side;       // open while the engine runs, for another device
        engine::PathMeterPtr meter = std::make_shared<engine::PathMeter>();
    };
    void reopenOutputSides();   // message thread: after the engine (re)starts
    struct RouteSend {
        bool custom = false;   // set once this destination has been edited on its own
        bool on = false;
        float db = 0.f;
        std::shared_ptr<std::atomic<float>> lin;
    };
    struct InputPathState {
        juce::String name, deviceUID; int channel = 0; float gainDb = 0.f; bool muted = false, toMix = false, toMic = true, bypass = false, mono = false;
        juce::String chainName;                         // as in OutputPathState
        bool chainModified = false;
        engine::PathMeterPtr meter = std::make_shared<engine::PathMeter>();
        std::vector<engine::SlotPtr> slots;
        std::shared_ptr<engine::SideInput> source;   // open while the engine runs
        std::shared_ptr<std::atomic<float>> gainLin;
        std::map<juce::String, RouteSend> sends;     // "main", an output name, or "zh-mic"
    };
    void storeGain(std::shared_ptr<std::atomic<float>>& slot, float linear);
    float sendLinear(const InputPathState& in, const juce::String& dest) const;
    std::vector<InputPathState> inputs_;   // under lock_
    float mainFromSystemDb_ = 0.f;
    std::shared_ptr<std::atomic<float>> mainFromSystem_;
    juce::String mainName_;                  // empty: the strip is called "Output 1/2"
    float mainGainDb_ = 0.f;                 // own fader while the volume keys sit on another output
    bool mainMuted_ = false;
    std::shared_ptr<std::atomic<float>> mainGainLin_;
    juce::String volumeKeysTarget_;          // see volumeKeysTarget()
    float keysVolume_ = -1.f;                // the system volume last seen or written for the target; -1: not bound yet
    bool keysMuted_ = false;
    juce::String legacyKeysTarget_;          // what the saved state had, kept until retireVolumeKeys() has moved that level
    bool volumeKeysRetired_ = false;
    bool endpointNameTaken(const juce::String& name, bool againstMainLabel) const;   // caller holds lock_
    InputPathState* findInput(const juce::String& owner);   // under lock_
    std::vector<OutputPathState> outputs_;   // under lock_
    struct SystemChainState { std::vector<engine::SlotPtr> slots; juce::String chainName; bool chainModified = false; };
    SystemChainState system_;   // under lock_
    SystemChainState* findSystem(const juce::String& owner) { return isSystemOwner(owner) ? &system_ : nullptr; }   // under lock_
    std::string ownVolumeDevice(const juce::String& name) const;   // the output's device UID; "" is the main output
    OutputPathState* findOutput(const juce::String& owner);   // by owner key; under lock_   // the driver lane of each app chain; kept while it exists so audio never jumps
    std::map<juce::String, std::vector<SlotView>> demoAppSlots_;
    int nextId_ = 1;

    struct SavedSlot {
        int id;
        juce::String descriptionXml;
        juce::MemoryBlock state;
        bool active;
        juce::String alias;
        juce::String appKey;   // "" the monitor chain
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
    Error lastError_;
    // chainInfos(): what was read from each chain file, valid while the file's size and date stay the same.
    struct CachedChainInfo { juce::int64 size = -1, modified = 0; bool valid = false; ChainInfo info; };
    mutable std::mutex chainInfoMutex_;
    mutable std::map<juce::String, CachedChainInfo> chainInfoCache_;
    mutable std::mutex appsMutex_;
    // Which apps play audio: one long-lived worker, woken by CoreAudio's process notifications (and every 10 s in case one
    // is missed). A scan walks every audio process, about 10 ms.
    std::thread appsWorker_;
    std::mutex appsWakeMutex_;
    std::condition_variable appsWake_;
    bool appsDirty_ = true, appsStop_ = false;   // under appsWakeMutex_
    std::unique_ptr<platform::AudioAppsWatcher> appsWatcher_;
    void wakeApps();
    void appsWorkerLoop();
    void refreshConflicts();
    std::atomic<bool> volumeDirty_{true};
    int volumeTicks_ = 0;
    std::string lastScanUID_;
    std::vector<platform::AudioApp> apps_;
    std::vector<std::string> conflicts_;
    uint64_t lastCycles_ = 0;
    engine::latency::SafetyTuner tuner_;   // auto-tuning of the driver's safety offset
    int idleTicks_ = 0;
    bool startRequested_ = false;   // the driver is holding a client's start for the paused output
    EarDetection ear_;
    std::string earUID_;
    uint64_t earSignal_ = 0;
    double earAudibleAt_ = -1e9;
    int stalledTicks_ = 0, retryTicks_ = 0, editorSaveTicks_ = 0, reconcileDelay_ = 0, linkLostTicks_ = 0;
    bool onboarded_ = true;                 // false until the first-run setup is done
    bool followSystemOutput_ = true;
    bool sleeping_ = false;
    bool linkLost_ = false;
    UpdateInfo update_;
    bool autoUpdateCheck_ = true;
    juce::int64 lastUpdateCheck_ = 0;
    bool preview_ = false;
    std::vector<SlotView> demoSlots_;
    std::vector<platform::AudioApp> demoApps_;
    bool started_ = false;
    bool safeMode_ = false;
    juce::StringArray riskLog_;   // "identifier|unix-seconds" of recent activations
    bool stateDirty_ = false;

    struct AppPref { juce::String bundleID, name; bool pinned = false; float gainDb = 0.f; bool muted = false; };
    std::map<juce::String, AppPref> appPrefs_;   // by bundle id (by name for the odd process that has none)
    static juce::String prefKey(const juce::String& bundleID, const juce::String& name) { return bundleID.isNotEmpty() ? bundleID : name; }
    UiPrefs ui_;
    // The listening strip of an output device while another device is the main one: each device keeps its own.
    struct Listening {
        std::vector<engine::SlotPtr> slots;
        juce::String name, chainName;
        bool chainModified = false, muted = false, bypass = false;
        float gainDb = 0.f, fromSystemDb = 0.f;
        int pair = 0;
    };
    std::map<juce::String, Listening> listenings_;   // by device UID, under lock_; never the one playing
    juce::String listeningUID_;                      // the device the main strip's fields belong to
    void syncListening();                            // message thread, engine stopped: swaps them when the main device changed
    static juce::String listeningOwner(const juce::String& uid) { return "listen:" + uid; }
    juce::String activeOutputUID() const;            // "demo" in preview
    juce::String mainInputUID_;
    juce::StringArray secondaryOutputs_, secondaryInputs_;
    juce::String rolePresence_;                            // which devices with a role were there at the last look
    bool inputPresent(const juce::String& uid) const;
    juce::StringArray rolePlayers() const;
    std::map<juce::String, juce::String> deviceNames_;   // last seen name of each device with a role, for while it is away
    bool outputPlays(const juce::String& uid) const { return uid == activeOutputUID() || secondaryOutputs_.contains(uid); }
    bool inputPlays(const juce::String& uid) const { return uid == mainInputUID_ || secondaryInputs_.contains(uid); }
    juce::String preferredUID_, fallbackUID_, preferredName_, fallbackName_, analyzerName_;   // names: what to show while the device is away
    std::map<juce::String, int> learntSafety_;   // per output device (UID): the driver safety offset the tuner settled on
    mutable std::vector<engine::OutputDevice> deviceCache_;   // the list last shown, so a menu index maps to a UID
    void pickDevice();   // points the engine at the preferred device, or the fallback when it is missing
    std::string uidForDisplayName(const juce::String& name) const;
    // Bluetooth headphones that are connected but have no output device yet (see platform::connectedBluetoothAudio). The
    // one asked to connect becomes the chosen device when its output appears, or is given up after `ticks` seconds.
    std::vector<platform::BluetoothAudio> bluetoothWithoutOutput(const std::vector<engine::OutputDevice>& devices) const;
    struct { std::string address; int ticks = 0; } pendingBluetooth_;
    void adoptPendingBluetooth();
    juce::String displayNameOf(const engine::OutputDevice& d, const std::vector<engine::OutputDevice>& all) const;
    void followSystemDefault();
    void setOutputUID(const std::string& uid);
    void refreshDeviceNames();
    juce::StringArray favorites_, recents_, blocked_;
};

}  // namespace zh::app
