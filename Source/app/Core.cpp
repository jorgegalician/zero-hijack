#include "Core.h"

#include "app/Text.h"
#include "app/ChainFiles.h"
#include "app/StateMigration.h"
#include "plugins/BuiltIn.h"

#include <os/log.h>

#include <algorithm>
#include <cmath>
#include <thread>
#include <tuple>

namespace zh::app {

using engine::Chain;
using engine::SlotPtr;

namespace {
os_log_t appLog() {
    static os_log_t log = os_log_create("com.zerohijack.app", "app");
    return log;
}

// Errors that the engine itself raises and clears: they go away when it starts again.
bool isEngineError(Err c) {
    switch (c) {
    case Err::NoDevice: case Err::NoDriver: case Err::DriverNoReply: case Err::DriverOutdated: case Err::DriverBusy:
    case Err::DriverRefused: case Err::DriverRate: case Err::StartFailed: case Err::IoProcFailed: case Err::NoOutputs: case Err::NoMemory: case Err::BufferTooLarge:
        return true;
    default:
        return false;
    }
}
}  // namespace

// A window around a plugin's own editor. Closing it saves the plugin state.
class Core::EditorWindow : public juce::DocumentWindow {
public:
    EditorWindow(Core& c, SlotPtr s, juce::AudioProcessorEditor* editor)
        : juce::DocumentWindow(juce::String(s->alias.empty() ? s->name : s->alias), juce::Colours::darkgrey, juce::DocumentWindow::closeButton), core(c), slot(std::move(s)) {
        setUsingNativeTitleBar(true);
        setContentOwned(editor, true);
        setResizable(editor->isResizable(), false);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
        toFront(true);
    }
    void closeButtonPressed() override {
        core.stateDirty_ = true;
        const int id = slot->id;
        juce::MessageManager::callAsync([c = &core, id, slot = slot] {
            c->editors_.erase(id);
            if (slot->plugin2 && slot->plugin) {   // a dual-mono plug-in: the right-hand instance takes the final state
                juce::MemoryBlock state;
                slot->plugin->getStateInformation(state);
                if (state.getSize() > 0) slot->plugin2->setStateInformation(state.getData(), int(state.getSize()));
            }
            c->saveState();
        });
    }
    Core& core;
    SlotPtr slot;
};

namespace {
// ZH_DATA_DIR moves every file the app keeps (state, chains, scenes, plug-in list, crash marker) to another folder, so
// the verification harness (Tools/verify) can run the app from a fixture without touching the user's own data.
juce::File dataRoot() {
    const auto override = juce::SystemStats::getEnvironmentVariable("ZH_DATA_DIR", {});
    if (override.isNotEmpty() && juce::File::isAbsolutePath(override)) return juce::File(override);
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("ZeroHijack");
}
}  // namespace

juce::File Core::markerFile() {
    return dataRoot().getChildFile("running");
}

void Core::noteRisk(const SlotPtr& s) {
    if (!s) return;
    const juce::int64 now = juce::Time::currentTimeMillis() / 1000;
    riskLog_.add(s->description.fileOrIdentifier + "|" + juce::String(now));
    while (riskLog_.size() > 8) riskLog_.remove(0);
    markerFile().replaceWithText(riskLog_.joinIntoString("\n"));
}

// If the last run did not end cleanly, plugins activated shortly before it stopped are blocked, and everything
// else comes back bypassed so the app cannot crash-loop.
void Core::checkPreviousCrash() {
    auto marker = markerFile();
    if (!marker.existsAsFile()) return;
    const juce::int64 diedAt = marker.getLastModificationTime().toMilliseconds() / 1000;
    juce::StringArray blocked;
    juce::String safeModePlugin;
    for (auto& line : juce::StringArray::fromLines(marker.loadFileAsString())) {
        const juce::int64 when = line.fromLastOccurrenceOf("|", false, false).getLargeIntValue();
        if (when >= diedAt - 45) blocked.add(line.upToLastOccurrenceOf("|", false, false));
    }
    safeMode_ = true;
    for (auto& id : blocked) {
        host_->known().addToBlacklist(id);
        blocked_.add(id);
        for (auto it = pending_.begin(); it != pending_.end();) {
            auto xml = juce::parseXML(it->descriptionXml);
            juce::PluginDescription d;
            if (xml && d.loadFromXml(*xml) && d.fileOrIdentifier == id) {
                safeModePlugin = d.name;   // shown by the safe-mode banner
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
    }
    host_->save();
    if (safeModePlugin.isEmpty()) setError(Err::CrashRecovered);
    else setError(Err::SafeMode, safeModePlugin);
    for (auto& p : pending_) p.active = false;
    marker.deleteFile();
}

Core::Core() = default;

Core::~Core() {
    stopTimer();
    appsWatcher_.reset();
    {
        std::lock_guard<std::mutex> g(appsWakeMutex_);
        appsStop_ = true;
    }
    appsWake_.notify_all();
    if (appsWorker_.joinable()) appsWorker_.join();
}

void Core::wakeApps() {
    {
        std::lock_guard<std::mutex> g(appsWakeMutex_);
        appsDirty_ = true;
    }
    appsWake_.notify_one();
}

void Core::refreshConflicts() {
    auto conf = platform::conflictingApps();
    std::lock_guard<std::mutex> g(appsMutex_);
    conflicts_ = std::move(conf);
}

void Core::appsWorkerLoop() {
    for (;;) {
        {
            std::unique_lock<std::mutex> l(appsWakeMutex_);
            appsWake_.wait_for(l, std::chrono::seconds(10), [this] { return appsDirty_ || appsStop_; });
            if (appsStop_) return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));   // a burst of notifications becomes one scan
        {
            std::lock_guard<std::mutex> g(appsWakeMutex_);
            if (appsStop_) return;
            appsDirty_ = false;
        }
        auto apps = platform::runningAudioApps(engine_.config().deviceUID);
        {
            std::lock_guard<std::mutex> g(appsMutex_);
            apps_ = std::move(apps);
        }
        juce::MessageManager::callAsync([this] {
            if (!started_) return;
            adoptNameKeyedPrefs();
            pushAppGains();   // pids come and go with the apps
            changed();
        });
    }
}

juce::File Core::dataDir() const {
    return dataRoot();
}

void Core::changed() {
    juce::MessageManager::callAsync([this] { sendChangeMessage(); });
}

// ------------------------------------------------------------------ lifecycle

void Core::start() {
    host_ = std::make_unique<hosting::PluginHost>(dataDir());
    loadState();
    checkPreviousCrash();
    markerFile().replaceWithText("");
    engine_.onDeviceEvent = [this] {
        juce::MessageManager::callAsync([this] { reconcileDelay_ = 2; });   // debounce: act ~0.5 s after the last event
    };
    engine_.onVolumeEvent = [this] { volumeDirty_ = true; };
    refreshConflicts();
    platform::watchAppLaunches([this] { if (!started_) return; refreshConflicts(); changed(); });
    appsWatcher_ = std::make_unique<platform::AudioAppsWatcher>([this] { wakeApps(); });
    appsWorker_ = std::thread([this] { appsWorkerLoop(); });
    engine_.onActivityEvent = [this] {
        juce::MessageManager::callAsync([this] { if (started_) updateIdle(); });
    };
    engine_.onStartRequest = [this] {
        juce::MessageManager::callAsync([this] { if (started_) { startRequested_ = true; updateIdle(); } });
    };
    platform::setPowerHandlers([this] { systemWillSleep(); }, [this] { systemDidWake(); });
    instantiateSaved();

    started_ = true;
    restartEngine();
    startTimer(250);
    saveState();
    if (host_->known().getNumTypes() == 0) host_->quickListAudioUnits();   // instant; the deep scan is opt-in
    if (autoUpdateCheck_ && juce::Time::currentTimeMillis() - lastUpdateCheck_ > 20LL * 3600 * 1000) checkForUpdate(true);
}

void Core::startPreview() {
    preview_ = true;
    host_ = std::make_unique<hosting::PluginHost>(dataDir());
    if (juce::SystemStats::getEnvironmentVariable("ZH_PREVIEW_LANG", {}) == "en") ui_.language = 2;
    if (juce::SystemStats::getEnvironmentVariable("ZH_PREVIEW_LANG", {}) == "es") { ui_.language = 1; decimalSeparator() = ","; }
    applyLanguage();
    engine::Config cfg;
    engine_.setConfig(cfg);
    demoSlots_ = {{1, "SoundID Reference", "SoundID Reference", "Sonarworks", "VST3", true, 256, false}};
    platform::AudioApp a;
    a.name = "Spotify"; a.bundleID = "com.spotify.client"; a.viaDriver = true; demoApps_.push_back(a);
    a = {}; a.name = "Brave"; a.bundleID = "com.brave.Browser"; a.viaDriver = true; demoApps_.push_back(a);
    a = {}; a.name = "Firefox"; a.bundleID = "org.mozilla.firefox"; a.viaDriver = true; demoApps_.push_back(a);
    a = {}; a.name = "Ableton Live"; a.bundleID = "com.ableton.live"; a.viaInterface = true; demoApps_.push_back(a);
    a = {}; a.name = "Zoom"; a.bundleID = "us.zoom.xos"; a.otherDevice = "MacBook Pro Speakers"; demoApps_.push_back(a);
    a = {}; a.name = "Discord"; a.bundleID = "com.hnc.Discord"; a.otherDevice = "MacBook Pro Speakers"; demoApps_.push_back(a);
    appPrefs_["com.spotify.client"] = {"com.spotify.client", "Spotify", true, -3.5f, false};
    appPrefs_["com.brave.Browser"] = {"com.brave.Browser", "Brave", true, 0.f, false};
    appPrefs_["com.apple.Music"] = {"com.apple.Music", "Music", true, 0.f, false};
    appPrefs_["org.mozilla.firefox"] = {"org.mozilla.firefox", "Firefox", false, -8.f, false};
    demoAppSlots_["com.spotify.client"] = {{12, "Vocal tilt", "Pro-Q 4", "FabFilter", "AudioUnit", true, 0, false},
                                           {13, "Pro-C 2", "Pro-C 2", "FabFilter", "AudioUnit", true, 0, false}};
    chainName_ = u8("Room A");
    chainModified_ = false;
    volumeKeysTarget_ = "main";   // Monitors A takes the Mac volume keys
    listeningUID_ = mainInputUID_ = "demo";
    {   // demo endpoints for the console artboards: Monitors B muted, Headphones, Analyzer, a Mic
        OutputPathState o;
        o.name = "Monitors B"; o.pair = 2; o.muted = true; o.gainDb = -8.f; o.chainName = "Room B"; o.deviceUID = "demo"; outputs_.push_back(o);
        o = {}; o.name = "Headphones"; o.pair = 4; o.gainDb = -6.f; o.chainName = "HD 650"; o.deviceUID = "demo"; outputs_.push_back(o);
        o = {}; o.name = "Analyzer"; o.pair = 6; o.deviceUID = "demo"; outputs_.push_back(o);
        InputPathState in;
        in.name = "Mic"; in.deviceUID = "demo"; in.channel = 0; in.toMic = true; in.mono = true; in.chainName = "Voice"; inputs_.push_back(in);
        demoAppSlots_[outputOwner("Monitors B")] = {{21, "Room B EQ", "Pro-Q 4", "FabFilter", "AudioUnit", true, 0, false}};
        demoAppSlots_[outputOwner("Headphones")] = {{22, "Headphone correction", "Pro-Q 4", "FabFilter", "AudioUnit", true, 0, false},
                                                    {26, "Pro-L 2", "Pro-L 2", "FabFilter", "AudioUnit", true, 2880, false}};
        demoAppSlots_[inputOwner("Mic")] = {{23, "High-pass", "Pro-Q 4", "FabFilter", "AudioUnit", true, 0, false},
                                            {24, "Pro-C 2", "Pro-C 2", "FabFilter", "AudioUnit", true, 0, false},
                                            {25, "Pro-DS", "Pro-DS", "FabFilter", "AudioUnit", true, 0, false}};
        currentScene_ = "Studio";
    }
    if (juce::SystemStats::getEnvironmentVariable("ZH_PREVIEW_FIRSTRUN", {}) == "1") onboarded_ = false;   // renders the first-run sheet
}

engine::DeviceInfo Core::deviceInfo() const {
    if (!preview_) return engine_.deviceInfo();
    engine::DeviceInfo i;
    i.name = "USB Audio Interface";
    i.sampleRate = 48000;
    i.bufferFrames = 64;
    i.outChannels = 14;
    i.safetyOffset = 24;
    i.latency = 32;
    return i;
}

uint32_t Core::driverAddedFrames() const { return preview_ ? 72 : engine_.driverAddedFrames(); }
double Core::totalFrames() const {
    double t = totalLatencySamples() + driverAddedFrames();
    if (running()) {
        const auto i = deviceInfo();
        t += i.bufferFrames + i.safetyOffset + i.latency + i.streamLatency;
    }
    return t;
}

bool Core::running() const { return preview_ || engine_.state() == engine::State::Running; }

void Core::shutdown() {
    stopTimer();
    started_ = false;
    saveState();
    markerFile().deleteFile();
    appsWatcher_.reset();
    {
        std::lock_guard<std::mutex> g(appsWakeMutex_);
        appsStop_ = true;
    }
    appsWake_.notify_all();
    if (appsWorker_.joinable()) appsWorker_.join();
    editors_.clear();
    engine_.stop();
    if (takeDefault_) engine_.restoreDefaultOutput();
}

// ------------------------------------------------------------------ engine supervision

void Core::restartEngine() {
    engine_.stop();
    pickDevice();
    syncListening();
    const double rate = engine_.probeDevice();
    if (rate == 0) {
        // No output at all (not even a fallback): the system output must not be left on Zero Hijack.
        engine_.restoreDefaultOutput();
        setError(Err::NoDevice);
        changed();
        return;
    }
    // Plugins are prepared for the interface's current rate while no audio thread is running.
    std::shared_ptr<Chain> chain;
    {
        juce::ScopedLock sl(lock_);
        chain = chain_;
    }
    for (auto& s : allSlots()) {
        if (s->plugin) s->plugin->setPlayHead(&engine_.playHead());
        // Same rate (another output, a device event): the plugins are ready as they are; preparing them again takes
        // time and makes some reset their state.
        if (s->maxBlock != 0 && std::abs(s->preparedRate - rate) < 0.5) continue;
        s->maxBlock = 0;
        if (prepareSlot(*s, rate)) s->maxBlock = 0;   // stays in the list, skipped by the audio thread
    }
    {
        auto it = learntSafety_.find(u8(engine_.config().deviceUID));
        engine_.setLearntSafety(it == learntSafety_.end() ? 0u : uint32_t(it->second));
    }
    engine_.publishChain(chain);
    const Error err = engine_.start();
    if (err) {
        lastError_ = err;
        if (err.code == Err::DriverBusy) lastError_.detail = std::to_string(engine_.driverOwnerUid());
        if (engine_.state() == engine::State::NoDriver || engine_.state() == engine::State::DriverBusy) engine_.restoreDefaultOutput();
    } else {
        if (isEngineError(lastError_.code)) lastError_ = {};
        if (takeDefault_ && onboarded_) engine_.takeDefaultOutput();
        bool paths = false;
        {
            juce::ScopedLock sl(lock_);
            paths = !outputs_.empty() || !inputs_.empty();
        }
        if (paths) reopenOutputSides();   // the main device or the rate may have changed: each one is opened again for them
    }
    lastCycles_ = 0;
    stalledTicks_ = 0;
    idleTicks_ = 0;
    volumeDirty_ = true;
    tuner_.reset();
    changed();
}

void Core::resetCounters() {
    auto& h = engine_.health();
    h.late = 0;
    h.silent = 0;
    h.minMargin = INT64_MAX;
    changed();
}

void Core::resetLoudness(bool input, bool output) {
    if (!preview_) engine_.resetLoudness(input, output);
}

void Core::emergencyRestore() {
    if (takeDefault_) engine_.restoreDefaultOutput();
}

// The Mac is going to sleep: nothing to do (CoreAudio stops the devices), but remember it, so the first minutes after
// waking are not mistaken for a stalled engine.
void Core::systemWillSleep() {
    sleeping_ = true;
    os_log(appLog(), "system will sleep");
}

// Waking up: devices come back in their own time (USB interfaces, AirPods). Restart the engine cleanly once they have
// had a moment, and again from the watchdog if they are still not there.
void Core::systemDidWake() {
    os_log(appLog(), "system did wake");
    sleeping_ = false;
    stalledTicks_ = 0;
    juce::Timer::callAfterDelay(1500, [this] {
        if (started_ && !sleeping_) restartEngine();
    });
}

// The user (or macOS, for headphones just plugged in) moved the system output somewhere else. Zero Hijack plays through
// that device from now on and takes the system output back, so the choice is honoured instead of fought.
void Core::followSystemDefault() {
    const auto def = engine::Engine::systemDefaultOutput();
    if (!def || def.uid == engine_.config().deviceUID) {
        engine_.takeDefaultOutput();
        return;
    }
    os_log(appLog(), "following the system output to %{public}s", def.uid.c_str());
    setOutputUID(def.uid);
}

void Core::reconcile() {
    using engine::State;
    if (sleeping_) return;
    // A device chosen in an older version is known by name only until it is first seen: then its UID is learnt.
    if (preferredUID_.isEmpty() && preferredName_.isNotEmpty()) {
        const auto uid = engine::Engine::uidForName(preferredName_.toStdString());
        if (!uid.empty()) { preferredUID_ = u8(uid); stateDirty_ = true; }
    }
    if (engine_.state() != State::Running) {
        restartEngine();
        return;
    }
    const double now = engine_.queryDeviceRate();
    if (now == 0 || now != engine_.runningRate() || !engine_.driverPresent()) restartEngine();
    // Playing on the fallback while the chosen device came back: go back to it.
    else if (engine_.config().deviceUID != preferredUID_.toStdString() && preferredUID_.isNotEmpty() && engine::Engine::deviceAvailable(preferredUID_.toStdString())) restartEngine();
    // The system output left Zero Hijack: follow the user's choice, or take it back, as the setting says.
    else if (takeDefault_ && onboarded_ && !engine_.driverIsDefaultOutput()) {
        if (followSystemOutput_) followSystemDefault();
        else engine_.takeDefaultOutput();
    }
    // A device with a role came or went (a mic unplugged mid-call): reopen the side streams so it picks up on its return.
    {
        juce::String seen;
        for (auto& uid : rolePlayers()) seen += uid + (inputPresent(uid) || engine::Engine::deviceAvailable(uid.toStdString()) ? "+" : "-");
        if (seen != rolePresence_) { const bool first = rolePresence_.isEmpty(); rolePresence_ = seen; if (!first) reopenOutputSides(); }
    }
    // The copy's device came back (or left): reopen it.
    const auto cfg = engine_.config();
    if (cfg.analyzerEnabled && !cfg.analyzerDeviceUID.empty() &&
        engine_.analyzerOnSideDevice() != engine::Engine::deviceAvailable(cfg.analyzerDeviceUID))
        engine_.startSide();
}

// Nothing plays into Zero Hijack: once the chains' tails have rung out the engine stops its IOProc, so the interface (a
// Bluetooth link above all) and coreaudiod can idle. It starts again as soon as a process opens the device.
void Core::updateIdle() {
    const bool requested = std::exchange(startRequested_, false);
    if (sleeping_ || engine_.state() != engine::State::Running) return;
    if (requested || engine_.driverRunningSomewhere()) {
        idleTicks_ = 0;
        if (engine_.paused() && !engine_.resumeIO()) {
            os_log(appLog(), "the output would not start again: restarting the engine");
            restartEngine();
        }
        return;
    }
    if (engine_.paused()) return;
    double tail = 0;
    for (auto& s : allSlots())
        if (s->plugin && s->wantActive.load()) tail = std::max(tail, s->plugin->getTailLengthSeconds());
    tail = std::min(tail, 5.0);   // a plug-in that reports an infinite tail does not keep the device awake for ever
    if (++idleTicks_ >= int(std::ceil(tail)) + 2) engine_.pauseIO();
}

// macOS pauses the Now Playing app when a bud comes out of AirPods, but only while they are the system output, and that
// is Zero Hijack. The status is a plain property read; the HAL is not known to notify its changes, so it is polled.
void Core::pollEarDetection() {
    if (sleeping_ || engine_.state() != engine::State::Running) { ear_.reset(); return; }
    const auto info = engine_.deviceInfo();
    std::optional<platform::InEarStatus> status;
    if (info.transport == kAudioDeviceTransportTypeBluetooth || info.transport == kAudioDeviceTransportTypeBluetoothLE)
        status = platform::inEarStatus(engine_.config().deviceUID);
    if (earUID_ != engine_.config().deviceUID) { earUID_ = engine_.config().deviceUID; ear_.reset(); }
    const double now = juce::Time::getMillisecondCounterHiRes() / 1000.0;
    // Apps keep the device open for a while after their player pauses: only sound counts as playing.
    const uint64_t signal = engine_.health().signalCycles.load();
    if (signal != earSignal_) { earSignal_ = signal; earAudibleAt_ = now; }
    const bool playing = !engine_.paused() && now - earAudibleAt_ < 1.0;
    switch (ear_.update(status.has_value(), status && status->bothIn, playing, now)) {
        case EarDetection::Action::Pause:
            os_log(appLog(), "a bud came out: pausing, accepted %d", int(platform::sendMediaCommand(false)));
            break;
        case EarDetection::Action::Play:
            os_log(appLog(), "the buds are back in: resuming, accepted %d", int(platform::sendMediaCommand(true)));
            break;
        case EarDetection::Action::None: break;
    }
}

void Core::timerCallback() {
    if (!started_) return;
    using engine::State;

    if (reconcileDelay_ > 0 && --reconcileDelay_ == 0) reconcile();
    // The volume follows the device and the driver by notification; the count below is the safety net.
    if (volumeDirty_.exchange(false) || ++volumeTicks_ >= 40) {
        volumeTicks_ = 0;
        retireVolumeKeys();
    }
    syncVolumeKeys();

    pollEarDetection();

    // Once a second: housekeeping.
    static int tick = 0;
    if (++tick % 4 != 0) return;
    if (sleeping_) return;

    // Watchdog: a running engine whose callback stopped advancing (sleep, a zombie device) is restarted. So is one whose
    // driver let go of the shared block (coreaudiod restarted, another user's app took it).
    updateIdle();
    updateBuffer();
    adoptOwnVolumes();
    // Playing on the fallback while the chosen device has not come up yet: nothing else announces when its streams appear.
    if (engine_.state() == State::Running && preferredUID_.isNotEmpty() && engine_.config().deviceUID != preferredUID_.toStdString() &&
        engine::Engine::deviceAvailable(preferredUID_.toStdString()))
        reconcile();
    if (engine_.state() == State::Running) {
        const uint64_t cycles = engine_.health().cycles.load();
        if (engine_.paused()) {
            stalledTicks_ = 0;   // stopped on purpose
        } else if (cycles == lastCycles_) {
            if (++stalledTicks_ >= 3) restartEngine();
        } else {
            stalledTicks_ = 0;
        }
        lastCycles_ = cycles;
        retryTicks_ = 0;
        if (!engine_.driverHolding()) {
            if (++linkLostTicks_ >= 2) { linkLostTicks_ = 0; os_log(appLog(), "the driver lost the shared block: attaching again"); restartEngine(); }
        } else {
            linkLostTicks_ = 0;
        }
    } else if (++retryTicks_ >= (engine_.state() == State::DriverBusy ? 5 : 2)) {
        retryTicks_ = 0;
        restartEngine();
    }

    // Crash time reference. Once a minute is enough (the plug-in risk window is 45 s) and spares APFS a metadata write per second.
    if (++markerTicks_ % 60 == 1) markerFile().setLastModificationTime(juce::Time::getCurrentTime());

    if (!pendingBluetooth_.address.empty()) adoptPendingBluetooth();

    // Keep the driver's lead just above what the interface needs (see SafetyTuner). A reading taken while the driver
    // restarts is never trusted: the engine leaves those out.
    if (engine_.state() == State::Running && !engine_.paused()) {
        const int64_t margin = engine_.health().tuneMargin.exchange(INT64_MAX);
        const uint32_t buffer = std::max<uint32_t>(engine_.deviceInfo().bufferFrames, 32);
        engine::latency::SafetyTuner::Input in;
        in.margin = margin;
        in.applied = engine_.driverSafety();
        in.requested = engine_.requestedDriverSafety();
        in.bound = engine_.tunerBound() ? engine_.tunerBound() : engine::latency::tunerBound(engine_.estimatedSafety(), buffer, engine_.deviceInfo().transport);
        in.floor = engine_.tunerFloor();
        const auto d = tuner_.tick(in);
        if (d.request) {
            os_log(appLog(), "driver safety %u -> %u (margin %lld)", in.applied, *d.request, (long long) margin);
            engine_.requestDriverSafety(*d.request);
        }
        // Settled for a while: remember it, so coming back to this device starts right there, with no dropouts.
        if (d.settled) {
            auto& learnt = learntSafety_[u8(engine_.config().deviceUID)];
            if (learnt != int(in.applied)) { learnt = int(in.applied); stateDirty_ = true; }
        }
    }

    // Plugins may change their reported latency at any time.
    {
        for (auto& s : allSlots())
            if (s->plugin) {
                s->latency.store(s->plugin->getLatencySamples(), std::memory_order_relaxed);
                double tail = s->plugin->getTailLengthSeconds();
                if (s->plugin2) tail = std::max(tail, s->plugin2->getTailLengthSeconds());
                if (!std::isfinite(tail) || tail > 10.0) tail = std::isfinite(tail) ? 10.0 : 2.0;   // "infinite" is taken as 2 s
                s->sleepAfterSeconds.store(float(std::max(tail, 2.0) + 0.5), std::memory_order_relaxed);
            }
    }

    // Running apps: see appsWorkerLoop(). The device the scan compares against can change with a restart.
    if (lastScanUID_ != engine_.config().deviceUID) { lastScanUID_ = engine_.config().deviceUID; wakeApps(); }

    // Saving asks every plug-in for its state on the message thread, and some are megabytes (convolution, room
    // correction): it happens when something changed, when an editor closes and at quit, not on a clock. While an editor
    // is open the plug-in's knobs change without telling us, so then (and only then) it is saved once a minute.
    if (!editors_.empty() && ++editorSaveTicks_ >= 60) { editorSaveTicks_ = 0; stateDirty_ = true; }
    if (stateDirty_) saveState();
    changed();
}

// ------------------------------------------------------------------ chain

std::shared_ptr<Chain> Core::chainCopy() const {
    juce::ScopedLock sl(lock_);
    auto c = std::make_shared<Chain>();
    c->slots = chain_->slots;
    return c;
}

SlotPtr Core::findSlot(int id) const {
    for (auto& s : allSlots())
        if (s->id == id) return s;
    return nullptr;
}

std::vector<SlotPtr> Core::allSlots() const {
    juce::ScopedLock sl(lock_);
    auto all = chain_->slots;
    for (auto& [key, list] : appChains_) all.insert(all.end(), list.begin(), list.end());
    for (auto& o : outputs_) all.insert(all.end(), o.slots.begin(), o.slots.end());
    for (auto& i : inputs_) all.insert(all.end(), i.slots.begin(), i.slots.end());
    all.insert(all.end(), system_.slots.begin(), system_.slots.end());
    return all;
}

bool Core::ownerOf(int id, juce::String& owner) const {
    juce::ScopedLock sl(lock_);
    for (auto& s : chain_->slots)
        if (s->id == id) { owner = {}; return true; }
    for (auto& [key, list] : appChains_)
        for (auto& s : list)
            if (s->id == id) { owner = key; return true; }
    for (auto& o : outputs_)
        for (auto& s : o.slots)
            if (s->id == id) { owner = outputOwner(o.name); return true; }
    for (auto& i : inputs_)
        for (auto& s : i.slots)
            if (s->id == id) { owner = inputOwner(i.name); return true; }
    for (auto& s : system_.slots)
        if (s->id == id) { owner = kSystemOwner; return true; }
    return false;
}

std::vector<SlotPtr> Core::listOf(const juce::String& owner) const {
    juce::ScopedLock sl(lock_);
    if (owner.isEmpty()) return chain_->slots;
    if (isOutputOwner(owner)) {
        for (auto& o : outputs_) if (outputOwner(o.name) == owner) return o.slots;
        return {};
    }
    if (isInputOwner(owner)) {
        for (auto& i : inputs_) if (inputOwner(i.name) == owner) return i.slots;
        return {};
    }
    if (isSystemOwner(owner)) return system_.slots;
    auto it = appChains_.find(owner);
    return it == appChains_.end() ? std::vector<SlotPtr>() : it->second;
}

void Core::setList(const juce::String& owner, std::vector<SlotPtr> slots) {
    if (owner.isEmpty()) {
        { juce::ScopedLock sl(lock_); chainModified_ = true; }
        rebuildChainFrom(std::move(slots));
        return;
    }
    if (isEndpointOwner(owner)) {
        std::vector<SlotPtr> master;
        {
            juce::ScopedLock sl(lock_);
            auto touch = [&](auto* e) {   // a chain with plug-ins keeps its name but is marked edited; an empty one has no name
                e->slots = std::move(slots);
                if (e->slots.empty()) { e->chainName = {}; e->chainModified = false; }
                else if (e->chainName.isNotEmpty()) e->chainModified = true;
            };
            if (auto* o = findOutput(owner)) touch(o);
            else if (auto* i = findInput(owner)) touch(i);
            else if (auto* y = findSystem(owner)) touch(y);
            master = chain_->slots;
        }
        rebuildChainFrom(std::move(master));
        return;
    }
    // The app is listed by its settings while it is quiet: make sure it has them, with the name it plays under.
    if (!slots.empty() && appPrefs_[owner].name.isEmpty()) {
        auto& pref = appPrefs_[owner];
        for (auto& app : audioApps())
            if (prefKey(u8(app.bundleID), u8(app.name)) == owner) { pref.name = u8(app.name); pref.bundleID = u8(app.bundleID); }
        if (pref.name.isEmpty()) pref.name = owner;
    }
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        if (slots.empty()) {
            appChains_.erase(owner);
            appLanes_.erase(owner);
        } else {
            appChains_[owner] = std::move(slots);
            if (!appLanes_.count(owner)) {
                for (int lane = 0; lane < kMaxAppChains; ++lane) {
                    bool used = false;
                    for (auto& [k, l] : appLanes_) used = used || l == lane;
                    if (!used) { appLanes_[owner] = lane; break; }
                }
            }
        }
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
    pushAppGains();   // the app goes into its lane, or back into the mix
}

std::vector<std::vector<SlotPtr>> Core::laneChains() const {
    std::vector<std::vector<SlotPtr>> lanes(static_cast<size_t>(kMaxAppChains));
    for (auto& [key, lane] : appLanes_)
        if (auto it = appChains_.find(key); it != appChains_.end() && lane >= 0 && lane < kMaxAppChains) lanes[size_t(lane)] = it->second;
    return lanes;
}

void Core::rebuildChainFrom(std::vector<SlotPtr> slots) {
    auto fresh = std::make_shared<Chain>();
    fresh->slots = std::move(slots);
    {
        juce::ScopedLock sl(lock_);
        fresh->lanes = laneChains();
        fresh->system = system_.slots;
        const juce::String here = activeOutputUID();
        // A strip on a secondary device that is away has no side: it must not fall back to a pair of the main device.
        auto outputRuns = [&](const OutputPathState& o) { return o.deviceUID == here || (o.side && outputPlays(o.deviceUID)); };
        for (auto& o : outputs_) {
            if (!outputRuns(o)) continue;
            engine::OutputPath path;
            path.pair = o.pair;
            path.slots = o.slots;
            storeGain(o.gainLin, juce::Decibels::decibelsToGain(o.gainDb));
            storeGain(o.fromSystemLin, o.fromSystemDb <= -99.f ? 0.f : juce::Decibels::decibelsToGain(o.fromSystemDb));
            path.gain = o.gainLin;
            path.fromSystem = o.fromSystemLin;
            path.muted = o.muted;
            path.bypass = o.bypass;
            path.side = o.side;
            path.meter = o.meter;
            fresh->outputs.push_back(std::move(path));
        }
        for (auto& in : inputs_) {
            if (!inputPlays(in.deviceUID)) continue;
            engine::InputPath path;
            path.source = in.source;
            path.slots = in.slots;
            storeGain(in.gainLin, juce::Decibels::decibelsToGain(in.gainDb));
            path.gain = in.gainLin;
            path.toMix = in.toMix;
            path.toMic = in.toMic;
            path.muted = in.muted;
            path.bypass = in.bypass;
            path.meter = in.meter;
            const float mainG = sendLinear(in, "main");
            auto& mainSlot = in.sends["main"];
            storeGain(mainSlot.lin, mainG);
            path.toMain = mainSlot.lin;
            const float micG = sendLinear(in, "zh-mic");
            auto& micSlot = in.sends["zh-mic"];
            storeGain(micSlot.lin, micG);
            path.toMicGain = micSlot.lin;
            path.toOutput.reserve(outputs_.size());
            for (auto& o : outputs_) {
                if (!outputRuns(o)) continue;   // parallel to fresh->outputs
                const float g = sendLinear(in, o.name);
                auto& slot = in.sends[o.name];
                storeGain(slot.lin, g);
                path.toOutput.push_back(slot.lin);
            }
            fresh->inputs.push_back(std::move(path));
        }
        storeGain(mainFromSystem_, mainFromSystemDb_ <= -99.f ? 0.f : juce::Decibels::decibelsToGain(mainFromSystemDb_));
        fresh->mainFromSystem = mainFromSystem_;
        fresh->mainMuted = mainMuted_;
        storeGain(mainGainLin_, mainGainDb_ <= -99.f ? 0.f : juce::Decibels::decibelsToGain(mainGainDb_));
        fresh->mainGain = mainGainLin_;
        fresh->mainBypass = mainBypass_;
        fresh->appsBypass = appsBypass_;
        chain_ = fresh;
    }
    engine_.publishChain(fresh);
    stateDirty_ = true;
    changed();
}

// Keeps a dual-mono plug-in's right-hand instance equal to the left-hand one: parameter moves are copied across.
class Core::ParamMirror : public juce::AudioProcessorListener {
public:
    ParamMirror(juce::AudioPluginInstance& from, juce::AudioPluginInstance& to) : source(from), target(to) { source.addListener(this); }
    ~ParamMirror() override { source.removeListener(this); }
    void audioProcessorParameterChanged(juce::AudioProcessor*, int index, float value) override {
        auto& params = target.getParameters();
        if (index >= 0 && index < params.size()) params[index]->setValue(value);
    }
    void audioProcessorChanged(juce::AudioProcessor*, const ChangeDetails&) override {}
    juce::AudioPluginInstance& source;
    juce::AudioPluginInstance& target;
};

// Prepares a plug-in for the engine's rate, choosing its channel layout. A mono-only plug-in runs twice, once per side
// (a second instance is made and starts from the first one's state); both are prepared here.
Error Core::prepareSlot(engine::Slot& s, double rate) {
    if (Error e = s.prepare(rate, engine::Engine::kMaxBlock)) return e;
    if (s.layout != engine::Layout::DualMono) return {};
    if (!s.plugin2) {
        s.plugin2 = host_->instantiateNow(s.description, rate, engine::Engine::kMaxBlock);
        if (!s.plugin2) return Error{Err::PluginLoad, s.name};
        s.plugin2->setPlayHead(&engine_.playHead());
        juce::MemoryBlock state;
        s.plugin->getStateInformation(state);
        if (state.getSize() > 0) s.plugin2->setStateInformation(state.getData(), int(state.getSize()));
        s.mirror = std::make_unique<ParamMirror>(*s.plugin, *s.plugin2);
    }
    return s.preparePair(rate, engine::Engine::kMaxBlock);
}

void Core::addPlugin(const juce::PluginDescription& d, int afterId, const juce::String& appKey, std::function<void(juce::AudioPluginInstance&)> setup) {
    if (appKey.isNotEmpty() && !canAddToApp(appKey)) return;
    recents_.removeString(d.fileOrIdentifier);
    recents_.insert(0, d.fileOrIdentifier);
    while (recents_.size() > 12) recents_.remove(recents_.size() - 1);
    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    host_->instantiate(d, rate, engine::Engine::kMaxBlock, [this, d, rate, afterId, appKey, setup = std::move(setup)](std::unique_ptr<juce::AudioPluginInstance> p, const Error& err) {
        if (!p) {
            lastError_ = err.code == Err::PluginIntelOnly ? Error{Err::PluginIntelOnly, d.name.toStdString()} : Error{Err::PluginLoad, (d.name + ": " + u8(err.detail)).toStdString()};
            changed();
            return;
        }
        if (setup) setup(*p);
        auto slot = std::make_shared<engine::Slot>();
        slot->description = d;
        slot->name = d.name.toStdString();
        slot->plugin = std::move(p);
        slot->plugin->setPlayHead(&engine_.playHead());
        if (Error perr = prepareSlot(*slot, rate)) {
            setError(perr.code, d.name);
            changed();
            return;
        }
        {
            juce::ScopedLock sl(lock_);
            slot->id = nextId_++;
        }
        if (appKey.isNotEmpty() && !canAddToApp(appKey)) return;   // the last free chain went while it loaded
        auto slots = listOf(appKey);
        auto at = std::find_if(slots.begin(), slots.end(), [&](auto& s) { return s->id == afterId; });
        slots.insert(at == slots.end() ? slots.end() : at + 1, slot);
        clearError();
        noteRisk(slot);
        setList(appKey, std::move(slots));
    });
}

void Core::startSlotMatch(int id) {
    if (preview_) return;
    if (auto s = findSlot(id)) s->matchState.store(1);
}

Core::SlotMatch Core::slotMatch(int id) const {
    auto s = findSlot(id);
    if (!s) return {};
    return {float(s->matchFilled.load()) / float(engine::Slot::kMatchBlocks), s->matchIn.load(), s->matchOut.load()};
}

void Core::stopSlotMatch(int id) {
    if (auto s = findSlot(id)) s->matchState.store(0);
}

void Core::addGainAfter(int afterId, float db) {
    juce::String owner;
    if (afterId >= 0 && !ownerOf(afterId, owner)) return;
    addPlugin(plugins::BuiltInFormat::descriptions()[0], afterId, owner, [db](juce::AudioPluginInstance& p) {
        if (auto* gain = dynamic_cast<juce::RangedAudioParameter*>(p.getParameters()[0])) gain->setValueNotifyingHost(gain->convertTo0to1(db));
    });
}

void Core::retrySlot(int id) {
    auto old = findSlot(id);
    if (!old) return;
    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    host_->known().removeFromBlacklist(old->description.fileOrIdentifier);
    host_->instantiate(old->description, rate, engine::Engine::kMaxBlock, [this, old, rate](std::unique_ptr<juce::AudioPluginInstance> p, const Error& err) {
        if (!p) {
            lastError_ = err.code == Err::PluginIntelOnly ? Error{Err::PluginIntelOnly, old->description.name.toStdString()} : Error{Err::PluginLoad, (old->description.name + ": " + u8(err.detail)).toStdString()};
            changed();
            return;
        }
        auto slot = std::make_shared<engine::Slot>();
        slot->id = old->id;
        slot->description = old->description;
        slot->name = old->name;
        slot->alias = old->alias;
        slot->plugin = std::move(p);
        {   // what the user dialled in stays, only the failed instance goes
            juce::MemoryBlock state = old->restoreState;
            if (old->plugin) { state.reset(); old->plugin->getStateInformation(state); }
            if (state.getSize() > 0) slot->plugin->setStateInformation(state.getData(), int(state.getSize()));
        }
        slot->plugin->setPlayHead(&engine_.playHead());
        slot->wantActive.store(old->wantActive.load());
        if (prepareSlot(*slot, rate)) slot->maxBlock = 0;
        juce::String owner;
        if (!ownerOf(old->id, owner)) return;
        auto slots = listOf(owner);
        for (auto& s : slots)
            if (s->id == old->id) s = slot;
        clearError();
        if (owner.isEmpty()) rebuildChainFrom(std::move(slots));   // the same plug-in again: not an edit
        else setList(owner, std::move(slots));
    });
}

void Core::toggleFavoritePlugin(const juce::String& identifier) {
    if (favorites_.contains(identifier)) favorites_.removeString(identifier);
    else favorites_.add(identifier);
    stateDirty_ = true;
    changed();
}

void Core::unblockPlugins() {
    for (auto& id : blocked_) host_->known().removeFromBlacklist(id);
    blocked_.clear();
    host_->save();
    clearError();
    changed();
}

void Core::removeSlot(int id) {
    juce::String owner;
    if (!ownerOf(id, owner)) return;
    editors_.erase(id);
    auto slots = listOf(owner);
    slots.erase(std::remove_if(slots.begin(), slots.end(), [&](auto& s) { return s->id == id; }), slots.end());
    setList(owner, std::move(slots));
}

void Core::removeAppChain(const juce::String& appKey) {
    for (auto& s : listOf(appKey)) editors_.erase(s->id);
    setList(appKey, {});
}

void Core::moveSlot(int id, int delta) {
    juce::String owner;
    if (!ownerOf(id, owner)) return;
    auto slots = listOf(owner);
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i]->id != id) continue;
        const size_t j = size_t(std::clamp<int>(int(i) + delta, 0, int(slots.size()) - 1));
        std::swap(slots[i], slots[j]);
        break;
    }
    setList(owner, std::move(slots));
}

void Core::openEditor(int id) {
    auto it = editors_.find(id);
    if (it != editors_.end()) {
        it->second->toFront(true);
        return;
    }
    auto slot = findSlot(id);
    if (!slot || !slot->plugin || !slot->plugin->hasEditor()) return;
    if (auto* ed = slot->plugin->createEditorAndMakeActive()) editors_[id] = std::make_unique<EditorWindow>(*this, slot, ed);
}

void Core::setAlias(int id, const juce::String& alias) {
    auto s = findSlot(id);
    if (!s) return;
    const std::string a = alias.trim().toStdString();
    if (a == s->alias || (a == s->name && s->alias.empty())) return;
    s->alias = a == s->name ? std::string() : a;
    if (juce::String owner; ownerOf(id, owner) && owner.isEmpty()) {
        juce::ScopedLock sl(lock_);
        if (chainName_.isNotEmpty()) chainModified_ = true;
    }
    if (auto it = editors_.find(id); it != editors_.end()) it->second->setName(juce::String(s->alias.empty() ? s->name : s->alias));
    stateDirty_ = true;
    changed();
}

namespace {
const char* const kChannelNames[] = {"", "mono", "left", "right", "side"};
const char* const kBandNames[] = {"", "lows", "lowmids", "mids", "highs", "veryhighs"};
}  // namespace

juce::String Core::monitorChannel() const { return kChannelNames[int(engine_.monitorChannel())]; }
juce::String Core::monitorBand() const { return kBandNames[int(engine_.monitorBand())]; }

void Core::toggleMonitor(const juce::String& rawName) {
    const auto name = rawName.trim().toLowerCase();
    int ch = int(engine_.monitorChannel()), band = int(engine_.monitorBand());
    if (name == "off" || name == "stereo" || name == "full") {
        if (name != "full") ch = 0;
        if (name != "stereo") band = 0;
    } else {
        bool found = false;
        for (int i = 1; i < 5; ++i)
            if (name == kChannelNames[i]) { ch = ch == i ? 0 : i; found = true; }
        for (int i = 1; i < 6; ++i)
            if (name == kBandNames[i]) { band = band == i ? 0 : i; found = true; }
        if (!found) return;
    }
    engine_.setMonitor(engine::MonChannel(ch), engine::MonBand(band));
    changed();
}

void Core::setActive(int id, bool active) {
    if (auto s = findSlot(id)) {
        if (active && !s->wantActive.load()) noteRisk(s);
        s->wantActive.store(active, std::memory_order_relaxed);
    }
    stateDirty_ = true;
    changed();
}

bool Core::toggleActive(int id) {
    auto s = findSlot(id);
    if (!s) return false;
    const bool now = !s->wantActive.load();
    setActive(id, now);
    return now;
}

void Core::setAllActive(bool active) {
    auto chain = chainCopy();   // keep the copy alive for the whole loop
    for (auto& s : chain->slots) s->wantActive.store(active, std::memory_order_relaxed);
    stateDirty_ = true;
    changed();
}

std::vector<SlotView> Core::slots() const {
    if (preview_) return demoSlots_;
    std::vector<SlotView> v;
    juce::ScopedLock sl(lock_);
    for (auto& s : chain_->slots)
        v.push_back({s->id, s->alias.empty() ? s->name : s->alias, s->name, s->description.manufacturerName.toStdString(), s->description.pluginFormatName.toStdString(),
                     s->wantActive.load(), s->latency.load(), s->maxBlock == 0});
    return v;
}

namespace {
std::vector<SlotView> viewsOf(const std::vector<SlotPtr>& list) {
    std::vector<SlotView> v;
    for (auto& s : list)
        v.push_back({s->id, s->alias.empty() ? s->name : s->alias, s->name, s->description.manufacturerName.toStdString(), s->description.pluginFormatName.toStdString(),
                     s->wantActive.load(), s->latency.load(), s->maxBlock == 0});
    return v;
}
}  // namespace

std::vector<SlotView> Core::appSlots(const juce::String& appKey) const {
    if (preview_) { auto it = demoAppSlots_.find(appKey); return it == demoAppSlots_.end() ? std::vector<SlotView>() : it->second; }
    return viewsOf(listOf(appKey));
}

int Core::appChainCount() const {
    if (preview_) return int(demoAppSlots_.size());
    juce::ScopedLock sl(lock_);
    return int(appChains_.size());
}

bool Core::canAddToApp(const juce::String& appKey) const {
    if (appKey.isEmpty() || isEndpointOwner(appKey)) return true;
    if (preview_) return true;
    juce::ScopedLock sl(lock_);
    return appChains_.count(appKey) || int(appChains_.size()) < kMaxAppChains;
}

Core::OutputPathState* Core::findOutput(const juce::String& owner) {
    for (auto& o : outputs_) if (outputOwner(o.name) == owner) return &o;
    return nullptr;
}

std::vector<Core::OutputView> Core::outputPaths() const {
    juce::ScopedLock sl(lock_);
    std::vector<OutputView> v;
    const juce::String here = activeOutputUID();
    for (auto& o : outputs_) {
        if (!outputPlays(o.deviceUID)) continue;
        int latency = 0;
        for (auto& s : o.slots) if (s->wantActive.load()) latency += s->latency.load();
        v.push_back({o.name, o.pair, o.gainDb, o.muted, latency, o.deviceUID, o.deviceUID == here || o.side != nullptr});
    }
    return v;
}

bool Core::addOutputPath(const juce::String& name, int pair, const juce::String& deviceUID) {
    const juce::String uid = deviceUID.isEmpty() ? activeOutputUID() : deviceUID;
    if (usedPairs(uid).count(pair)) return false;
    {
        juce::ScopedLock sl(lock_);
        if (name.isEmpty() || uid.isEmpty() || endpointNameTaken(name, true)) return false;
        OutputPathState o;
        o.name = name;
        o.pair = pair;
        o.deviceUID = uid;
        outputs_.push_back(std::move(o));
    }
    reopenOutputSides();
    return true;
}

std::pair<float, float> Core::takePathPeak(const juce::String& owner) {
    engine::PathMeterPtr m;
    {
        juce::ScopedLock sl(lock_);
        if (auto* o = findOutput(owner)) m = o->meter;
        else if (auto* i = findInput(owner)) m = i->meter;
    }
    if (!m) return {0.f, 0.f};
    return {m->l.exchange(0.f), m->r.exchange(0.f)};
}

bool Core::endpointBypassed(const juce::String& owner) const {
    juce::ScopedLock sl(lock_);
    if (owner.isEmpty()) return mainBypass_;
    if (owner == "system") return appsBypass_;
    for (auto& o : outputs_) if (outputOwner(o.name) == owner) return o.bypass;
    for (auto& i : inputs_) if (inputOwner(i.name) == owner) return i.bypass;
    return false;
}

void Core::setEndpointBypassed(const juce::String& owner, bool on) {
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        if (owner.isEmpty()) mainBypass_ = on;
        else if (owner == "system") appsBypass_ = on;
        else if (auto* o = findOutput(owner)) o->bypass = on;
        else if (auto* i = findInput(owner)) i->bypass = on;
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
}

Core::InputPathState* Core::findInput(const juce::String& owner) {
    for (auto& i : inputs_) if (inputOwner(i.name) == owner) return &i;
    return nullptr;
}

std::vector<Core::InputView> Core::inputPaths() const {
    juce::ScopedLock sl(lock_);
    std::vector<InputView> v;
    for (auto& i : inputs_) {
        if (!inputPlays(i.deviceUID)) continue;
        int latency = 0;
        for (auto& s : i.slots) if (s->wantActive.load()) latency += s->latency.load();
        v.push_back({i.name, i.deviceUID, i.channel, i.gainDb, i.muted, i.toMix, (i.source != nullptr && inputPresent(i.deviceUID)) || preview_, latency, i.toMic, i.mono});
    }
    return v;
}

bool Core::addInputPath(const juce::String& name, const juce::String& deviceUID, int channel, bool mono) {
    {
        juce::ScopedLock sl(lock_);
        if (name.isEmpty() || deviceUID.isEmpty() || endpointNameTaken(name, true)) return false;
        InputPathState i;
        i.name = name;
        i.deviceUID = deviceUID;
        i.channel = channel;
        i.mono = mono;
        inputs_.push_back(std::move(i));
    }
    reopenOutputSides();
    return true;
}

void Core::removeInputPath(const juce::String& name) {
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        inputs_.erase(std::remove_if(inputs_.begin(), inputs_.end(), [&](auto& i) { return i.name == name; }), inputs_.end());
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
}

void Core::setInputPath(const juce::String& name, float gainDb, bool muted, bool toMix, bool toMic) {
    stateDirty_ = true;
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        auto* i = findInput(inputOwner(name));
        if (!i) return;
        i->gainDb = gainDb;
        i->muted = muted;
        i->toMix = toMix;
        i->toMic = toMic;
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
}

void Core::setInputChannel(const juce::String& name, int channel, bool mono) {
    stateDirty_ = true;
    {
        juce::ScopedLock sl(lock_);
        auto* i = findInput(inputOwner(name));
        if (!i || (i->channel == channel && i->mono == mono)) return;
        i->channel = channel;
        i->mono = mono;
    }
    reopenOutputSides();
}

// Opens (again) every other-device output and every hardware input at the engine's current rate.
void Core::reopenOutputSides() {
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        const juce::String here = activeOutputUID();
        for (auto& i : inputs_)
            i.source = preview_ || !inputPlays(i.deviceUID) ? nullptr : engine_.openSideInput(i.deviceUID.toStdString(), i.channel, i.mono);
        for (auto& o : outputs_)
            o.side = preview_ || o.deviceUID == here || !outputPlays(o.deviceUID) ? nullptr : engine_.openSideOutput(o.deviceUID.toStdString(), o.pair);
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
}

void Core::removeOutputPath(const juce::String& name) {
    bool keys = false;
    {
        juce::ScopedLock sl(lock_);
        auto* o = findOutput(outputOwner(name));
        if (!o) return;
        keys = volumeKeysTarget_ == name;
    }
    if (keys) setVolumeKeysTarget({});
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        outputs_.erase(std::remove_if(outputs_.begin(), outputs_.end(), [&](auto& out) { return out.name == name; }), outputs_.end());
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
}

bool Core::endpointNameTaken(const juce::String& name, bool againstMainLabel) const {
    if (name.isEmpty() || name.containsChar('\t') || name.containsChar('\n')) return true;
    const auto low = name.toLowerCase();
    if (low == "main" || low == "zh-mic" || low == "system") return true;
    if (againstMainLabel) {
        const int p = engine_.config().mainOut;
        const auto fallback = tr("output_2f6b") + " " + juce::String(p + 1) + "/" + juce::String(p + 2);
        const auto shown = mainName_.isNotEmpty() ? mainName_ : fallback;
        if (name == shown) return true;
    }
    for (auto& o : outputs_) if (o.name == name) return true;
    for (auto& i : inputs_) if (i.name == name) return true;
    return false;
}

namespace {
void moveDemoChain(std::map<juce::String, std::vector<SlotView>>& demo, const juce::String& from, const juce::String& to) {
    auto it = demo.find(from);
    if (it == demo.end()) return;
    demo[to] = std::move(it->second);
    demo.erase(it);
}
}  // namespace

bool Core::renameOutput(const juce::String& from, const juce::String& to) {
    const auto name = to.trim();
    if (name.isEmpty() || name == from) return name == from && name.isNotEmpty();
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        auto* o = findOutput(outputOwner(from));
        if (!o || endpointNameTaken(name, true)) return false;
        for (auto& in : inputs_) {
            auto it = in.sends.find(from);
            if (it == in.sends.end()) continue;
            in.sends[name] = std::move(it->second);
            in.sends.erase(it);
        }
        if (volumeKeysTarget_ == from) volumeKeysTarget_ = name;
        for (auto& p : pending_)
            if (p.appKey == outputOwner(from)) p.appKey = outputOwner(name);
        if (preview_) moveDemoChain(demoAppSlots_, outputOwner(from), outputOwner(name));
        o->name = name;
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
    return true;
}

bool Core::renameInput(const juce::String& from, const juce::String& to) {
    const auto name = to.trim();
    if (name.isEmpty() || name == from) return name == from && name.isNotEmpty();
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        auto* in = findInput(inputOwner(from));
        if (!in || endpointNameTaken(name, true)) return false;
        for (auto& p : pending_)
            if (p.appKey == inputOwner(from)) p.appKey = inputOwner(name);
        if (preview_) moveDemoChain(demoAppSlots_, inputOwner(from), inputOwner(name));
        in->name = name;
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
    return true;
}

juce::String Core::mainStripName() const {
    juce::ScopedLock sl(lock_);
    if (mainName_.isNotEmpty()) return mainName_;
    const int p = engine_.config().mainOut;
    return tr("output_2f6b") + " " + juce::String(p + 1) + "/" + juce::String(p + 2);
}

void Core::setMainName(const juce::String& name) {
    const auto next = name.trim();
    {
        juce::ScopedLock sl(lock_);
        if (next == mainName_) return;
        if (next.isNotEmpty() && endpointNameTaken(next, false)) return;
        mainName_ = next;
    }
    markDirty();
    changed();
}

juce::String Core::volumeKeysTarget() const {
    juce::ScopedLock sl(lock_);
    return volumeKeysTarget_;
}

void Core::retireVolumeKeys() {
    if (volumeKeysRetired_ || preview_ || !engine_.driverLinked()) return;
    const float driverDb = volumeDb(masterVolume());
    const bool driverMuted = masterMuted();
    const float parked = driverDb <= -99.f ? -100.f : std::min(0.f, driverDb);
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        auto gain = [](float db) { return db <= -99.f ? 0.f : juce::Decibels::decibelsToGain(db); };
        if (legacyKeysTarget_.isEmpty()) {
            mainGainDb_ = parked;
            if (driverMuted) mainMuted_ = true;
            storeGain(mainGainLin_, gain(mainGainDb_));
        } else if (auto* o = findOutput(outputOwner(legacyKeysTarget_))) {
            o->gainDb = parked;
            if (driverMuted) o->muted = true;
            storeGain(o->gainLin, gain(o->gainDb));
        }
        volumeKeysRetired_ = true;
        legacyKeysTarget_ = {};
        master = chain_->slots;
    }
    setMasterVolume(1.f);        // the system volume goes back to unity and stays there
    setMasterMuted(false);
    rebuildChainFrom(std::move(master));
    markDirty();
    changed();
}

float Core::mainGainDb() const {
    juce::ScopedLock sl(lock_);
    return mainGainDb_;
}

bool Core::mainOwnMuted() const {
    juce::ScopedLock sl(lock_);
    return mainMuted_;
}

void Core::setMainGainDb(float gainDb) {
    stateDirty_ = true;
    juce::ScopedLock sl(lock_);
    mainGainDb_ = gainDb <= -99.f ? -100.f : gainDb;
    storeGain(mainGainLin_, mainGainDb_ <= -99.f ? 0.f : juce::Decibels::decibelsToGain(mainGainDb_));
}

std::string Core::ownVolumeDevice(const juce::String& name) const {
    juce::ScopedLock sl(lock_);
    if (name.isNotEmpty())
        for (auto& o : outputs_)
            if (o.name == name) return o.deviceUID.toStdString();
    return engine_.config().deviceUID;
}

std::optional<float> Core::ownVolume(const juce::String& name) const {
    if (preview_) return std::nullopt;
    const std::string uid = ownVolumeDevice(name);
    if (!engine::Engine::hasOwnVolume(uid)) return std::nullopt;
    return engine::Engine::ownVolume(uid);
}

void Core::setOwnVolume(const juce::String& name, float scalar) {
    if (!preview_) engine::Engine::setOwnVolume(ownVolumeDevice(name), scalar);
}

void Core::adoptOwnVolumes() {
    if (preview_) return;
    auto adopt = [&](const std::string& uid, float& gainDb, std::shared_ptr<std::atomic<float>>& lin) {
        if (gainDb == 0.f || !engine::Engine::hasOwnVolume(uid)) return;
        const float at = engine::Engine::ownVolumeAtDb(uid, gainDb);
        if (at < engine::Engine::ownVolume(uid)) engine::Engine::setOwnVolume(uid, at);
        gainDb = 0.f;
        storeGain(lin, 1.f);
        stateDirty_ = true;
    };
    const std::string mainUID = engine_.config().deviceUID;
    juce::ScopedLock sl(lock_);
    adopt(mainUID, mainGainDb_, mainGainLin_);
    for (auto& o : outputs_) adopt(o.deviceUID.toStdString(), o.gainDb, o.gainLin);
}

void Core::setMainOwnMuted(bool muted) {
    stateDirty_ = true;
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        if (mainMuted_ == muted) return;
        mainMuted_ = muted;
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
}

void Core::setVolumeKeysTarget(const juce::String& target) {
    {
        juce::ScopedLock sl(lock_);
        if (target == volumeKeysTarget_) return;
        if (target.isNotEmpty() && target != "main" && !findOutput(outputOwner(target))) return;
        volumeKeysTarget_ = target;
        keysVolume_ = -1.f;   // bound on the next sync: the strip keeps its level and the system volume takes it
    }
    stateDirty_ = true;
    syncVolumeKeys();
    changed();
}

void Core::syncVolumeKeys() {
    if (preview_ || !engine_.driverLinked()) return;
    juce::String target;
    float gainDb = 0.f;
    bool muted = false;
    int pair = 0;
    {
        juce::ScopedLock sl(lock_);
        target = volumeKeysTarget_;
        if (target == "main") { gainDb = mainGainDb_; muted = mainMuted_; }
        else if (auto* o = target.isEmpty() ? nullptr : findOutput(outputOwner(target))) { gainDb = o->gainDb; muted = o->muted; pair = o->pair; }
        else target = {};
    }
    if (target.isEmpty()) { keysVolume_ = -1.f; return; }
    const juce::String ownName = target == "main" ? juce::String() : target;
    const auto own = ownVolume(ownName);
    const float level = own ? *own : volumeScalar(gainDb);
    auto setLevel = [&](float v) {
        if (own) setOwnVolume(ownName, v);
        else if (target == "main") setMainGainDb(std::max(-100.f, volumeDb(v)));
        else setOutputGainDb(target, std::max(-100.f, volumeDb(v)));
    };
    auto setMuted = [&](bool m) {
        if (target == "main") { setMainOwnMuted(m); return; }
        float now = gainDb;
        {
            juce::ScopedLock sl(lock_);
            if (auto* o = findOutput(outputOwner(target))) now = o->gainDb;
        }
        setOutputPath(target, pair, now, m);
    };
    const float drv = masterVolume();
    const bool drvMuted = masterMuted();
    constexpr float kEps = 0.004f;
    if (keysVolume_ < 0.f) {
        setMasterVolume(level);
        setMasterMuted(muted);
        keysVolume_ = level;
        keysMuted_ = muted;
        return;
    }
    if (std::abs(drv - keysVolume_) > kEps) {   // the keys or macOS' slider moved it
        setLevel(drv);
        keysVolume_ = drv;
    } else if (std::abs(level - drv) > kEps) {   // the strip's fader or the device's buttons moved it
        setMasterVolume(level);
        keysVolume_ = level;
    }
    if (drvMuted != keysMuted_) { setMuted(drvMuted); keysMuted_ = drvMuted; }
    else if (muted != drvMuted) { setMasterMuted(muted); keysMuted_ = muted; }
}

bool Core::outputRemovable(const juce::String& name) const {
    juce::ScopedLock sl(lock_);
    for (auto& o : outputs_)
        if (o.name == name) return true;
    return false;
}

void Core::storeGain(std::shared_ptr<std::atomic<float>>& slot, float linear) {
    if (!slot) slot = std::make_shared<std::atomic<float>>(linear);
    else slot->store(linear, std::memory_order_relaxed);
}

float Core::sendLinear(const InputPathState& in, const juce::String& dest) const {
    if (auto it = in.sends.find(dest); it != in.sends.end() && it->second.custom)
        return it->second.on ? (it->second.db <= -99.f ? 0.f : juce::Decibels::decibelsToGain(it->second.db)) : 0.f;
    return (dest == "zh-mic" ? in.toMic : in.toMix) ? 1.f : 0.f;
}

void Core::setOutputGainDb(const juce::String& name, float gainDb) {
    stateDirty_ = true;
    juce::ScopedLock sl(lock_);
    auto* o = findOutput(outputOwner(name));
    if (!o) return;
    o->gainDb = gainDb;
    storeGain(o->gainLin, juce::Decibels::decibelsToGain(gainDb));
}

void Core::setInputGainDb(const juce::String& name, float gainDb) {
    stateDirty_ = true;
    juce::ScopedLock sl(lock_);
    auto* in = findInput(inputOwner(name));
    if (!in) return;
    in->gainDb = gainDb;
    storeGain(in->gainLin, juce::Decibels::decibelsToGain(gainDb));
}

bool Core::routeOn(const juce::String& input, const juce::String& dest) const {
    juce::ScopedLock sl(lock_);
    for (auto& in : inputs_)
        if (in.name == input) {
            if (auto it = in.sends.find(dest); it != in.sends.end() && it->second.custom) return it->second.on;
            return dest == "zh-mic" ? in.toMic : in.toMix;
        }
    return false;
}

float Core::routeDb(const juce::String& input, const juce::String& dest) const {
    juce::ScopedLock sl(lock_);
    for (auto& in : inputs_)
        if (in.name == input) {
            if (auto it = in.sends.find(dest); it != in.sends.end() && it->second.custom) return it->second.db;
            return 0.f;
        }
    return 0.f;
}

void Core::setRouteDb(const juce::String& input, const juce::String& dest, float db) {
    stateDirty_ = true;
    juce::ScopedLock sl(lock_);
    auto* in = findInput(inputOwner(input));
    if (!in) return;
    auto& s = in->sends[dest];
    s.custom = true;
    s.on = true;
    s.db = db <= -99.f ? -100.f : db;
    storeGain(s.lin, s.db <= -99.f ? 0.f : juce::Decibels::decibelsToGain(s.db));
}

void Core::setRouteOn(const juce::String& input, const juce::String& dest, bool on) {
    stateDirty_ = true;
    juce::ScopedLock sl(lock_);
    auto* in = findInput(inputOwner(input));
    if (!in) return;
    auto& s = in->sends[dest];
    if (!s.custom) s.db = 0.f;
    s.custom = true;
    s.on = on;
    storeGain(s.lin, on ? (s.db <= -99.f ? 0.f : juce::Decibels::decibelsToGain(s.db)) : 0.f);
}

float Core::systemSendDb(const juce::String& dest) const {
    juce::ScopedLock sl(lock_);
    if (dest == "main") return mainFromSystemDb_;
    for (auto& o : outputs_) if (o.name == dest) return o.fromSystemDb;
    return 0.f;
}

void Core::setSystemSendDb(const juce::String& dest, float db) {
    stateDirty_ = true;
    juce::ScopedLock sl(lock_);
    const float stored = db <= -99.f ? -100.f : db;
    const float g = stored <= -99.f ? 0.f : juce::Decibels::decibelsToGain(stored);
    if (dest == "main") {
        mainFromSystemDb_ = stored;
        storeGain(mainFromSystem_, g);
    } else if (auto* o = findOutput(outputOwner(dest))) {
        o->fromSystemDb = stored;
        storeGain(o->fromSystemLin, g);
    }
}

void Core::broadcast() {
    stateDirty_ = true;
    changed();
}

void Core::setOutputPath(const juce::String& name, int pair, float gainDb, bool muted) {
    stateDirty_ = true;
    std::vector<SlotPtr> master;
    {
        juce::ScopedLock sl(lock_);
        auto* o = findOutput(outputOwner(name));
        if (!o) return;
        const bool moved = o->pair != pair;
        o->pair = pair;
        o->gainDb = gainDb;
        o->muted = muted;
        if (moved && o->deviceUID != activeOutputUID() && outputPlays(o->deviceUID) && !preview_)
            o->side = engine_.openSideOutput(o->deviceUID.toStdString(), pair);
        master = chain_->slots;
    }
    rebuildChainFrom(std::move(master));
}

std::map<int, Core::SlotPeaks> Core::takeSlotPeaks() {
    std::map<int, SlotPeaks> out;
    if (preview_) {
        const float demo[][2] = {{0.32f, 0.36f}, {0.36f, 0.49f}, {0.49f, 0.49f}, {0.49f, 0.49f}};
        for (size_t i = 0; i < demoSlots_.size() && i < 4; ++i)
            out[demoSlots_[i].id] = {demo[i][0], demo[i][0] * 0.8f, demo[i][1], demo[i][1] * 0.8f};
        for (auto& [key, list] : demoAppSlots_) for (auto& v : list) out[v.id] = {0.4f, 0.32f, 0.4f, 0.32f};
        return out;
    }
    for (auto& s : allSlots())
        out[s->id] = {s->peakInL.exchange(0.f), s->peakInR.exchange(0.f), s->peakOutL.exchange(0.f), s->peakOutR.exchange(0.f)};
    return out;
}

int Core::totalLatencySamples() const {
    int total = 0;
    if (preview_) {
        for (auto& s : demoSlots_) if (s.active) total += s.latency;
        return total;
    }
    juce::ScopedLock sl(lock_);
    for (auto& s : chain_->slots)
        if (s->wantActive.load()) total += s->latency.load();
    return total;
}

// ------------------------------------------------------------------ saved chains

juce::File Core::chainsDir() const { return dataDir().getChildFile("chains"); }

juce::File Core::chainFile(const juce::String& name) const { return chainsDir().getChildFile(chainFileName(name)); }

juce::String Core::currentChain() const { juce::ScopedLock sl(lock_); return chainName_; }
bool Core::chainModified() const { juce::ScopedLock sl(lock_); return chainModified_; }
juce::String Core::chainLoadStatus() const { juce::ScopedLock sl(lock_); return chainLoadStatus_; }

std::vector<ChainInfo> Core::chainInfos() const {
    std::vector<ChainInfo> out;
    if (preview_) {
        out.push_back({u8("Headphones"), u8("FabFilter Pro-Q 4, Sonarworks SoundID Reference"), 2});
        out.push_back({u8("Studio monitors"), u8("Sonarworks SoundID Reference"), 1});
        out.push_back({u8("Limiter only"), "Pro-L 2", 1});
        return out;
    }
    // A chain file holds the full state of every plug-in (megabytes for convolution and room correction), and the menu bar,
    // the chain menu and Shortcuts all ask for this list. A file is parsed again only when its size or date changed.
    std::lock_guard<std::mutex> g(chainInfoMutex_);
    std::map<juce::String, CachedChainInfo> fresh;
    for (auto& f : chainsDir().findChildFiles(juce::File::findFiles, false, "*.json")) {
        const juce::String path = f.getFullPathName();
        const auto size = f.getSize();
        const auto modified = f.getLastModificationTime().toMilliseconds();
        auto hit = chainInfoCache_.find(path);
        if (hit != chainInfoCache_.end() && hit->second.size == size && hit->second.modified == modified) {
            fresh[path] = hit->second;
            if (hit->second.valid) out.push_back(hit->second.info);
            continue;
        }
        CachedChainInfo c;
        c.size = size;
        c.modified = modified;
        auto parsed = juce::JSON::parse(f);
        if (auto* o = parsed.getDynamicObject()) {
            c.info.name = o->getProperty("name").toString();
            juce::StringArray names;
            if (auto* arr = o->getProperty("plugins").getArray())
                for (auto& n : *arr) names.add(n.toString());
            c.info.plugins = names.size();
            c.info.summary = names.joinIntoString(", ");
            c.valid = c.info.name.isNotEmpty();
        }
        fresh[path] = c;
        if (c.valid) out.push_back(c.info);
    }
    chainInfoCache_ = std::move(fresh);   // files that are gone drop out of the cache
    std::sort(out.begin(), out.end(), [](const ChainInfo& a, const ChainInfo& b) { return a.name.compareIgnoreCase(b.name) < 0; });
    return out;
}

bool Core::writeChainFile(const juce::String& name, const std::vector<SlotPtr>& slots) {
    juce::DynamicObject::Ptr root = new juce::DynamicObject();
    root->setProperty("name", name);
    juce::Array<juce::var> slotsVar, namesVar;
    for (auto& s : slots) {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty("active", s->wantActive.load());
        if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
        if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
        if (s->plugin || s->restoreState.getSize() > 0) {
            juce::MemoryBlock state = s->restoreState;
            if (s->plugin) { state.reset(); s->plugin->getStateInformation(state); }
            o->setProperty("state", state.toBase64Encoding());
        }
        slotsVar.add(juce::var(o.get()));
        namesVar.add(u8(s->name));
    }
    root->setProperty("slots", slotsVar);
    root->setProperty("plugins", namesVar);

    chainsDir().createDirectory();
    auto file = chainFile(name);
    auto tmp = file.withFileExtension("tmp");
    if (!tmp.replaceWithText(juce::JSON::toString(juce::var(root.get())))) {
        setError(Err::ChainSave, name);
        changed();
        return false;
    }
    tmp.moveFileTo(file);
    return true;
}

void Core::saveChain(const juce::String& rawName) {
    const auto name = rawName.trim();
    if (name.isEmpty()) return;
    auto chain = chainCopy();
    if (!writeChainFile(name, chain->slots)) return;

    {
        juce::ScopedLock sl(lock_);
        chainName_ = name;
        chainModified_ = false;
    }
    chainCache_[name] = chain->slots;   // these are the live instances, and they match the file exactly
    cacheOrder_.erase(std::remove(cacheOrder_.begin(), cacheOrder_.end(), name), cacheOrder_.end());
    cacheOrder_.push_back(name);
    clearError();
    stateDirty_ = true;
    changed();
}

juce::String Core::endpointChain(const juce::String& owner) const {
    juce::ScopedLock sl(lock_);
    for (auto& o : outputs_) if (outputOwner(o.name) == owner) return o.chainName;
    for (auto& i : inputs_) if (inputOwner(i.name) == owner) return i.chainName;
    if (isSystemOwner(owner)) return system_.chainName;
    return {};
}

bool Core::endpointChainModified(const juce::String& owner) const {
    juce::ScopedLock sl(lock_);
    for (auto& o : outputs_) if (outputOwner(o.name) == owner) return o.chainModified;
    for (auto& i : inputs_) if (inputOwner(i.name) == owner) return i.chainModified;
    if (isSystemOwner(owner)) return system_.chainModified;
    return false;
}

void Core::saveEndpointChain(const juce::String& owner, const juce::String& rawName) {
    const auto name = rawName.trim();
    const auto slots = listOf(owner);
    if (name.isEmpty() || slots.empty()) return;
    if (!writeChainFile(name, slots)) return;
    {
        juce::ScopedLock sl(lock_);
        auto mark = [&](auto* e) { if (e) { e->chainName = name; e->chainModified = false; } };
        mark(findOutput(owner));
        mark(findInput(owner));
        mark(findSystem(owner));
    }
    clearError();
    stateDirty_ = true;
    changed();
}

// The same chain files as the listening pair's, loaded into one output or input: the plug-ins are created, then they replace
// what the strip had.
void Core::loadEndpointChain(const juce::String& owner, const juce::String& rawName) {
    const auto name = rawName.trim();
    auto parsed = juce::JSON::parse(chainFile(name));
    auto* obj = parsed.getDynamicObject();
    if (!obj) {
        setError(Err::ChainMissing, name);
        changed();
        return;
    }
    const int token = ++endpointLoadTokens_[owner];

    struct Pending { juce::String descriptionXml; juce::MemoryBlock state; bool active; juce::String alias; };
    std::vector<Pending> pending;
    if (auto* arr = obj->getProperty("slots").getArray())
        for (auto& sv : *arr) {
            Pending p;
            p.descriptionXml = sv["description"].toString();
            p.state.fromBase64Encoding(sv["state"].toString());
            p.active = bool(sv["active"]);
            p.alias = sv["alias"].toString();
            pending.push_back(std::move(p));
        }

    auto result = std::make_shared<std::vector<SlotPtr>>(pending.size());
    auto remaining = std::make_shared<int>(int(pending.size()));
    auto errors = std::make_shared<juce::StringArray>();
    auto finish = [this, owner, name, token, result, errors] {
        if (endpointLoadTokens_[owner] != token) return;   // a newer load of this strip took over
        std::vector<SlotPtr> slots;
        for (auto& s : *result)
            if (s) slots.push_back(s);
        for (auto& s : slots) ensurePrepared(s);
        for (auto& old : listOf(owner)) editors_.erase(old->id);
        setList(owner, slots);   // marks the strip edited; the name below says it is exactly the saved chain
        {
            juce::ScopedLock sl(lock_);
            auto mark = [&](auto* e) { if (e && !e->slots.empty()) { e->chainName = name; e->chainModified = false; } };
            mark(findOutput(owner));
            mark(findInput(owner));
            mark(findSystem(owner));
        }
        if (errors->isEmpty()) clearError();
        else lastError_ = Error{Err::PluginLoad, errors->joinIntoString("  ").toStdString()};
        stateDirty_ = true;
        changed();
    };
    if (pending.empty()) { finish(); return; }

    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    for (size_t i = 0; i < pending.size(); ++i) {
        juce::PluginDescription d;
        auto xml = juce::parseXML(pending[i].descriptionXml);
        if (!xml || !d.loadFromXml(*xml)) {
            errors->add("?");
            if (--*remaining == 0) finish();
            continue;
        }
        host_->instantiate(d, rate, engine::Engine::kMaxBlock,
            [this, owner, token, i, d, state = pending[i].state, active = pending[i].active, alias = pending[i].alias, result, remaining, errors, finish](std::unique_ptr<juce::AudioPluginInstance> p, const Error& err) {
                if (endpointLoadTokens_[owner] != token) return;
                if (p) {
                    auto slot = std::make_shared<engine::Slot>();
                    {
                        juce::ScopedLock sl(lock_);
                        slot->id = nextId_++;
                    }
                    slot->description = d;
                    slot->name = d.name.toStdString();
                    slot->alias = alias.toStdString();
                    slot->plugin = std::move(p);
                    if (state.getSize() > 0) slot->plugin->setStateInformation(state.getData(), int(state.getSize()));
                    slot->wantActive.store(active);
                    (*result)[i] = slot;
                } else {
                    errors->add(err.code == Err::PluginIntelOnly ? describe(err) : d.name + ": " + u8(err.detail));
                }
                if (--*remaining == 0) finish();
            });
    }
}

void Core::newChain() {
    ++loadToken_;   // a chain still loading must not land on top of the empty one
    applyChain({}, {});
}

void Core::deleteChain(const juce::String& name) {
    chainFile(name).deleteFile();
    chainCache_.erase(name);
    cacheOrder_.erase(std::remove(cacheOrder_.begin(), cacheOrder_.end(), name), cacheOrder_.end());
    { juce::ScopedLock sl(lock_); if (chainName_ == name) chainName_ = {}; }
    stateDirty_ = true;
    changed();
}

void Core::ensurePrepared(const SlotPtr& slot) {
    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    if (!slot->plugin || (slot->maxBlock != 0 && std::abs(slot->preparedRate - rate) < 0.5)) return;
    slot->plugin->setPlayHead(&engine_.playHead());
    if (prepareSlot(*slot, rate)) slot->maxBlock = 0;   // stays listed, skipped when processing
}

// True when every plugin of `slots` is in exactly the state the saved chain has.
bool Core::chainIsPristine(const juce::String& name, const std::vector<SlotPtr>& slots) const {
    auto parsed = juce::JSON::parse(chainFile(name));
    auto* o = parsed.getDynamicObject();
    auto* arr = o ? o->getProperty("slots").getArray() : nullptr;
    if (!arr || int(arr->size()) != int(slots.size())) return false;
    for (size_t i = 0; i < slots.size(); ++i) {
        juce::MemoryBlock saved, now;
        saved.fromBase64Encoding((*arr)[int(i)]["state"].toString());
        if (!slots[i]->plugin) return false;
        if (juce::String((*arr)[int(i)]["alias"].toString()).toStdString() != slots[i]->alias) return false;
        slots[i]->plugin->getStateInformation(now);
        if (!saved.matches(now.getData(), now.getSize())) return false;
    }
    return true;
}

void Core::applyChain(const juce::String& name, std::vector<SlotPtr> slots) {
    // The chain being replaced stays loaded in memory when it is exactly as it was saved, so coming back is instant.
    juce::String outgoingName;
    bool outgoingModified;
    std::vector<SlotPtr> outgoing;
    {
        juce::ScopedLock sl(lock_);
        outgoingName = chainName_;
        outgoingModified = chainModified_;
        outgoing = chain_->slots;
    }
    if (outgoingName.isNotEmpty() && outgoingName != name) {
        if (!outgoingModified && !outgoing.empty() && chainIsPristine(outgoingName, outgoing)) {
            chainCache_[outgoingName] = outgoing;
            cacheOrder_.erase(std::remove(cacheOrder_.begin(), cacheOrder_.end(), outgoingName), cacheOrder_.end());
            cacheOrder_.push_back(outgoingName);
        } else {
            chainCache_.erase(outgoingName);   // its cached instances were changed since the chain was saved
            cacheOrder_.erase(std::remove(cacheOrder_.begin(), cacheOrder_.end(), outgoingName), cacheOrder_.end());
        }
    }
    editors_.clear();
    rebuildChainFrom(std::move(slots));
    {
        juce::ScopedLock sl(lock_);
        chainName_ = name;
        chainModified_ = false;
        chainLoadStatus_ = {};
    }
    cacheOrder_.erase(std::remove(cacheOrder_.begin(), cacheOrder_.end(), name), cacheOrder_.end());
    cacheOrder_.push_back(name);
    while (cacheOrder_.size() > 8) {
        chainCache_.erase(cacheOrder_.front());
        cacheOrder_.erase(cacheOrder_.begin());
    }
    stateDirty_ = true;
    changed();
}

void Core::loadChain(const juce::String& rawName) {
    const auto name = rawName.trim();
    auto file = chainFile(name);
    auto parsed = juce::JSON::parse(file);
    auto* obj = parsed.getDynamicObject();
    if (!obj) {
        setError(Err::ChainMissing, name);
        changed();
        return;
    }
    {
        juce::ScopedLock sl(lock_);
        if (name == chainName_ && !chainModified_) return;   // already loaded and untouched
    }
    const int token = ++loadToken_;

    {
        juce::ScopedLock sl(lock_);
        if (name == chainName_) chainCache_.erase(name);   // modified: go back to the file, not to the edited instances
    }
    if (auto it = chainCache_.find(name); it != chainCache_.end()) {
        auto slots = it->second;
        for (auto& s : slots) ensurePrepared(s);
        applyChain(name, slots);
        return;
    }

    struct Pending { juce::String descriptionXml; juce::MemoryBlock state; bool active; juce::String alias; };
    std::vector<Pending> pending;
    if (auto* arr = obj->getProperty("slots").getArray())
        for (auto& sv : *arr) {
            Pending p;
            p.descriptionXml = sv["description"].toString();
            p.state.fromBase64Encoding(sv["state"].toString());
            p.active = bool(sv["active"]);
            p.alias = sv["alias"].toString();
            pending.push_back(std::move(p));
        }
    if (pending.empty()) {
        applyChain(name, {});
        return;
    }

    auto result = std::make_shared<std::vector<SlotPtr>>(pending.size());
    auto remaining = std::make_shared<int>(int(pending.size()));
    auto errors = std::make_shared<juce::StringArray>();
    { juce::ScopedLock sl(lock_); chainLoadStatus_ = tr("loading_c451") + name + tr("text_98e5"); }
    changed();

    auto finish = [this, name, token, result, errors] {
        if (token != loadToken_) return;   // a newer load took over
        std::vector<SlotPtr> slots;
        for (auto& s : *result)
            if (s) slots.push_back(s);
        for (auto& s : slots) ensurePrepared(s);
        applyChain(name, slots);
        if (errors->isEmpty()) clearError();
        else lastError_ = Error{Err::PluginLoad, errors->joinIntoString("  ").toStdString()};
        changed();
    };

    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    for (size_t i = 0; i < pending.size(); ++i) {
        juce::PluginDescription d;
        auto xml = juce::parseXML(pending[i].descriptionXml);
        if (!xml || !d.loadFromXml(*xml)) {
            errors->add("?");
            if (--*remaining == 0) finish();
            continue;
        }
        host_->instantiate(d, rate, engine::Engine::kMaxBlock,
            [this, token, i, d, state = pending[i].state, active = pending[i].active, alias = pending[i].alias, result, remaining, errors, finish, name](std::unique_ptr<juce::AudioPluginInstance> p, const Error& err) {
                if (token != loadToken_) return;
                if (p) {
                    auto slot = std::make_shared<engine::Slot>();
                    {
                        juce::ScopedLock sl(lock_);
                        slot->id = nextId_++;
                    }
                    slot->description = d;
                    slot->name = d.name.toStdString();
                    slot->alias = alias.toStdString();
                    slot->plugin = std::move(p);
                    if (state.getSize() > 0) slot->plugin->setStateInformation(state.getData(), int(state.getSize()));
                    slot->wantActive.store(active);
                    (*result)[i] = slot;
                } else {
                    errors->add(err.code == Err::PluginIntelOnly ? describe(err) : d.name + ": " + u8(err.detail));
                }
                {
                    juce::ScopedLock sl(lock_);
                    chainLoadStatus_ = tr("loading_c451") + name + tr("text_d97f") + juce::String(int(result->size()) - *remaining + 1) + "/" + juce::String(int(result->size())) + u8(")…");
                }
                if (--*remaining == 0) finish();
                else changed();
            });
    }
}

// ------------------------------------------------------------------ settings

void Core::setOutputs(int mainOut, bool, int) {
    auto c = engine_.config();
    c.mainOut = mainOut;
    c.analyzerEnabled = false;   // a copy of the system output is no longer a separate feature
    engine_.setConfig(c);
    stateDirty_ = true;
    changed();
}

void Core::setBuffer(uint32_t frames) {
    auto c = engine_.config();
    c.bufferFrames = frames;
    engine_.setConfig(c);
    stateDirty_ = true;
    restartEngine();
}

void Core::setBufferAdaptive(bool on) {
    if (bufferAdaptive_ == on) return;
    bufferAdaptive_ = on;
    stateDirty_ = true;
    auto c = engine_.config();
    if (!on && c.bufferRelaxed) {
        c.bufferRelaxed = false;
        engine_.setConfig(c);
        restartEngine();
        return;
    }
    changed();
}

namespace {
// DAWs and other apps whose users play through the interface live: they want the small buffer.
bool latencySensitive(const std::string& bundleID) {
    static const char* const prefixes[] = {"com.ableton.live", "com.cockos.reaper", "com.apple.logic10", "com.apple.garageband", "com.apple.mainstage",
                                           "com.avid.", "com.presonus.", "com.steinberg.", "com.image-line.", "com.bitwig.", "com.propellerheads.",
                                           "com.motu.", "com.native-instruments.", "com.reaper"};
    for (auto* p : prefixes)
        if (bundleID.rfind(p, 0) == 0) return true;
    return false;
}
}  // namespace

// Adaptive buffer, once a second: the small buffer is only worth its wakeups while a DAW plays. The switch is a dropout, so
// it waits for silence (nothing playing into Zero Hijack, or no signal for two ticks).
void Core::updateBuffer() {
    auto cfg = engine_.config();
    if (!bufferAdaptive_ || cfg.bufferFrames == 0 || engine_.state() != engine::State::Running) return;
    bool sensitive = false;
    for (auto& a : audioApps()) sensitive = sensitive || latencySensitive(a.bundleID);
    if (cfg.bufferRelaxed != sensitive) { bufferQuietTicks_ = 0; return; }   // already as wanted
    const uint64_t signal = engine_.health().signalCycles.load();
    const bool quiet = engine_.paused() || signal == bufferSignal_;
    bufferSignal_ = signal;
    bufferQuietTicks_ = quiet ? bufferQuietTicks_ + 1 : 0;
    if (bufferQuietTicks_ < (engine_.paused() ? 1 : 2)) return;
    bufferQuietTicks_ = 0;
    cfg.bufferRelaxed = !sensitive;
    engine_.setConfig(cfg);
    os_log(appLog(), "adaptive buffer: %{public}s", sensitive ? "small" : "relaxed");
    restartEngine();
}

void Core::setTakeDefault(bool on) {
    takeDefault_ = on;
    if (on) engine_.takeDefaultOutput(); else engine_.restoreDefaultOutput();
    stateDirty_ = true;
    changed();
}

void Core::takeDefaultNow() {
    engine_.takeDefaultOutput();
    changed();
}

void Core::setReadDelay(uint32_t frames) {
    auto cfg = engine_.config();
    cfg.readDelay = frames;
    engine_.setConfig(cfg);
    stateDirty_ = true;
    changed();
}

void Core::setMeterSettings(const MeterSettings& s) {
    meters_ = s;
    engine_.setLoudnessBlocks(int(std::lround(s.lufsWindowSeconds * 10.0)));
    stateDirty_ = true;
    changed();
}

bool Core::setMonitorEdges(const std::array<double, 4>& hz) {
    const double minRatio = std::pow(2.0, 1.0 / 3.0);
    bool ok = hz[0] >= 30.0 && hz[3] <= 18000.0;
    for (int i = 1; i < 4; ++i) ok = ok && hz[size_t(i)] >= hz[size_t(i) - 1] * minRatio;
    if (ok) {
        edges_ = hz;
        engine_.setMonitorEdges(edges_.data());
        stateDirty_ = true;
    }
    changed();   // the panel redraws with the accepted values either way
    return ok;
}

void Core::resetMonitorEdges() { setMonitorEdges({150.0, 600.0, 2500.0, 8000.0}); }

// ------------------------------------------------------------------ interface, bypass, apps

void Core::applyLanguage() {
    // ui_.language: 0 like the system; n >= 1 is the (n-1)th entry of languages(), so Spanish stays 1 and English 2 as saved.
    int count = 0;
    languages(count);
    languageIndex() = ui_.language >= 1 && ui_.language <= count ? ui_.language - 1 : systemLanguageIndex();
}

void Core::setUiPrefs(const UiPrefs& p) {
    const bool langChanged = p.language != ui_.language;
    ui_ = p;
    applyLanguage();
    stateDirty_ = true;
    (void) langChanged;   // errors are kept as codes and shown in the current language
    changed();
}

void Core::setBypass(bool on) {
    engine_.setBypass(on);
    changed();
}

// Settings of an app live under its bundle id, so a different system language (Música / Music) or a renamed app keeps
// its gain and pin. A pin made for an app that never played has only a name until it does; then it moves to the bundle id.
void Core::adoptNameKeyedPrefs() {
    for (auto& a : audioApps()) {
        if (a.bundleID.empty()) continue;
        const juce::String key = u8(a.bundleID), name = u8(a.name);
        if (key == name || appPrefs_.count(key)) continue;
        auto it = appPrefs_.find(name);
        if (it == appPrefs_.end() || it->second.bundleID.isNotEmpty()) continue;
        AppPref p = it->second;
        p.bundleID = key;
        appPrefs_.erase(it);
        appPrefs_[key] = p;
        stateDirty_ = true;
    }
}

std::vector<AppRow> Core::appRows() const {
    std::vector<AppRow> pinned, loose;
    std::map<juce::String, const platform::AudioApp*> playing;   // by key
    const auto apps = audioApps();
    for (auto& a : apps)
        if (a.viaDriver) playing[prefKey(u8(a.bundleID), u8(a.name))] = &a;
    // An app with a chain of its own stays listed like a pinned one: its plug-ins have to be reachable while it is quiet.
    std::set<juce::String> withChain;
    if (preview_) for (auto& [k, v] : demoAppSlots_) withChain.insert(k);
    else { juce::ScopedLock sl(lock_); for (auto& [k, v] : appChains_) withChain.insert(k); }
    for (auto& [key, p] : appPrefs_) {
        if (!p.pinned && !withChain.count(key)) continue;
        AppRow r;
        r.key = key;
        r.name = p.name.isNotEmpty() ? p.name : key;
        r.bundleID = p.bundleID;
        r.pinned = true;
        r.gainDb = p.gainDb;
        r.muted = p.muted;
        if (auto it = playing.find(key); it != playing.end()) {
            r.playing = r.viaDriver = true;
            r.name = u8(it->second->name);   // today's name, in today's language
            if (r.bundleID.isEmpty()) r.bundleID = u8(it->second->bundleID);
        }
        r.pinned = p.pinned;
        pinned.push_back(r);
    }
    for (auto& [key, a] : playing) {
        auto it = appPrefs_.find(key);
        if (it != appPrefs_.end() && (it->second.pinned || withChain.count(key))) continue;
        AppRow r;
        r.key = key;
        r.name = u8(a->name);
        r.bundleID = u8(a->bundleID);
        r.playing = r.viaDriver = true;
        if (it != appPrefs_.end()) { r.gainDb = it->second.gainDb; r.muted = it->second.muted; }
        loose.push_back(r);
    }
    pinned.insert(pinned.end(), loose.begin(), loose.end());
    for (auto& r : pinned) {
        r.plugins = int(appSlots(r.key).size());
    }
    return pinned;
}

std::vector<platform::AudioApp> Core::outsideApps() const {
    std::vector<platform::AudioApp> out;
    for (auto& a : audioApps())
        if (!a.viaDriver) out.push_back(a);
    return out;
}

void Core::setAppGain(const juce::String& key, float db) {
    setAppGainLive(key, db);
    stateDirty_ = true;
    changed();
}

void Core::setAppGainLive(const juce::String& key, float db) {
    appPrefs_[key].gainDb = juce::jlimit(kAppMinDb, kAppMaxDb, db);
    pushAppGains();
}

void Core::setAppMuted(const juce::String& key, bool muted) {
    appPrefs_[key].muted = muted;
    pushAppGains();
    stateDirty_ = true;
    changed();
}

void Core::setAppPinned(const juce::String& key, const juce::String& name, const juce::String& bundleID, bool pinned) {
    auto& p = appPrefs_[key];
    p.pinned = pinned;
    if (name.isNotEmpty()) p.name = name;
    if (bundleID.isNotEmpty()) p.bundleID = bundleID;
    stateDirty_ = true;
    changed();
}

void Core::pushAppGains() {
    if (preview_) return;
    std::map<juce::String, int> lanes;
    {
        juce::ScopedLock sl(lock_);
        lanes = appLanes_;
    }
    auto routeOf = [&](const juce::String& key) {
        float g = 1.f;
        if (auto it = appPrefs_.find(key); it != appPrefs_.end())
            g = it->second.muted || it->second.gainDb <= kAppMinDb ? 0.f : juce::Decibels::decibelsToGain(it->second.gainDb);
        const auto lane = lanes.find(key);
        return std::pair{g, lane == lanes.end() ? -1 : lane->second};
    };
    std::map<juce::String, engine::Engine::BundleRoute> bundles;
    for (auto& [key, p] : appPrefs_)
        if (auto [g, l] = routeOf(key); p.bundleID.isNotEmpty() && (g != 1.f || l >= 0)) bundles[p.bundleID] = {p.bundleID.toStdString(), g, l};
    std::vector<engine::Engine::AppRoute> routes;
    for (auto& a : audioApps()) {
        const auto [g, l] = routeOf(prefKey(u8(a.bundleID), u8(a.name)));
        if (g == 1.f && l < 0) continue;
        for (int pid : a.pids) routes.push_back({pid, g, l});
        if (!a.bundleID.empty()) bundles[u8(a.bundleID)] = {a.bundleID, g, l};
    }
    std::vector<engine::Engine::BundleRoute> byBundle;
    for (auto& [id, r] : bundles) byBundle.push_back(r);
    engine_.setAppRoutes(routes, byBundle);
}

std::map<juce::String, float> Core::takeAppPeaks() {
    std::map<juce::String, float> out;   // by key
    if (preview_) {
        const std::pair<const char*, float> demo[] = {{"com.spotify.client", 0.42f}, {"com.brave.Browser", 0.18f}, {"org.mozilla.firefox", 0.08f}};
        for (auto& [n, v] : demo) out[n] = v * (0.8f + 0.2f * juce::Random::getSystemRandom().nextFloat());
        return out;
    }
    // The window and the menu-bar panel both read these; a second reader within a frame gets the same values.
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now - appPeakTime_ < 25.0) return appPeakCache_;
    appPeakTime_ = now;
    std::map<int, juce::String> byPid;
    for (auto& a : audioApps())
        for (int pid : a.pids) byPid[pid] = prefKey(u8(a.bundleID), u8(a.name));
    for (auto& [pid, peak] : engine_.takeAppPeaks())
        if (auto it = byPid.find(pid); it != byPid.end()) out[it->second] = std::max(out[it->second], peak);
    appPeakCache_ = out;
    return out;
}

std::map<juce::String, AppPeak> Core::takeAppPeaksStereo() {
    std::map<juce::String, AppPeak> out;
    if (preview_) {
        // Demo levels with a slightly different left and right, so the render shows both bars.
        const std::tuple<const char*, float, float> demo[] = {{"com.spotify.client", 0.42f, 0.34f}, {"com.brave.Browser", 0.18f, 0.20f}, {"org.mozilla.firefox", 0.08f, 0.06f}};
        for (auto& [n, l, r] : demo) out[n] = {l, r};
        return out;
    }
    for (auto& [k, v] : takeAppPeaks()) out[k] = {v, v};
    return out;
}

bool Core::loadChainRelative(int delta) {
    juce::StringArray names;
    for (auto& c : chainInfos()) names.add(c.name);
    if (names.isEmpty()) return false;
    int i = names.indexOf(currentChain());
    i = delta > 0 ? (i + 1) % names.size() : (i <= 0 ? names.size() - 1 : i - 1);
    loadChain(names[i]);
    return true;
}

// Two units of one model have the same name: the second one is shown with a number, so the menu can tell them apart.
juce::String Core::displayNameOf(const engine::OutputDevice& d, const std::vector<engine::OutputDevice>& all) const {
    int sameName = 0, index = 0;
    for (auto& o : all) {
        if (o.name != d.name) continue;
        ++sameName;
        if (o.uid == d.uid) index = sameName;
    }
    juce::String n = u8(d.name);
    return sameName > 1 ? n + " (" + juce::String(index) + ")" : n;
}

std::vector<juce::String> Core::outputDevices() const {
    std::vector<juce::String> out;
    if (preview_) return {u8("USB Audio Interface"), u8("Wireless Headphones"), u8("MacBook Pro Speakers")};
    deviceCache_ = engine::Engine::outputDevices();
    for (auto& d : deviceCache_) out.push_back(displayNameOf(d, deviceCache_));
    for (auto& b : bluetoothWithoutOutput(deviceCache_)) out.push_back(u8(b.name));
    return out;
}

namespace {
// Core Audio's UID for a Bluetooth device starts with its address ("34-0E-22-C3-D3-94:output").
bool isDeviceOf(const std::string& uid, const std::string& address) {
    return !address.empty() && uid.size() > address.size() && strncasecmp(uid.c_str(), address.c_str(), address.size()) == 0;
}
}  // namespace

std::vector<platform::BluetoothAudio> Core::bluetoothWithoutOutput(const std::vector<engine::OutputDevice>& devices) const {
    if (!onboarded_) return {};   // the first use of Bluetooth asks permission: not in the middle of the first-run setup
    auto bt = platform::connectedBluetoothAudio();
    bt.erase(std::remove_if(bt.begin(), bt.end(), [&](const platform::BluetoothAudio& b) {
                 return b.name.empty() || std::any_of(devices.begin(), devices.end(), [&](auto& d) { return isDeviceOf(d.uid, b.address); });
             }), bt.end());
    return bt;
}

void Core::adoptPendingBluetooth() {
    for (auto& d : engine::Engine::outputDevices()) {
        if (!isDeviceOf(d.uid, pendingBluetooth_.address)) continue;
        os_log(appLog(), "%{public}s is up over Bluetooth", d.uid.c_str());
        pendingBluetooth_ = {};
        setOutputUID(d.uid);
        changed();
        return;
    }
    if (--pendingBluetooth_.ticks <= 0) {
        os_log(appLog(), "%{public}s did not bring up an output device", pendingBluetooth_.address.c_str());
        pendingBluetooth_ = {};
    }
}

std::string Core::uidForDisplayName(const juce::String& name) const {
    const auto all = engine::Engine::outputDevices();
    for (auto& d : all)
        if (displayNameOf(d, all) == name) return d.uid;
    return {};
}

juce::String Core::preferredDevice() const {
    if (preview_) return u8("USB Audio Interface");
    if (preferredUID_.isEmpty()) return {};
    if (auto d = engine::Engine::deviceForUID(preferredUID_.toStdString())) return u8(d.name);
    return preferredName_;   // away: the name it had when it was last seen
}

// Remembers the names of the chosen and fallback devices while they are present, for showing them while they are away.
void Core::refreshDeviceNames() {
    if (auto d = engine::Engine::deviceForUID(preferredUID_.toStdString())) { if (u8(d.name) != preferredName_) { preferredName_ = u8(d.name); stateDirty_ = true; } }
    if (auto d = engine::Engine::deviceForUID(fallbackUID_.toStdString())) { if (u8(d.name) != fallbackName_) { fallbackName_ = u8(d.name); stateDirty_ = true; } }
}

// Points the engine at the chosen device; at the fallback while that one is away; and, when neither is there, at whatever
// the system plays through (never Zero Hijack itself), so an unplugged interface does not mean silence.
void Core::pickDevice() {
    auto cfg = engine_.config();
    // First run, or a state saved by an older version whose device was not on this Mac when it was migrated.
    if (preferredUID_.isEmpty() && preferredName_.isNotEmpty()) preferredUID_ = u8(engine::Engine::uidForName(preferredName_.toStdString()));
    if (preferredUID_.isEmpty() && onboarded_ == false) {
        const auto def = engine::Engine::systemDefaultOutput();
        const auto pre = def ? def : engine::Engine::fallbackOutput();
        if (pre) { preferredUID_ = u8(pre.uid); preferredName_ = u8(pre.name); }
    }
    refreshDeviceNames();
    std::string want = preferredUID_.toStdString();
    if (!engine::Engine::deviceAvailable(want) && fallbackUID_.isNotEmpty() && engine::Engine::deviceAvailable(fallbackUID_.toStdString()))
        want = fallbackUID_.toStdString();
    if (!engine::Engine::deviceAvailable(want)) {
        const auto def = engine::Engine::systemDefaultOutput();
        const auto any = def ? def : engine::Engine::fallbackOutput();
        if (any) want = any.uid;
    }
    if (cfg.deviceUID == want) return;
    cfg.deviceUID = want;
    // Another device may have fewer outputs: the pairs that do not exist fall back to the first ones (the engine checks).
    engine_.setConfig(cfg);
}

juce::String Core::activeOutputUID() const { return preview_ ? juce::String("demo") : u8(engine_.config().deviceUID); }

void Core::syncListening() {
    const juce::String here = activeOutputUID();
    if (here.isEmpty() || here == listeningUID_) return;
    if (listeningUID_.isEmpty()) { listeningUID_ = here; return; }
    ++loadToken_;   // a chain still loading belongs to the device that is leaving
    auto cfg = engine_.config();
    Listening next;
    {
        juce::ScopedLock sl(lock_);
        for (auto& slot : chain_->slots) editors_.erase(slot->id);
        chainCache_.erase(chainName_);   // its instances go with the device: never in two chains at once
        listenings_[listeningUID_] = {chain_->slots, mainName_, chainName_, chainModified_, mainMuted_, mainBypass_, mainGainDb_, mainFromSystemDb_, cfg.mainOut};
        if (auto it = listenings_.find(here); it != listenings_.end()) { next = std::move(it->second); listenings_.erase(it); }
        mainName_ = next.name;
        chainName_ = next.chainName;
        chainModified_ = next.chainModified;
        mainMuted_ = next.muted;
        mainBypass_ = next.bypass;
        mainGainDb_ = next.gainDb;
        mainFromSystemDb_ = next.fromSystemDb;
        listeningUID_ = here;
    }
    os_log(appLog(), "listening strip now on %{public}s", here.toRawUTF8());
    // The engine skips a strip on the pair the listening strip plays: take the first pair no strip on this device uses.
    std::set<int> taken;
    {
        juce::ScopedLock sl(lock_);
        for (auto& o : outputs_) if (o.deviceUID == here) taken.insert(o.pair);
    }
    int pair = next.pair;
    if (taken.count(pair)) {
        const int channels = int(engine::Engine::deviceForUID(here.toStdString()).channels);   // a pair is its first channel: 0, 2, 4…
        for (int p = 0; p + 1 < channels; p += 2)
            if (!taken.count(p)) { pair = p; break; }
    }
    cfg.mainOut = pair;
    engine_.setConfig(cfg);
    rebuildChainFrom(std::move(next.slots));
}

Core::DeviceView Core::mainDevice(Dir d) const {
    if (preview_) return {"demo", "USB Audio Interface", d == Dir::Output ? 14u : 4u, true};
    const juce::String uid = d == Dir::Output ? activeOutputUID() : mainInputUID_;
    if (uid.isEmpty()) return {};
    const auto dev = engine::Engine::deviceForUID(uid.toStdString());
    if (d == Dir::Output) return {uid, u8(dev ? dev.name : engine_.deviceInfo().name), dev.channels, bool(dev)};
    for (auto& i : engine::Engine::inputDevices())
        if (u8(i.uid) == uid) return {uid, u8(i.name), i.channels, true};
    auto it = deviceNames_.find(uid);
    return {uid, it == deviceNames_.end() ? uid : it->second, 0, false};
}

std::vector<Core::DeviceView> Core::secondaryDevices(Dir d) const {
    std::vector<DeviceView> v;
    const auto present = availableDevices(d);
    const juce::String main = mainDevice(d).uid;
    for (auto& uid : d == Dir::Output ? secondaryOutputs_ : secondaryInputs_) {
        if (uid == main) continue;   // still listed: it plays as a secondary again once another device is the main one
        auto it = std::find_if(present.begin(), present.end(), [&](auto& p) { return p.uid == uid; });
        if (it != present.end()) { v.push_back(*it); continue; }
        auto n = deviceNames_.find(uid);
        v.push_back({uid, n == deviceNames_.end() ? uid : n->second, 0, false});
    }
    return v;
}

std::vector<Core::DeviceView> Core::availableDevices(Dir d) const {
    if (preview_) {
        if (d == Dir::Input) return {{"demo", "USB Audio Interface", 4, true}};
        return {{"demo", "USB Audio Interface", 14, true}, {"demo-hp", "Wireless Headphones", 2, true}, {"demo-mac", "MacBook Pro Speakers", 2, true}};
    }
    std::vector<DeviceView> v;
    for (auto& dev : d == Dir::Output ? engine::Engine::outputDevices() : engine::Engine::inputDevices())
        v.push_back({u8(dev.uid), u8(dev.name), dev.channels, true});
    return v;
}

bool Core::devicePlays(Dir d, const juce::String& uid) const { return d == Dir::Output ? outputPlays(uid) : inputPlays(uid); }

void Core::setMainInput(const juce::String& uid) {
    if (uid == mainInputUID_) return;
    for (auto& dev : availableDevices(Dir::Input)) if (dev.uid == uid) deviceNames_[uid] = dev.name;
    mainInputUID_ = uid;
    secondaryInputs_.removeString(uid);
    markDirty();
    reopenOutputSides();
}

void Core::setSecondary(Dir d, const juce::String& uid, bool on) {
    auto& list = d == Dir::Output ? secondaryOutputs_ : secondaryInputs_;
    if (uid.isEmpty() || list.contains(uid) == on) return;
    if (on) {
        list.add(uid);
        for (auto& dev : availableDevices(d)) if (dev.uid == uid) deviceNames_[uid] = dev.name;
    } else {
        list.removeString(uid);
    }
    markDirty();
    reopenOutputSides();
}

std::set<int> Core::usedPairs(const juce::String& uid) const {
    std::set<int> used;
    juce::ScopedLock sl(lock_);
    for (auto& o : outputs_) if (o.deviceUID == uid) used.insert(o.pair);
    if (uid == activeOutputUID()) used.insert(engine_.config().mainOut);
    else if (auto it = listenings_.find(uid); it != listenings_.end()) used.insert(it->second.pair);
    return used;
}

bool Core::inputPresent(const juce::String& uid) const {
    if (preview_) return true;
    for (auto& d : engine::Engine::inputDevices()) if (u8(d.uid) == uid) return true;
    return false;
}

juce::StringArray Core::rolePlayers() const {
    juce::StringArray v;
    if (mainInputUID_.isNotEmpty()) v.add(mainInputUID_);
    v.addArray(secondaryInputs_);
    v.addArray(secondaryOutputs_);
    return v;
}

bool Core::mainOutputAway() const { return !preview_ && preferredUID_.isNotEmpty() && preferredUID_ != activeOutputUID(); }

int Core::outputStripCount(const juce::String& uid) const {
    juce::ScopedLock sl(lock_);
    return int(std::count_if(outputs_.begin(), outputs_.end(), [&](auto& o) { return o.deviceUID == uid; }));
}

std::vector<Core::DeviceView> Core::absentOutputs() const {
    std::vector<DeviceView> v;
    const juce::String main = mainDevice(Dir::Output).uid;
    juce::ScopedLock sl(lock_);
    for (auto& o : outputs_) {
        const auto& uid = o.deviceUID;
        if (uid == main || secondaryOutputs_.contains(uid) || engine::Engine::deviceForUID(uid.toStdString())) continue;
        if (std::any_of(v.begin(), v.end(), [&](auto& d) { return d.uid == uid; })) continue;
        auto n = deviceNames_.find(uid);
        v.push_back({uid, n == deviceNames_.end() ? uid : n->second, 0, false});
    }
    return v;
}

juce::String Core::analyzerDevice() const {
    const auto uid = engine_.config().analyzerDeviceUID;
    if (uid.empty()) return {};
    if (auto d = engine::Engine::deviceForUID(uid)) return displayNameOf(d, engine::Engine::outputDevices());
    return analyzerName_;
}

void Core::setAnalyzerDevice(const juce::String& displayName) {
    auto cfg = engine_.config();
    const std::string uid = displayName.isEmpty() ? std::string() : uidForDisplayName(displayName);   // "" = follow the listening device
    if (cfg.analyzerDeviceUID == uid) return;
    cfg.analyzerDeviceUID = uid;
    analyzerName_ = displayName;
    // Keep the pair if the new device has it; otherwise the first one (a different device can use outputs 1/2).
    const uint32_t ch = engine::Engine::outputChannels(uid.empty() ? cfg.deviceUID : uid);
    if (ch > 0 && uint32_t(cfg.analyzerOut) + 2 > ch) cfg.analyzerOut = 0;
    if (uid.empty() && cfg.analyzerOut == cfg.mainOut) cfg.analyzerOut = cfg.mainOut == 0 ? 2 : 0;
    engine_.setConfig(cfg);
    stateDirty_ = true;
    changed();
}

uint32_t Core::outputChannels(const juce::String& displayName) const {
    if (preview_) return displayName.containsIgnoreCase("Interface") ? 14 : 2;
    return engine::Engine::outputChannels(uidForDisplayName(displayName));
}

std::vector<double> Core::sampleRates() const {
    if (preview_) return {44100, 48000, 88200, 96000, 176400, 192000};
    return engine::Engine::sampleRates(engine_.config().deviceUID);
}

std::vector<uint32_t> Core::bufferSizes() const {
    if (preview_ || bufferSetByDevice()) return {};
    return engine::Engine::bufferSizes(engine_.config().deviceUID);
}

bool Core::bufferSetByDevice() const {
    return !preview_ && engine::Engine::choosesOwnBuffer(engine_.deviceInfo().transport);
}

void Core::setSampleRate(double rate) {
    if (preview_ || rate == deviceInfo().sampleRate) return;
    engine::Engine::setSampleRate(engine_.config().deviceUID, rate);   // the rate listener restarts the engine
}

void Core::setOutputDevice(const juce::String& displayName) {
    if (displayName.isEmpty()) return;
    if (preview_) { stateDirty_ = true; changed(); return; }
    const std::string uid = uidForDisplayName(displayName);
    if (!uid.empty()) { setOutputUID(uid); return; }
    // Headphones without an output device yet: macOS makes one once their audio connection is up.
    for (auto& b : bluetoothWithoutOutput(engine::Engine::outputDevices())) {
        if (u8(b.name) != displayName) continue;
        os_log(appLog(), "connecting %{public}s over Bluetooth", b.address.c_str());
        pendingBluetooth_ = {b.address, 15};
        platform::connectBluetoothAudio(b.address);
        return;
    }
}

void Core::setOutputUID(const std::string& uid) {
    if (uid.empty()) return;
    if (u8(uid) == preferredUID_) {
        // Already the chosen device, but audio may still be on the fallback: headphones that reconnect become the system
        // output before their output streams exist. Go to them once they are usable, and meanwhile keep the system output
        // on Zero Hijack (the timer comes back to this when they are).
        if (engine_.config().deviceUID == uid) return;
        if (engine::Engine::deviceAvailable(uid)) restartEngine();
        else if (takeDefault_ && onboarded_) engine_.takeDefaultOutput();
        return;
    }
    // What was playing until now is where audio goes back to if the new device goes away.
    const std::string current = engine_.config().deviceUID;
    if (!current.empty() && current != uid) { fallbackUID_ = u8(current); fallbackName_ = u8(engine_.deviceInfo().name); }
    preferredUID_ = u8(uid);
    if (auto d = engine::Engine::deviceForUID(uid)) preferredName_ = u8(d.name);
    auto cfg = engine_.config();
    // The copy stays where it was going: pin it to the device it was using before listening moves away.
    if (cfg.analyzerDeviceUID.empty()) { cfg.analyzerDeviceUID = current; analyzerName_ = u8(engine_.deviceInfo().name); }
    // Only when copy and listening end up on the same device can their pairs clash.
    if (cfg.analyzerDeviceUID == uid && cfg.analyzerOut == cfg.mainOut) cfg.analyzerOut = 2;
    engine_.setConfig(cfg);
    stateDirty_ = true;
    restartEngine();
    saveState();
}

std::vector<platform::AudioApp> Core::audioApps() const {
    if (preview_) return demoApps_;
    std::lock_guard<std::mutex> g(appsMutex_);
    return apps_;
}

std::vector<std::string> Core::conflicts() const {
    std::lock_guard<std::mutex> g(appsMutex_);
    return conflicts_;
}

juce::String Core::statusLine() const {
    using engine::State;
    auto info = deviceInfo();
    if (preview_ || engine_.state() == State::Running) {
        return u8(info.name);
    }
    switch (engine_.state()) {
    case State::NoDriver: return tr("the_zero_hijack_driver_isn_186a");
    case State::DriverBusy: return tr("another_user_is_using_zero_b793");
    case State::NoDevice: return tr("audio_interface_disconnected_f8fd");
    default: return tr("stopped_c2df");
    }
}

// ------------------------------------------------------------------ persistence

juce::StringArray Core::sceneNames() const {
    juce::StringArray names;
    for (auto& f : scenesDir().findChildFiles(juce::File::findFiles, false, "*.json")) names.add(f.getFileNameWithoutExtension());
    names.sortNatural();
    return names;
}

bool Core::saveScene(const juce::String& name) {
    const auto safe = juce::File::createLegalFileName(name.trim());
    if (safe.isEmpty()) return false;
    juce::DynamicObject::Ptr root = new juce::DynamicObject();
    root->setProperty("scene", 1);
    writeEndpoints(*root);
    scenesDir().createDirectory();
    if (!scenesDir().getChildFile(safe + ".json").replaceWithText(juce::JSON::toString(juce::var(root.get())))) return false;
    currentScene_ = safe;
    markDirty();
    changed();
    return true;
}

bool Core::renameScene(const juce::String& from, const juce::String& to) {
    const auto safeTo = juce::File::createLegalFileName(to.trim());
    const auto src = scenesDir().getChildFile(juce::File::createLegalFileName(from) + ".json");
    const auto dst = scenesDir().getChildFile(safeTo + ".json");
    if (safeTo.isEmpty() || !src.existsAsFile() || (dst.existsAsFile() && dst != src)) return false;
    if (dst != src && !src.moveFileTo(dst)) return false;
    if (currentScene_ == from) currentScene_ = safeTo;
    markDirty();
    changed();
    return true;
}

bool Core::recallScene(const juce::String& name) {
    auto parsed = juce::JSON::parse(scenesDir().getChildFile(juce::File::createLegalFileName(name) + ".json"));
    auto* o = parsed.getDynamicObject();
    if (!o) return false;
    ++loadToken_;       // a chain still loading must not land on top of the scene
    endpointLoadTokens_.clear();
    editors_.clear();   // their plug-ins are about to go
    // The strip playing now survives a scene that has none for this device.
    const juce::String liveUID = listeningUID_;
    Listening live;
    {
        juce::ScopedLock sl(lock_);
        live = {chain_->slots, mainName_, chainName_, chainModified_, mainMuted_, mainBypass_, mainGainDb_, mainFromSystemDb_, engine_.config().mainOut};
        appChains_.clear();
        appLanes_.clear();
        outputs_.clear();
        inputs_.clear();
        listenings_.clear();
    }
    pending_.clear();
    readEndpoints(*o);
    {
        juce::ScopedLock sl(lock_);
        for (auto& s : pending_) s.id = nextId_++;   // fresh ids: the scene's may clash with ones still in use
    }
    rebuildChainFrom({});
    if (liveUID.isNotEmpty() && liveUID != listeningUID_) {
        juce::ScopedLock sl(lock_);
        listenings_.emplace(liveUID, std::move(live));   // keeps the scene's own strip for that device when it has one
    }
    syncListening();   // a scene saved while another device was the main one
    pushAppGains();
    reopenOutputSides();
    instantiateSaved();
    currentScene_ = juce::File::createLegalFileName(name);
    markDirty();
    changed();
    return true;
}

void Core::deleteScene(const juce::String& name) {
    scenesDir().getChildFile(juce::File::createLegalFileName(name) + ".json").deleteFile();
    if (currentScene_ == juce::File::createLegalFileName(name)) currentScene_ = {};
    markDirty();
    changed();
}

// The endpoints and every chain, with the plug-ins' state: what state.json and a scene hold.
void Core::writeEndpoints(juce::DynamicObject& root) {
    juce::Array<juce::var> slotsVar;
    {
        juce::ScopedLock sl(lock_);
        for (auto& s : chain_->slots) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("id", s->id);
            o->setProperty("active", s->wantActive.load());
            if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
            if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
            if (s->plugin || s->restoreState.getSize() > 0) {
                juce::MemoryBlock state = s->restoreState;
                if (s->plugin) { state.reset(); s->plugin->getStateInformation(state); }
                o->setProperty("state", state.toBase64Encoding());
            }
            slotsVar.add(juce::var(o.get()));
        }
        for (auto& [key, list] : appChains_)
            for (auto& s : list) {
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty("id", s->id);
                o->setProperty("app", key);
                o->setProperty("active", s->wantActive.load());
                if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
                if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
                if (s->plugin || s->restoreState.getSize() > 0) {
                    juce::MemoryBlock state = s->restoreState;
                    if (s->plugin) { state.reset(); s->plugin->getStateInformation(state); }
                    o->setProperty("state", state.toBase64Encoding());
                }
                slotsVar.add(juce::var(o.get()));
            }
        for (auto& out : outputs_)
            for (auto& s : out.slots) {
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty("id", s->id);
                o->setProperty("app", outputOwner(out.name));
                o->setProperty("active", s->wantActive.load());
                if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
                if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
                if (s->plugin || s->restoreState.getSize() > 0) {
                    juce::MemoryBlock state = s->restoreState;
                    if (s->plugin) { state.reset(); s->plugin->getStateInformation(state); }
                    o->setProperty("state", state.toBase64Encoding());
                }
                slotsVar.add(juce::var(o.get()));
            }
        for (auto& in : inputs_)
            for (auto& s : in.slots) {
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty("id", s->id);
                o->setProperty("app", inputOwner(in.name));
                o->setProperty("active", s->wantActive.load());
                if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
                if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
                if (s->plugin || s->restoreState.getSize() > 0) {
                    juce::MemoryBlock state = s->restoreState;
                    if (s->plugin) { state.reset(); s->plugin->getStateInformation(state); }
                    o->setProperty("state", state.toBase64Encoding());
                }
                slotsVar.add(juce::var(o.get()));
            }
        for (auto& [uid, l] : listenings_)
            for (auto& s : l.slots) {
                juce::DynamicObject::Ptr o = new juce::DynamicObject();
                o->setProperty("id", s->id);
                o->setProperty("app", listeningOwner(uid));
                o->setProperty("active", s->wantActive.load());
                if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
                if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
                if (s->plugin || s->restoreState.getSize() > 0) {
                    juce::MemoryBlock state = s->restoreState;
                    if (s->plugin) { state.reset(); s->plugin->getStateInformation(state); }
                    o->setProperty("state", state.toBase64Encoding());
                }
                slotsVar.add(juce::var(o.get()));
            }
        for (auto& s : system_.slots) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("id", s->id);
            o->setProperty("app", juce::String(kSystemOwner));
            o->setProperty("active", s->wantActive.load());
            if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
            if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
            if (s->plugin || s->restoreState.getSize() > 0) {
                juce::MemoryBlock state = s->restoreState;
                if (s->plugin) { state.reset(); s->plugin->getStateInformation(state); }
                o->setProperty("state", state.toBase64Encoding());
            }
            slotsVar.add(juce::var(o.get()));
        }
        // Slots that have not finished loading yet must survive a quit.
        for (auto& p : pending_) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("id", p.id);
            if (p.appKey.isNotEmpty()) o->setProperty("app", p.appKey);
            o->setProperty("active", p.active);
            if (p.alias.isNotEmpty()) o->setProperty("alias", p.alias);
            o->setProperty("description", p.descriptionXml);
            o->setProperty("state", p.state.toBase64Encoding());
            slotsVar.add(juce::var(o.get()));
        }
    }
    root.setProperty("slots", slotsVar);
    {
        juce::Array<juce::var> outs;
        juce::ScopedLock sl(lock_);
        for (auto& out : outputs_) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("name", out.name);
            o->setProperty("pair", out.pair);
            o->setProperty("gainDb", out.gainDb);
            o->setProperty("muted", out.muted);
            if (out.fromSystemDb != 0.f) o->setProperty("fromSystemDb", out.fromSystemDb);
            o->setProperty("device", out.deviceUID);
            if (out.chainName.isNotEmpty()) { o->setProperty("chain", out.chainName); if (out.chainModified) o->setProperty("chainModified", true); }
            outs.add(juce::var(o.get()));
        }
        root.setProperty("outputs", outs);
        juce::Array<juce::var> ins;
        for (auto& in : inputs_) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("name", in.name);
            o->setProperty("device", in.deviceUID);
            o->setProperty("channel", in.channel);
            o->setProperty("gainDb", in.gainDb);
            o->setProperty("muted", in.muted);
            o->setProperty("toMix", in.toMix);
            o->setProperty("toMic", in.toMic);
            o->setProperty("mono", in.mono);
            if (in.chainName.isNotEmpty()) { o->setProperty("chain", in.chainName); if (in.chainModified) o->setProperty("chainModified", true); }
            juce::Array<juce::var> sends;
            for (auto& [dest, s] : in.sends)
                if (s.custom) {
                    juce::DynamicObject::Ptr e = new juce::DynamicObject();
                    e->setProperty("to", dest);
                    e->setProperty("on", s.on);
                    e->setProperty("db", s.db);
                    sends.add(juce::var(e.get()));
                }
            if (!sends.isEmpty()) o->setProperty("sends", sends);
            ins.add(juce::var(o.get()));
        }
        root.setProperty("inputs", ins);
        if (mainFromSystemDb_ != 0.f) root.setProperty("mainFromSystemDb", mainFromSystemDb_);
        if (mainName_.isNotEmpty()) root.setProperty("mainName", mainName_);
        if (system_.chainName.isNotEmpty()) { root.setProperty("systemChain", system_.chainName); if (system_.chainModified) root.setProperty("systemChainModified", true); }
        if (chainName_.isNotEmpty()) { root.setProperty("chainName", chainName_); if (chainModified_) root.setProperty("chainModified", true); }
        if (mainGainDb_ != 0.f) root.setProperty("mainGainDb", mainGainDb_);
        if (mainMuted_) root.setProperty("mainMuted", true);
        root.setProperty("outputDevices", juce::var(juce::Array<juce::var>(secondaryOutputs_.begin(), secondaryOutputs_.size())));
        root.setProperty("inputDevice", mainInputUID_);
        root.setProperty("inputDevices", juce::var(juce::Array<juce::var>(secondaryInputs_.begin(), secondaryInputs_.size())));
        root.setProperty("listeningDevice", listeningUID_);
        root.setProperty("listeningPair", engine_.config().mainOut);
        juce::Array<juce::var> listenings;
        for (auto& [uid, l] : listenings_) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("device", uid);
            o->setProperty("pair", l.pair);
            if (l.name.isNotEmpty()) o->setProperty("name", l.name);
            if (l.chainName.isNotEmpty()) { o->setProperty("chain", l.chainName); if (l.chainModified) o->setProperty("chainModified", true); }
            if (l.gainDb != 0.f) o->setProperty("gainDb", l.gainDb);
            if (l.fromSystemDb != 0.f) o->setProperty("fromSystemDb", l.fromSystemDb);
            if (l.muted) o->setProperty("muted", true);
            if (l.bypass) o->setProperty("bypass", true);
            listenings.add(juce::var(o.get()));
        }
        if (!listenings.isEmpty()) root.setProperty("listenings", listenings);
        if (volumeKeysTarget_.isNotEmpty()) root.setProperty("keysTarget", volumeKeysTarget_);
        if (!volumeKeysRetired_ && legacyKeysTarget_.isNotEmpty()) root.setProperty("volumeKeys", legacyKeysTarget_);   // not moved yet
        if (volumeKeysRetired_) root.setProperty("volumeKeysRetired", true);
    }
}

void Core::saveState() {
    stateDirty_ = false;
    juce::DynamicObject::Ptr root = new juce::DynamicObject();
    auto cfg = engine_.config();
    root->setProperty("schema", kStateSchema);
    root->setProperty("onboarded", onboarded_);
    root->setProperty("deviceUID", preferredUID_);
    root->setProperty("deviceName", preferredName_);
    root->setProperty("fallbackUID", fallbackUID_);
    root->setProperty("fallbackName", fallbackName_);
    {
        juce::DynamicObject::Ptr n = new juce::DynamicObject();
        for (auto& [uid, name] : deviceNames_) n->setProperty(uid, name);
        root->setProperty("deviceNames", juce::var(n.get()));
    }
    {
        juce::DynamicObject::Ptr l = new juce::DynamicObject();
        for (auto& [dev, frames] : learntSafety_) l->setProperty(dev, frames);
        root->setProperty("learntSafety", juce::var(l.get()));
    }
    root->setProperty("mainOut", cfg.mainOut);
    root->setProperty("analyzerEnabled", false);
    root->setProperty("analyzerOut", cfg.analyzerOut);
    root->setProperty("analyzerDeviceUID", u8(cfg.analyzerDeviceUID));
    root->setProperty("analyzerDeviceName", analyzerName_);
    root->setProperty("bufferFrames", int(cfg.bufferFrames));
    root->setProperty("bufferAdaptive", bufferAdaptive_);
    root->setProperty("takeDefault", takeDefault_);
    root->setProperty("followSystemOutput", followSystemOutput_);
    root->setProperty("updateCheck", autoUpdateCheck_);
    root->setProperty("lastUpdateCheck", juce::String(lastUpdateCheck_));
    root->setProperty("readDelay", int(cfg.readDelay));
    root->setProperty("meterHold", meters_.holdSeconds);
    root->setProperty("meterDiffWindow", meters_.diffWindowSeconds);
    root->setProperty("meterRange", meters_.rangeDb);
    root->setProperty("meterTop", meters_.topDb);
    {
        juce::Array<juce::var> e;
        for (double v : edges_) e.add(v);
        root->setProperty("monitorEdges", e);
    }
    root->setProperty("nextId", nextId_);
    root->setProperty("chainName", currentChain());
    root->setProperty("chainModified", chainModified());
    root->setProperty("favoritePlugins", favorites_.joinIntoString("\n"));
    root->setProperty("recentPlugins", recents_.joinIntoString("\n"));
    {
        juce::DynamicObject::Ptr u = new juce::DynamicObject();
        u->setProperty("language", ui_.language);
        const std::pair<const char*, bool> flags[] = {
            {"latencyBreakdown", ui_.latencyBreakdown}, {"samples", ui_.samples}, {"delta", ui_.delta}, {"lufs", ui_.lufs},
            {"outsideRows", ui_.outsideRows}, {"appLevel", ui_.appLevel}, {"driverHealth", ui_.driverHealth},
            {"rawCopyInChain", ui_.rawCopyInChain}, {"crossovers", ui_.crossovers}, {"formatMaker", ui_.formatMaker}, {"trayFull", ui_.trayFull}, {"trayMeter", ui_.trayMeter}, {"trayLatency", ui_.trayLatency}};
        for (auto& [k, v] : flags) u->setProperty(k, v);
        if (ui_.stripWidth > 0) u->setProperty("stripWidth", ui_.stripWidth);
        if (ui_.faderHeight > 0) u->setProperty("faderHeight", ui_.faderHeight);
        if (!ui_.stripWidths.empty()) {
            juce::DynamicObject::Ptr sw = new juce::DynamicObject();
            for (auto& [k, v] : ui_.stripWidths) sw->setProperty(juce::Identifier(k), v);
            u->setProperty("stripWidths", juce::var(sw.get()));
        }
        root->setProperty("ui", juce::var(u.get()));
    }
    {
        juce::Array<juce::var> apps;
        for (auto& [key, p] : appPrefs_) {
            if (!p.pinned && p.gainDb == 0.f && !p.muted && !appChains_.count(key)) continue;
            juce::DynamicObject::Ptr a = new juce::DynamicObject();
            a->setProperty("name", p.name);
            a->setProperty("bundleID", p.bundleID);
            a->setProperty("pinned", p.pinned);
            a->setProperty("gainDb", p.gainDb);
            a->setProperty("muted", p.muted);
            apps.add(juce::var(a.get()));
        }
        root->setProperty("apps", apps);
    }

    writeEndpoints(*root);
    if (currentScene_.isNotEmpty()) root->setProperty("currentScene", currentScene_);

    dataDir().createDirectory();
    auto file = dataDir().getChildFile("state.json");
    auto tmp = dataDir().getChildFile("state.json.tmp");
    if (tmp.replaceWithText(juce::JSON::toString(juce::var(root.get())))) tmp.moveFileTo(file);
}

void Core::loadState() {
    auto file = dataDir().getChildFile("state.json");
    auto parsed = juce::JSON::parse(file);
    auto* o = parsed.getDynamicObject();
    if (!o) {
        // No state at all: the first run on this Mac. Nothing touches the system's sound output until the user says so.
        onboarded_ = false;
        engine::Config cfg;
        engine_.setConfig(cfg);
        return;
    }

    // A state from an older version is migrated to the current schema, keeping a copy of the file as it was.
    const bool legacy = !o->hasProperty("schema") || int(o->getProperty("schema")) < kStateSchema;
    if (legacy) {
        auto backup = dataDir().getChildFile("state.pre-schema" + juce::String(o->hasProperty("schema") ? int(o->getProperty("schema")) : 0) + ".json");
        if (!backup.existsAsFile()) file.copyFileTo(backup);
        MigrationEnv env;
        env.uidForName = [](const std::string& name) { return engine::Engine::uidForName(name); };
        migrateState(*o, env);
        stateDirty_ = true;
    }

    engine::Config cfg;
    onboarded_ = !o->hasProperty("onboarded") || bool(o->getProperty("onboarded"));
    preferredUID_ = o->getProperty("deviceUID").toString();
    preferredName_ = o->getProperty("deviceName").toString();
    fallbackUID_ = o->getProperty("fallbackUID").toString();
    fallbackName_ = o->getProperty("fallbackName").toString();
    if (auto* n = o->getProperty("deviceNames").getDynamicObject())
        for (auto& p : n->getProperties()) deviceNames_[p.name.toString()] = p.value.toString();
    cfg.deviceUID = preferredUID_.toStdString();
    if (auto* l = o->getProperty("learntSafety").getDynamicObject())
        for (auto& p : l->getProperties()) learntSafety_[p.name.toString()] = int(p.value);
    cfg.mainOut = int(o->getProperty("mainOut"));
    if (o->hasProperty("analyzerOut")) cfg.analyzerOut = int(o->getProperty("analyzerOut"));
    cfg.analyzerEnabled = false;
    cfg.analyzerDeviceUID = o->getProperty("analyzerDeviceUID").toString().toStdString();
    analyzerName_ = o->getProperty("analyzerDeviceName").toString();
    bufferAdaptive_ = o->hasProperty("bufferAdaptive") && bool(o->getProperty("bufferAdaptive"));
    if (o->hasProperty("bufferFrames")) cfg.bufferFrames = uint32_t(std::max(0, int(o->getProperty("bufferFrames"))));
    if (o->hasProperty("readDelay")) cfg.readDelay = uint32_t(std::max(0, int(o->getProperty("readDelay"))));
    engine_.setConfig(cfg);
    if (o->hasProperty("meterHold")) meters_.holdSeconds = double(o->getProperty("meterHold"));
    if (o->hasProperty("meterDiffWindow")) meters_.diffWindowSeconds = double(o->getProperty("meterDiffWindow"));
    if (o->hasProperty("meterRange")) meters_.rangeDb = int(o->getProperty("meterRange"));
    if (o->hasProperty("meterTop")) meters_.topDb = juce::jlimit(0, 24, int(o->getProperty("meterTop")));
    if (o->hasProperty("meterLufsWindow")) meters_.lufsWindowSeconds = double(o->getProperty("meterLufsWindow"));
    engine_.setLoudnessBlocks(int(std::lround(meters_.lufsWindowSeconds * 10.0)));
    if (auto* arr = o->getProperty("monitorEdges").getArray(); arr && arr->size() == 4)
        setMonitorEdges({double((*arr)[0]), double((*arr)[1]), double((*arr)[2]), double((*arr)[3])});
    if (o->hasProperty("takeDefault")) takeDefault_ = bool(o->getProperty("takeDefault"));
    if (o->hasProperty("followSystemOutput")) followSystemOutput_ = bool(o->getProperty("followSystemOutput"));
    if (o->hasProperty("updateCheck")) autoUpdateCheck_ = bool(o->getProperty("updateCheck"));
    lastUpdateCheck_ = o->getProperty("lastUpdateCheck").toString().getLargeIntValue();
    nextId_ = std::max(1, int(o->getProperty("nextId")));
    chainName_ = o->getProperty("chainName").toString();
    chainModified_ = bool(o->getProperty("chainModified"));
    if (chainName_.isNotEmpty() && !chainFile(chainName_).existsAsFile()) chainName_ = {};
    volumeKeysRetired_ = o->hasProperty("volumeKeysRetired") && bool(o->getProperty("volumeKeysRetired"));   // before readEndpoints reads the keys target
    favorites_ = juce::StringArray::fromLines(o->getProperty("favoritePlugins").toString());
    favorites_.removeEmptyStrings();
    recents_ = juce::StringArray::fromLines(o->getProperty("recentPlugins").toString());
    recents_.removeEmptyStrings();
    if (auto* u = o->getProperty("ui").getDynamicObject()) {
        ui_.language = int(u->getProperty("language"));
        auto flag = [&](const char* k, bool& v) { if (u->hasProperty(k)) v = bool(u->getProperty(k)); };
        flag("latencyBreakdown", ui_.latencyBreakdown); flag("samples", ui_.samples); flag("delta", ui_.delta); flag("lufs", ui_.lufs);
        flag("outsideRows", ui_.outsideRows); flag("appLevel", ui_.appLevel); flag("driverHealth", ui_.driverHealth);
        flag("rawCopyInChain", ui_.rawCopyInChain); flag("crossovers", ui_.crossovers); flag("formatMaker", ui_.formatMaker); flag("trayFull", ui_.trayFull); flag("trayMeter", ui_.trayMeter); flag("trayLatency", ui_.trayLatency);
        if (u->hasProperty("stripWidth")) ui_.stripWidth = juce::jlimit(0, 400, int(u->getProperty("stripWidth")));
        if (u->hasProperty("faderHeight")) ui_.faderHeight = juce::jlimit(0, 2000, int(u->getProperty("faderHeight")));
        ui_.stripWidths.clear();
        if (auto* sw = u->getProperty("stripWidths").getDynamicObject())
            for (auto& nv : sw->getProperties()) ui_.stripWidths[nv.name.toString()] = juce::jlimit(64, 400, int(nv.value));
    }
    applyLanguage();
    if (auto* arr = o->getProperty("apps").getArray())
        for (auto& a : *arr) {
            const juce::String name = a["name"].toString(), bundle = a["bundleID"].toString();
            const juce::String key = prefKey(bundle, name);
            if (key.isEmpty()) continue;
            appPrefs_[key] = {bundle, name, bool(a["pinned"]), juce::jlimit(kAppMinDb, kAppMaxDb, float(double(a["gainDb"]))), bool(a["muted"])};
        }

    readEndpoints(*o);
    currentScene_ = o->getProperty("currentScene").toString();
}

// Endpoint settings and the plug-ins to load (pending_), from state.json or a scene. instantiateSaved() loads them.
void Core::readEndpoints(const juce::DynamicObject& o) {
    outputs_.clear();
    // A strip with no device was on the main one (older states and scenes); the main strip's fields belong to that device.
    const juce::String savedListening = o.getProperty("listeningDevice").toString();
    const juce::String listening = savedListening.isNotEmpty() ? savedListening : (listeningUID_.isNotEmpty() ? listeningUID_ : preferredUID_);
    listeningUID_ = listening;
    auto strings = [&](const char* key) {
        juce::StringArray v;
        if (auto* arr = o.getProperty(key).getArray())
            for (auto& x : *arr) if (x.toString().isNotEmpty()) v.addIfNotAlreadyThere(x.toString());
        return v;
    };
    // The roles of the other devices belong to a scene too; the main output does not (it follows the user's choice).
    if (o.hasProperty("outputDevices")) secondaryOutputs_ = strings("outputDevices");
    if (o.hasProperty("inputDevice")) mainInputUID_ = o.getProperty("inputDevice").toString();
    if (o.hasProperty("inputDevices")) secondaryInputs_ = strings("inputDevices");
    if (o.hasProperty("listeningPair")) { auto cfg = engine_.config(); cfg.mainOut = int(o.getProperty("listeningPair")); engine_.setConfig(cfg); }
    mainFromSystemDb_ = o.hasProperty("mainFromSystemDb") ? float(double(o.getProperty("mainFromSystemDb"))) : 0.f;
    if (auto* arr = o.getProperty("outputs").getArray())
        for (auto& a : *arr)
            if (a["name"].toString().isNotEmpty())
            {
                OutputPathState out;
                out.name = a["name"].toString();
                out.pair = int(a["pair"]);
                out.gainDb = float(double(a["gainDb"]));
                out.muted = bool(a["muted"]);
                if (a.hasProperty("fromSystemDb")) out.fromSystemDb = float(double(a["fromSystemDb"]));
                out.deviceUID = a["device"].toString();
                if (out.deviceUID.isEmpty()) out.deviceUID = listening;
                out.chainName = a["chain"].toString();
                out.chainModified = bool(a["chainModified"]);
                if (out.chainName.isNotEmpty() && !chainFile(out.chainName).existsAsFile()) { out.chainName = {}; out.chainModified = false; }
                outputs_.push_back(std::move(out));
            }

    inputs_.clear();
    if (auto* arr = o.getProperty("inputs").getArray())
        for (auto& a : *arr)
            if (a["name"].toString().isNotEmpty() && a["device"].toString().isNotEmpty()) {
                InputPathState in;
                in.name = a["name"].toString();
                in.deviceUID = a["device"].toString();
                in.channel = int(a["channel"]);
                in.gainDb = float(double(a["gainDb"]));
                in.muted = bool(a["muted"]);
                in.toMix = bool(a["toMix"]);
                in.toMic = a.hasProperty("toMic") ? bool(a["toMic"]) : true;
                in.mono = bool(a["mono"]);
                in.chainName = a["chain"].toString();
                in.chainModified = bool(a["chainModified"]);
                if (in.chainName.isNotEmpty() && !chainFile(in.chainName).existsAsFile()) { in.chainName = {}; in.chainModified = false; }
                if (auto* sends = a["sends"].getArray())
                    for (auto& sv : *sends) {
                        RouteSend s;
                        s.custom = true;
                        s.on = bool(sv["on"]);
                        s.db = float(double(sv["db"]));
                        in.sends[sv["to"].toString()] = std::move(s);
                    }
                inputs_.push_back(std::move(in));
            }

    listenings_.clear();
    if (auto* arr = o.getProperty("listenings").getArray())
        for (auto& a : *arr) {
            const juce::String uid = a["device"].toString();
            if (uid.isEmpty() || uid == listening) continue;
            Listening l;
            l.pair = int(a["pair"]);
            l.name = a["name"].toString();
            l.chainName = a["chain"].toString();
            l.chainModified = bool(a["chainModified"]);
            if (l.chainName.isNotEmpty() && !chainFile(l.chainName).existsAsFile()) { l.chainName = {}; l.chainModified = false; }
            l.gainDb = float(double(a["gainDb"]));
            l.fromSystemDb = float(double(a["fromSystemDb"]));
            l.muted = bool(a["muted"]);
            l.bypass = bool(a["bypass"]);
            listenings_[uid] = std::move(l);
        }
    mainName_ = o.getProperty("mainName").toString();
    system_ = {};
    system_.chainName = o.getProperty("systemChain").toString();
    system_.chainModified = bool(o.getProperty("systemChainModified"));
    if (system_.chainName.isNotEmpty() && !chainFile(system_.chainName).existsAsFile()) system_ = {};
    chainName_ = o.getProperty("chainName").toString();   // the listening pair's saved chain, so a recalled scene names it right
    chainModified_ = bool(o.getProperty("chainModified"));
    if (chainName_.isNotEmpty() && !chainFile(chainName_).existsAsFile()) { chainName_ = {}; chainModified_ = false; }
    mainGainDb_ = o.hasProperty("mainGainDb") ? float(double(o.getProperty("mainGainDb"))) : 0.f;
    mainMuted_ = o.hasProperty("mainMuted") && bool(o.getProperty("mainMuted"));
    // The old "volumeKeys" (the keys' level, kept until retireVolumeKeys() moves it to the strip) is not a target.
    if (!volumeKeysRetired_) legacyKeysTarget_ = o.getProperty("volumeKeys").toString();
    volumeKeysTarget_ = o.getProperty("keysTarget").toString();
    if (volumeKeysTarget_ != "main" && std::none_of(outputs_.begin(), outputs_.end(), [&](auto& out) { return out.name == volumeKeysTarget_; }))
        volumeKeysTarget_ = {};
    keysVolume_ = -1.f;

    if (auto* arr = o.getProperty("slots").getArray())
        for (auto& sv : *arr) {
            SavedSlot s;
            s.id = int(sv["id"]);
            s.active = bool(sv["active"]);
            s.descriptionXml = sv["description"].toString();
            s.state.fromBase64Encoding(sv["state"].toString());
            s.alias = sv["alias"].toString();
            s.appKey = sv["app"].toString();
            if (s.appKey.isEmpty()) s.appKey = listeningOwner(listening);   // the main device may change before it loads
            pending_.push_back(std::move(s));
        }
}

// Plugins come back in the saved order, each with its saved state; ones that fail are dropped with a message.
void Core::instantiateSaved() {
    if (pending_.empty()) return;
    auto remaining = std::make_shared<std::vector<SavedSlot>>(pending_);
    auto loaded = std::make_shared<std::map<int, SlotPtr>>();
    auto order = std::make_shared<std::vector<int>>();
    for (auto& s : pending_) order->push_back(s.id);

    std::map<int, juce::String> owners;
    for (auto& s : pending_) owners[s.id] = s.appKey;
    auto finish = [this, loaded, order, owners] {
        std::vector<SlotPtr> slots;
        std::map<juce::String, std::vector<SlotPtr>> apps;
        {
            juce::ScopedLock sl(lock_);
            slots = chain_->slots;
        }
        for (int id : *order) {
            if (!loaded->count(id)) continue;
            const auto& owner = owners.at(id);
            const bool main = owner.isEmpty() || owner == listeningOwner(listeningUID_);
            (main ? slots : apps[owner]).push_back((*loaded)[id]);
        }
        pending_.clear();
        // Audio already running: prepare the late arrivals here and swap them in live, as adding a plug-in does. A
        // restart would stop the output and set the system output again, and every playing app takes a while to follow.
        if (engine_.state() == engine::State::Running)
            for (auto& [id, s] : *loaded) {
                if (s->plugin) s->plugin->setPlayHead(&engine_.playHead());
                if (prepareSlot(*s, engine_.runningRate())) s->maxBlock = 0;   // stays in the list, skipped by the audio thread
            }
        {
            juce::ScopedLock sl(lock_);
            int lane = 0;
            for (auto& [key, list] : apps) {
                if (key.startsWith("listen:")) {
                    auto& l = listenings_[key.fromFirstOccurrenceOf("listen:", false, false)];
                    l.slots.insert(l.slots.end(), list.begin(), list.end());
                    continue;
                }
                if (isOutputOwner(key)) {
                    if (auto* out = findOutput(key)) out->slots = std::move(list);
                    continue;
                }
                if (isInputOwner(key)) {
                    if (auto* in = findInput(key)) in->slots = std::move(list);
                    continue;
                }
                if (isSystemOwner(key)) {
                    system_.slots = std::move(list);
                    continue;
                }
                if (lane >= kMaxAppChains) break;
                appChains_[key] = std::move(list);
                appLanes_[key] = lane++;
            }
        }
        rebuildChainFrom(std::move(slots));
        pushAppGains();
    };

    auto counter = std::make_shared<int>(int(pending_.size()));
    for (auto& saved : pending_) {
        juce::PluginDescription d;
        auto xml = juce::parseXML(saved.descriptionXml);
        if (!xml || !d.loadFromXml(*xml)) {
            if (--*counter == 0) finish();
            continue;
        }
        const double rate = engine::Engine::deviceForUID(engine_.config().deviceUID) ? engine::Engine::currentRate(engine_.config().deviceUID) : 48000.0;
        host_->instantiate(d, rate, engine::Engine::kMaxBlock, [this, saved, d, loaded, counter, finish](std::unique_ptr<juce::AudioPluginInstance> p, const Error& err) {
            if (p) {
                auto slot = std::make_shared<engine::Slot>();
                slot->id = saved.id;
                slot->description = d;
                slot->name = d.name.toStdString();
                slot->alias = saved.alias.toStdString();
                slot->plugin = std::move(p);
                if (saved.state.getSize() > 0) slot->plugin->setStateInformation(saved.state.getData(), int(saved.state.getSize()));
                slot->wantActive.store(saved.active);
                slot->wet = saved.active ? 1.f : 0.f;
                (*loaded)[saved.id] = slot;
            } else {
                setError(Err::PluginRestore, d.name + ": " + (err.code == Err::PluginIntelOnly ? describe(err) : u8(err.detail)));
                auto slot = std::make_shared<engine::Slot>();   // stays in the chain as a failed row, with its settings
                slot->id = saved.id;
                slot->description = d;
                slot->name = d.name.toStdString();
                slot->alias = saved.alias.toStdString();
                slot->restoreState = saved.state;
                slot->wantActive.store(saved.active);
                (*loaded)[saved.id] = slot;
            }
            if (--*counter == 0) finish();
        });
    }
}

// ------------------------------------------------------------------ errors

void Core::setError(Err code, const juce::String& detail) { lastError_ = Error{code, detail.toStdString()}; }

juce::String Core::lastError() const { return lastError_.ok() ? juce::String() : describe(lastError_); }

// The message for an error code, in the interface language. The engine, the driver link, the chain, the plug-in host,
// the HTTP server and the platform layer only report codes; this is the one place that turns them into text.
juce::String Core::describe(const Error& e) const {
    const juce::String d = u8(e.detail);
    switch (e.code) {
    case Err::None: return {};
    case Err::NoDriver: return tr("the_zero_hijack_driver_isn_41cf");
    case Err::DriverNoReply: return tr("the_installed_driver_isn_t_81e3");
    case Err::DriverOutdated: return tr("the_installed_driver_is_a_b886") + d + tr("reinstall_it_from_settings_advan_44bd");
    case Err::DriverBusy: return driverOwnerNote();
    case Err::DriverRefused: return tr("the_driver_didn_t_accept_ab05");
    case Err::DriverRate: return tr("the_driver_can_t_follow_df7b") + d + " Hz).";
    case Err::NoMemory: return tr("couldn_t_allocate_shared_memory_68c8");
    case Err::NoDevice: return tr("can_t_find_the_audio_0809");
    case Err::NoOutputs: return tr("the_chosen_output_has_no_393f");
    case Err::IoProcFailed: return tr("couldn_t_open_the_audio_abbd") + d + ").";
    case Err::BufferTooLarge: return tr("the_output_s_buffer_is_too_large_7d41") + d + tr("frames_lower_it_in_the_interface_s_2c9e");
    case Err::StartFailed: return tr("couldn_t_start_the_audio_8c03") + d + ").";
    case Err::SideRate: return tr("the_unprocessed_copy_s_output_b623");
    case Err::SideNoPair: return tr("the_unprocessed_copy_s_output_ccbc");
    case Err::SideOpen: return tr("couldn_t_open_the_unprocessed_47df");
    case Err::PluginNotLoaded: return d + tr("the_plug_in_isn_t_77d2");
    case Err::PluginNoLayout: return d + tr("it_supports_neither_stereo_nor_e90a");
    case Err::PluginIntelOnly: return d + tr("it_s_an_intel_only_938d");
    case Err::PluginLoad: return tr("couldn_t_load_9e39") + d;
    case Err::PluginRestore: return tr("couldn_t_restore_8432") + d;
    case Err::PluginUnreadable: return tr("a_plug_in_in_the_1d8e");
    case Err::ChainMissing: return tr("there_is_no_chain_60c8") + d + tr("text_11ad");
    case Err::ChainSave: return tr("couldn_t_save_the_chain_12ed") + d + tr("text_11ad");
    case Err::LoginItem: return tr("couldn_t_change_launch_at_150d") + d;
    case Err::CrashRecovered: return tr("the_app_quit_unexpectedly_plug_8a4a");
    case Err::SafeMode: return tr("safe_mode_zero_hijack_quit_233e") + d + tr("it_has_been_blocked_4519");
    case Err::InstallFailed: return tr("couldn_t_finish_installing_or_6404") + d;
    case Err::UnsupportedOS: return tr("zero_hijack_needs_macos_15_226e");
    }
    return d;
}

juce::String Core::driverOwnerNote() const {
    return tr("another_user_on_this_mac_1588");
}

// ------------------------------------------------------------------ first run, driver, updates

void Core::setFollowSystemOutput(bool on) {
    followSystemOutput_ = on;
    stateDirty_ = true;
    changed();
}

void Core::completeSetup(const Setup& su) {
    if (su.device.isNotEmpty()) {
        const std::string uid = uidForDisplayName(su.device);
        if (!uid.empty()) {
            preferredUID_ = u8(uid);
            if (auto d = engine::Engine::deviceForUID(uid)) preferredName_ = u8(d.name);
        }
    }
    auto cfg = engine_.config();
    cfg.deviceUID = preferredUID_.toStdString();
    cfg.analyzerEnabled = false;
    cfg.bufferFrames = su.bufferFrames;
    engine_.setConfig(cfg);
    takeDefault_ = su.takeSystemOutput;
    onboarded_ = true;
    stateDirty_ = true;
    saveState();
    restartEngine();
}

void Core::skipSetup() {
    Setup su;
    su.takeSystemOutput = false;
    completeSetup(su);
}

bool Core::bundledDriverAvailable() const { return !platform::bundledDriverPath().empty(); }

bool Core::driverNeedsInstall() const {
    if (preview_) return false;
    const auto st = engine_.state();
    return st == engine::State::NoDriver && (lastError_.code == Err::NoDriver || lastError_.code == Err::DriverNoReply || lastError_.code == Err::DriverOutdated || lastError_.code == Err::DriverRefused);
}

namespace {
std::string shellQuote(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}
}  // namespace

// Copies the driver that travels inside the app to the system folder and restarts coreaudiod (audio on the whole Mac
// stops for a moment). Runs as root through the system's administrator prompt. The bundle is first copied somewhere only
// root can write, so what gets verified is what gets installed.
Error Core::installDriver() {
    const std::string src = platform::bundledDriverPath();
    if (src.empty()) return Error{Err::InstallFailed, "driver not found in the app"};
    // The driver runs inside coreaudiod as root, so it must be signed by the same certificate as this app, not just be a
    // validly signed bundle (an ad-hoc copy passes `codesign --verify`). A build without a certificate (ad hoc, for
    // development) has nothing to pin and gets the integrity check only.
    const std::string cert = platform::appSigningCertSHA1();
    const std::string verify = cert.empty()
        ? "/usr/bin/codesign --verify --strict \"$T/ZeroHijack.driver\"; "
        : "/usr/bin/codesign --verify --strict -R " + shellQuote("=identifier \"com.zerohijack.driver\" and certificate leaf = H\"" + cert + "\"") +
          " \"$T/ZeroHijack.driver\"; ";
    const std::string script =
        "set -e; T=$(/usr/bin/mktemp -d /private/var/tmp/zerohijack.XXXXXX); "
        "/usr/bin/ditto " + shellQuote(src) + " \"$T/ZeroHijack.driver\"; " + verify +
        "/bin/mkdir -p /Library/Audio/Plug-Ins/HAL; /bin/rm -rf /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver; "
        "/bin/mv \"$T/ZeroHijack.driver\" /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver; /bin/rmdir \"$T\"; "
        "/usr/sbin/chown -R root:wheel /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver; "
        "/bin/chmod -R go-w /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver; "
        "/usr/bin/killall coreaudiod || true; /bin/sleep 3; "
        "/bin/launchctl print system 2>/dev/null | /usr/bin/grep -q com.zerohijack.driver || { /usr/bin/killall coreaudiod || true; /bin/sleep 3; }";
    const Error e = platform::runAsAdministrator(script);
    if (!e) {
        os_log(appLog(), "driver installed");
        clearError();
        juce::Timer::callAfterDelay(500, [this] { if (started_) restartEngine(); });
    }
    return e;
}

Error Core::uninstallEverything() {
    // The driver first, behind the administrator prompt: if that is cancelled nothing else has been touched.
    const Error e = platform::runAsAdministrator(
        "/bin/rm -rf /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver; /usr/bin/killall coreaudiod || true");
    if (e) return e;
    stopTimer();
    started_ = false;
    engine_.stop();
    engine_.restoreDefaultOutput();
    platform::setLaunchAtLogin(false);
    editors_.clear();
    markerFile().deleteFile();
    dataDir().deleteRecursively();
    platform::moveAppToTrash();
    juce::MessageManager::callAsync([] { juce::JUCEApplicationBase::quit(); });
    return {};
}

namespace {
bool newerVersion(const juce::String& candidate, const juce::String& current) {
    auto a = juce::StringArray::fromTokens(candidate, ".", ""), b = juce::StringArray::fromTokens(current, ".", "");
    for (int i = 0; i < std::max(a.size(), b.size()); ++i) {
        const int x = i < a.size() ? a[i].getIntValue() : 0, y = i < b.size() ? b[i].getIntValue() : 0;
        if (x != y) return x > y;
    }
    return false;
}
}  // namespace

void Core::checkForUpdate(bool silent) {
    (void) silent;
    const std::string url = platform::updateManifestURL();
    if (url.empty() || preview_) return;
    platform::fetchText(url, [this](bool ok, const std::string& body) {
        juce::MessageManager::callAsync([this, ok, body] {
            lastUpdateCheck_ = juce::Time::currentTimeMillis();
            stateDirty_ = true;
            if (!ok) return;
            auto parsed = juce::JSON::parse(u8(body));
            if (!parsed.isObject()) return;
            UpdateInfo u;
            u.version = parsed["version"].toString();
            u.url = parsed["url"].toString();
            u.notes = parsed["notes"].toString();
            u.available = u.version.isNotEmpty() && u.url.startsWithIgnoreCase("https://") && newerVersion(u.version, JUCE_APPLICATION_VERSION_STRING);
            update_ = u;
            changed();
        });
    });
}

// What support needs to see. The log part is gathered by the caller (it takes a second or two).
juce::String Core::diagnostics() const {
    using engine::State;
    juce::String t;
    t << "Zero Hijack " << JUCE_APPLICATION_VERSION_STRING << " (driver protocol " << int(shared::kVersion) << ")\n";
    t << "macOS " << juce::SystemStats::getOperatingSystemName() << ", " << juce::SystemStats::getDeviceDescription() << "\n";
    { int n = 0; const auto* l = languages(n); t << "Language: " << l[languageIndex().load()].code << "\n"; }
    const char* st = engine_.state() == State::Running ? "running" : engine_.state() == State::NoDevice ? "no-device" : engine_.state() == State::NoDriver ? "no-driver" : engine_.state() == State::DriverBusy ? "driver-busy" : "stopped";
    t << "Engine: " << st << ", error: " << (lastError_.ok() ? juce::String("none") : juce::String(int(lastError_.code)) + " " + u8(lastError_.detail)) << "\n";
    t << "Driver installed: " << platform::installedDriverVersion() << ", bundled: " << (bundledDriverAvailable() ? "yes" : "no") << "\n";
    t << "System output is Zero Hijack: " << (engine_.driverIsDefaultOutput() ? "yes" : "no") << ", take: " << int(takeDefault_) << ", follow: " << int(followSystemOutput_) << "\n";
    const auto i = engine_.deviceInfo();
    t << "\nOutput in use: " << u8(i.name) << "  [" << u8(i.uid) << "]\n";
    t << "  rate " << i.sampleRate << ", buffer " << int(i.bufferFrames) << ", channels " << int(i.outChannels) << ", transport "
      << juce::String::toHexString(int(i.transport)) << ", device safety offset " << int(i.safetyOffset) << ", latency " << int(i.latency)
      << ", stream latency " << int(i.streamLatency) << "\n";
    t << "  driver safety applied " << int(engine_.driverSafety()) << ", requested " << int(engine_.requestedDriverSafety())
      << ", estimate " << int(engine_.estimatedSafety()) << ", tuner bound " << int(engine_.tunerBound()) << ", cycle " << int(engine_.driverCycleFrames()) << "\n";
    auto& h = engine_.health();
    t << "  cycles " << juce::String(h.cycles.load()) << ", late " << juce::String(h.late.load()) << ", silent frames " << juce::String(h.silent.load())
      << ", min margin " << juce::String(h.minMargin.load() == INT64_MAX ? 0 : h.minMargin.load()) << ", max callback " << double(h.maxCallbackNs.load()) / 1000.0 << " us\n";
    t << "\nOutput devices:\n";
    for (auto& d : engine::Engine::outputDevices()) {
        t << "  " << u8(d.name) << "  [" << u8(d.uid) << "]  " << int(d.channels) << " ch";
        const auto rates = engine::Engine::sampleRates(d.uid);
        if (!rates.empty()) { t << ", rates"; for (double r : rates) t << " " << int(r); }
        t << (d.uid == engine_.config().deviceUID ? "  <- in use" : "") << "\n";
    }
    t << "\nChain:\n";
    for (auto& sl : slots()) t << "  " << u8(sl.name) << " (" << u8(sl.format) << ", " << u8(sl.maker) << ")" << (sl.active ? " on" : " off") << (sl.failed ? " FAILED" : "") << ", latency " << sl.latency << "\n";
    {
        juce::ScopedLock sl(lock_);
        for (auto& [key, list] : appChains_) {
            t << "App chain " << key << " (lane " << (appLanes_.count(key) ? appLanes_.at(key) : -1) << "):\n";
            for (auto& s : list) t << "  " << u8(s->name) << (s->wantActive.load() ? " on" : " off") << (s->maxBlock == 0 ? " FAILED" : "") << ", latency " << s->latency.load() << "\n";
        }
    }
    t << "\nState:\n" << statusJson(false) << "\n";
    return t;
}

void Core::collectDiagnostics(std::function<void(juce::String)> done) {
    const juce::String head = diagnostics();
    const juce::File crash = markerFile().getSiblingFile("last-crash.txt");
    std::thread([head, crash, done = std::move(done)] {
        juce::String log;
        juce::ChildProcess p;
        if (p.start(juce::StringArray{"/usr/bin/log", "show", "--last", "5m", "--style", "compact", "--predicate", "subsystem BEGINSWITH \"com.zerohijack\""}))
            log = p.readAllProcessOutput();
        juce::String out = head;
        out << "\nLast 5 minutes of log (com.zerohijack.*):\n" << (log.isEmpty() ? "(none)\n" : log);
        out << "\nlast-crash.txt:\n" << (crash.existsAsFile() ? crash.loadFileAsString() : juce::String("(none)\n"));
        const auto reports = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Library/Logs/DiagnosticReports");
        out << "\nCrash reports:\n";
        for (auto& f : reports.findChildFiles(juce::File::findFiles, false, "Zero Hijack*"))
            out << "  " << f.getFileName() << "  " << f.getLastModificationTime().toString(true, true) << "\n";
        juce::MessageManager::callAsync([out, done] { done(out); });
    }).detach();
}

// ------------------------------------------------------------------ HTTP control

juce::String Core::statusJson(bool resetMargin) const {
    juce::DynamicObject::Ptr o = new juce::DynamicObject();
    auto info = engine_.deviceInfo();
    const char* st = engine_.state() == engine::State::Running ? "running" : engine_.state() == engine::State::NoDevice ? "no-device" : engine_.state() == engine::State::NoDriver ? "no-driver" : "stopped";
    o->setProperty("state", st);
    o->setProperty("device", u8(info.name));
    o->setProperty("sampleRate", info.sampleRate);
    o->setProperty("bufferFrames", int(info.bufferFrames));
    o->setProperty("chainLatencySamples", totalLatencySamples());
    o->setProperty("chainLatencyMs", info.sampleRate > 0 ? 1000.0 * totalLatencySamples() / info.sampleRate : 0.0);
    o->setProperty("driverAddedSamples", int(engine_.driverAddedFrames()));
    o->setProperty("windowVisible", windowVisible.load());
    o->setProperty("error", lastError());
    o->setProperty("errorCode", int(lastError_.code));
    o->setProperty("driverHolding", engine_.driverHolding());
    o->setProperty("driverIsDefault", engine_.driverIsDefaultOutput());
    o->setProperty("deviceUID", u8(info.uid));
    if (trayDump) {
        juce::Array<juce::var> items;
        for (auto& t : trayDump()) items.add(u8(t));
        o->setProperty("trayMenu", items);
    }
    auto& h = engine_.health();
    o->setProperty("cycles", juce::String(h.cycles.load()));
    o->setProperty("late", juce::String(h.late.load()));
    o->setProperty("silentFrames", juce::String(h.silent.load()));
    o->setProperty("signalCycles", juce::String(h.signalCycles.load()));
    o->setProperty("driverCycleFrames", int(engine_.driverCycleFrames()));
    o->setProperty("driverSafety", int(engine_.driverSafety()));
    {
        auto& minMargin = const_cast<engine::Health&>(h).minMargin;
        const int64_t m = resetMargin ? minMargin.exchange(INT64_MAX) : minMargin.load();
        o->setProperty("minMarginFrames", juce::String(m == INT64_MAX ? 0 : m));   // since the previous /status
    }
    o->setProperty("callbackMaxMicros", double(h.maxCallbackNs.load()) / 1000.0);
    juce::Array<juce::var> pl;
    for (auto& s : slots()) {
        juce::DynamicObject::Ptr p = new juce::DynamicObject();
        p->setProperty("id", s.id);
        p->setProperty("name", u8(s.name));
        p->setProperty("active", s.active);
        p->setProperty("latencySamples", s.latency);
        pl.add(juce::var(p.get()));
    }
    juce::Array<juce::var> chainsVar;
    for (auto& c : chainInfos()) chainsVar.add(c.name);
    o->setProperty("chain", currentChain());
    o->setProperty("chainModified", chainModified());
    o->setProperty("bypass", bypass());
    o->setProperty("monitorChannel", monitorChannel());
    o->setProperty("monitorBand", monitorBand());
    {
        juce::Array<juce::var> e;
        for (double v : edges_) e.add(v);
        o->setProperty("monitorEdges", e);
        o->setProperty("readDelay", int(engine_.config().readDelay));
        o->setProperty("meterHold", meters_.holdSeconds);
        o->setProperty("meterDiffWindow", meters_.diffWindowSeconds);
        o->setProperty("meterRange", meters_.rangeDb);
        o->setProperty("meterTop", meters_.topDb);
        o->setProperty("meterLufsWindow", meters_.lufsWindowSeconds);
    }
    o->setProperty("chainLoading", chainLoadStatus());
    o->setProperty("chains", chainsVar);
    juce::Array<juce::var> appsVar;
    for (auto& a : audioApps()) {
        juce::DynamicObject::Ptr ao = new juce::DynamicObject();
        ao->setProperty("name", u8(a.name));
        ao->setProperty("viaZeroHijack", a.viaDriver);
        ao->setProperty("directToInterface", a.viaInterface);
        ao->setProperty("otherDevice", u8(a.otherDevice));
        appsVar.add(juce::var(ao.get()));
    }
    o->setProperty("apps", appsVar);
    o->setProperty("plugins", pl);
    return juce::JSON::toString(juce::var(o.get()), true);
}

}  // namespace zh::app
