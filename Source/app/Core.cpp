#include "Core.h"

#include "app/Text.h"

#include <random>

namespace zh::app {

using engine::Chain;
using engine::SlotPtr;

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
        juce::MessageManager::callAsync([c = &core, id] { c->editors_.erase(id); c->saveState(); });
    }
    Core& core;
    SlotPtr slot;
};

juce::File Core::markerFile() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("ZeroHijack").getChildFile("running");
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
                lastError_ = d.name;   // shown by the safe-mode banner
                it = pending_.erase(it);
            } else {
                ++it;
            }
        }
    }
    host_->save();
    if (lastError_.isEmpty()) lastError_ = tr("La app se cerró de forma inesperada: los plugins vuelven desactivados. Actívalos de uno en uno.",
                                              "The app quit unexpectedly: plug-ins come back turned off. Turn them on one at a time.");
    else lastError_ = tr("Modo seguro. Zero Hijack se cerró mientras usaba «", "Safe mode. Zero Hijack quit while using “") + lastError_ +
                      tr("»; lo hemos bloqueado.", "”; it has been blocked.");
    for (auto& p : pending_) p.active = false;
    marker.deleteFile();
}

Core::Core() {
    juce::Random r;
    token_ = juce::String::toHexString(r.nextInt64()) + juce::String::toHexString(r.nextInt64());
}

Core::~Core() { stopTimer(); }

juce::File Core::dataDir() const {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("ZeroHijack");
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
    instantiateSaved();
    startHttp();

    started_ = true;
    restartEngine();
    startTimer(250);
    saveState();
    if (host_->known().getNumTypes() == 0) host_->quickListAudioUnits();   // instant; the deep scan is opt-in
}

void Core::startPreview() {
    preview_ = true;
    host_ = std::make_unique<hosting::PluginHost>(dataDir());
    if (juce::SystemStats::getEnvironmentVariable("ZH_PREVIEW_LANG", {}) == "en") ui_.language = 2;
    if (juce::SystemStats::getEnvironmentVariable("ZH_PREVIEW_LANG", {}) == "es") ui_.language = 1;
    applyLanguage();
    engine::Config cfg;
    engine_.setConfig(cfg);
    demoSlots_ = {{1, "Corrección Sennheiser HD 650", "FabFilter Pro-Q 4", "FabFilter", "AudioUnit", true, 0, false},
                  {2, "Pro-L 2", "Pro-L 2", "FabFilter", "AudioUnit", true, 2880, false},
                  {3, "Sonarworks SoundID Reference", "Sonarworks SoundID Reference", "Sonarworks", "VST3", false, 256, false},
                  {4, "Plugin que no carga", "Plugin que no carga", "Fabricante", "AudioUnit", false, 0, true}};
    platform::AudioApp a;
    a.name = "Spotify"; a.bundleID = "com.spotify.client"; a.viaDriver = true; demoApps_.push_back(a);
    a = {}; a.name = "Brave Browser"; a.bundleID = "com.brave.Browser"; a.viaDriver = true; demoApps_.push_back(a);
    a = {}; a.name = "Firefox"; a.bundleID = "org.mozilla.firefox"; a.viaDriver = true; demoApps_.push_back(a);
    a = {}; a.name = "Ableton Live"; a.bundleID = "com.ableton.live"; a.viaInterface = true; demoApps_.push_back(a);
    a = {}; a.name = "Zoom"; a.bundleID = "us.zoom.xos"; a.otherDevice = "MacBook Pro Speakers"; demoApps_.push_back(a);
    appPrefs_["Spotify"] = {"com.spotify.client", true, -3.5f, false};
    appPrefs_["Brave Browser"] = {"com.brave.Browser", true, 0.f, false};
    appPrefs_[u8("Música")] = {"com.apple.Music", true, 0.f, false};
    appPrefs_["Firefox"] = {"org.mozilla.firefox", false, -8.f, false};
    chainName_ = u8("Auriculares DT 990");
    chainModified_ = true;
}

engine::DeviceInfo Core::deviceInfo() const {
    if (!preview_) return engine_.deviceInfo();
    engine::DeviceInfo i;
    i.name = "Babyface Pro (73013074)";
    i.sampleRate = 48000;
    i.bufferFrames = 64;
    i.outChannels = 14;
    i.safetyOffset = 24;
    i.latency = 17;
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
    http_.stop();
    editors_.clear();
    engine_.stop();
    if (takeDefault_) engine_.restoreDefaultOutput();
}

// ------------------------------------------------------------------ engine supervision

void Core::restartEngine() {
    engine_.stop();
    pickDevice();
    const double rate = engine_.probeDevice();
    if (rate == 0) {
        lastError_ = tr("No encuentro la interfaz de audio. Reintentando…", "Can't find the audio interface. Retrying…");
        changed();
        return;
    }
    // Plugins are prepared for the interface's current rate while no audio thread is running.
    std::shared_ptr<Chain> chain;
    {
        juce::ScopedLock sl(lock_);
        chain = chain_;
    }
    for (auto& s : chain->slots) {
        if (s->plugin) s->plugin->setPlayHead(&engine_.playHead());
        // Same rate (another output, a device event): the plugins are ready as they are; preparing them again takes
        // time and makes some reset their state.
        if (s->maxBlock != 0 && std::abs(s->preparedRate - rate) < 0.5) continue;
        s->maxBlock = 0;
        std::string err = s->prepare(rate, engine::Engine::kMaxBlock);
        if (!err.empty()) s->maxBlock = 0;   // stays in the list, skipped by the audio thread
    }
    {
        auto it = learntSafety_.find(activeDevice());
        engine_.setLearntSafety(it == learntSafety_.end() ? 0u : uint32_t(it->second));
    }
    engine_.publishChain(chain);
    std::string err = engine_.start();
    if (!err.empty()) {
        lastError_ = u8(err);
    } else {
        lastError_.clear();
        if (takeDefault_) engine_.takeDefaultOutput();
    }
    lastCycles_ = 0;
    stalledTicks_ = 0;
    changed();
}

void Core::resetCounters() {
    auto& h = engine_.health();
    h.late = 0;
    h.silent = 0;
    h.minMargin = INT64_MAX;
    changed();
}

void Core::emergencyRestore() {
    if (takeDefault_) engine_.restoreDefaultOutput();
}

void Core::reconcile() {
    using engine::State;
    if (engine_.state() != State::Running) {
        restartEngine();
        return;
    }
    const double now = engine_.queryDeviceRate();
    if (now == 0 || now != engine_.runningRate() || !engine_.driverPresent()) restartEngine();
    // Playing on the fallback while the chosen device came back: go back to it.
    else if (activeDevice() != preferredDevice_ && engine::Engine::deviceAvailable(preferredDevice_.toStdString())) restartEngine();
    // macOS moves the system output to headphones when they connect: keep it on Zero Hijack if the user asked for that.
    else if (takeDefault_ && !engine_.driverIsDefaultOutput()) engine_.takeDefaultOutput();
    // The copy's device came back (or left): reopen it.
    const auto cfg = engine_.config();
    if (cfg.analyzerEnabled && !cfg.analyzerDevice.empty() &&
        engine_.analyzerOnSideDevice() != engine::Engine::deviceAvailable(cfg.analyzerDevice))
        engine_.startSide();
}

void Core::timerCallback() {
    if (!started_) return;
    using engine::State;

    if (reconcileDelay_ > 0 && --reconcileDelay_ == 0) reconcile();

    // Once a second: housekeeping.
    static int tick = 0;
    if (++tick % 4 != 0) return;

    // Watchdog: a running engine whose callback stopped advancing (sleep, a zombie device) is restarted.
    if (engine_.state() == State::Running) {
        const uint64_t cycles = engine_.health().cycles.load();
        if (cycles == lastCycles_) {
            if (++stalledTicks_ >= 3) restartEngine();
        } else {
            stalledTicks_ = 0;
        }
        lastCycles_ = cycles;
        retryTicks_ = 0;
    } else if (++retryTicks_ >= 2) {
        retryTicks_ = 0;
        restartEngine();
    }

    markerFile().setLastModificationTime(juce::Time::getCurrentTime());   // crash time reference

    // Keep the driver's lead just above what the interface needs. The right value depends on how big the chunks are
    // that the apps make the driver mix, which changes as apps come and go. Raise it only when frames keep arriving
    // late (two readings in a row), in small steps and never beyond a bound; lower it in one step after a while of
    // ample slack; never lower it for a minute after a raise. Each change makes the HAL pause audio for a few tens of
    // milliseconds, so changes must be rare, and a reading taken while the driver restarts is never trusted.
    if (engine_.state() == State::Running) {
        const int64_t margin = engine_.health().tuneMargin.exchange(INT64_MAX);
        const uint32_t applied = engine_.driverSafety(), requested = engine_.requestedDriverSafety();
        const uint32_t base = std::max(engine_.estimatedSafety(), engine::Engine::safetyFor(std::max<uint32_t>(engine_.deviceInfo().bufferFrames, 32)));
        if (tuneHold_ > 0) --tuneHold_;
        if (applied == 0 || applied != requested) {
            tuneQuiet_ = 0;   // a change is in flight
            tuneBad_ = 0;
        } else if (margin != INT64_MAX && ++tuneQuiet_ >= 3) {
            constexpr int64_t kGuard = 24;
            if (margin < kGuard / 2) {
                if (++tuneBad_ >= 2) {
                    const uint32_t step = uint32_t(std::clamp<int64_t>(kGuard - margin + 16, 16, 128));
                    engine_.requestDriverSafety(std::min(applied + step, base + 192));
                    tuneQuiet_ = 0;
                    tuneBad_ = 0;
                    tuneSlack_ = 0;
                    tuneHold_ = 60;
                }
            } else if (margin > kGuard + 96) {
                tuneBad_ = 0;
                if (++tuneSlack_ >= 12 && tuneHold_ == 0) {
                    const uint32_t cut = uint32_t(margin - kGuard - 40);
                    engine_.requestDriverSafety(std::max<uint32_t>(48, applied > cut ? applied - cut : 48));
                    tuneQuiet_ = 0;
                    tuneSlack_ = 0;
                }
            } else {
                tuneBad_ = 0;
                tuneSlack_ = 0;
            }
            // Settled for a while: remember it, so coming back to this device starts right there, with no dropouts.
            if (tuneQuiet_ >= 30 && tuneHold_ == 0 && applied == requested) {
                auto& learnt = learntSafety_[activeDevice()];
                if (learnt != int(applied)) { learnt = int(applied); stateDirty_ = true; }
            }
        }
    }

    // Plugins may change their reported latency at any time.
    {
        juce::ScopedLock sl(lock_);
        for (auto& s : chain_->slots)
            if (s->plugin) s->latency.store(s->plugin->getLatencySamples(), std::memory_order_relaxed);
    }

    {
        auto apps = platform::runningAudioApps(engine_.config().deviceName);
        auto conf = platform::conflictingApps();
        std::lock_guard<std::mutex> g(appsMutex_);
        apps_ = std::move(apps);
        conflicts_ = std::move(conf);
    }
    pushAppGains();   // pids come and go with the apps

    if (++saveTicks_ >= 30 || stateDirty_) {
        saveTicks_ = 0;
        saveState();
    }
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
    juce::ScopedLock sl(lock_);
    for (auto& s : chain_->slots)
        if (s->id == id) return s;
    return nullptr;
}

void Core::rebuildChainFrom(std::vector<SlotPtr> slots) {
    auto fresh = std::make_shared<Chain>();
    fresh->slots = std::move(slots);
    {
        juce::ScopedLock sl(lock_);
        chain_ = fresh;
    }
    engine_.publishChain(fresh);
    stateDirty_ = true;
    changed();
}

void Core::addPlugin(const juce::PluginDescription& d, int afterId) {
    recents_.removeString(d.fileOrIdentifier);
    recents_.insert(0, d.fileOrIdentifier);
    while (recents_.size() > 12) recents_.remove(recents_.size() - 1);
    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    host_->instantiate(d, rate, engine::Engine::kMaxBlock, [this, d, rate, afterId](std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err) {
        if (!p) {
            lastError_ = tr("No se pudo cargar ", "Couldn't load ") + d.name + ": " + err;
            changed();
            return;
        }
        auto slot = std::make_shared<engine::Slot>();
        slot->description = d;
        slot->name = d.name.toStdString();
        slot->plugin = std::move(p);
        slot->plugin->setPlayHead(&engine_.playHead());
        std::string perr = slot->prepare(rate, engine::Engine::kMaxBlock);
        if (!perr.empty()) {
            lastError_ = d.name + ": " + u8(perr);
            changed();
            return;
        }
        {
            juce::ScopedLock sl(lock_);
            slot->id = nextId_++;
        }
        auto slots = chainCopy()->slots;
        auto at = std::find_if(slots.begin(), slots.end(), [&](auto& s) { return s->id == afterId; });
        slots.insert(at == slots.end() ? slots.end() : at + 1, slot);
        lastError_.clear();
        noteRisk(slot);
        { juce::ScopedLock sl(lock_); chainModified_ = true; }
        rebuildChainFrom(std::move(slots));
    });
}

void Core::retrySlot(int id) {
    auto old = findSlot(id);
    if (!old) return;
    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    host_->known().removeFromBlacklist(old->description.fileOrIdentifier);
    host_->instantiate(old->description, rate, engine::Engine::kMaxBlock, [this, old, rate](std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err) {
        if (!p) {
            lastError_ = tr("No se pudo cargar ", "Couldn't load ") + old->description.name + ": " + err;
            changed();
            return;
        }
        auto slot = std::make_shared<engine::Slot>();
        slot->id = old->id;
        slot->description = old->description;
        slot->name = old->name;
        slot->alias = old->alias;
        slot->plugin = std::move(p);
        slot->plugin->setPlayHead(&engine_.playHead());
        slot->wantActive.store(old->wantActive.load());
        if (!slot->prepare(rate, engine::Engine::kMaxBlock).empty()) slot->maxBlock = 0;
        auto slots = chainCopy()->slots;
        for (auto& s : slots)
            if (s->id == old->id) s = slot;
        lastError_.clear();
        rebuildChainFrom(std::move(slots));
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
    lastError_.clear();
    changed();
}

void Core::removeSlot(int id) {
    editors_.erase(id);
    auto slots = chainCopy()->slots;
    slots.erase(std::remove_if(slots.begin(), slots.end(), [&](auto& s) { return s->id == id; }), slots.end());
    { juce::ScopedLock sl(lock_); chainModified_ = true; }
    rebuildChainFrom(std::move(slots));
}

void Core::moveSlot(int id, int delta) {
    auto slots = chainCopy()->slots;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i]->id != id) continue;
        const size_t j = size_t(std::clamp<int>(int(i) + delta, 0, int(slots.size()) - 1));
        std::swap(slots[i], slots[j]);
        break;
    }
    { juce::ScopedLock sl(lock_); chainModified_ = true; }
    rebuildChainFrom(std::move(slots));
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
    {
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

std::map<int, std::pair<float, float>> Core::takeSlotPeaks() {
    std::map<int, std::pair<float, float>> out;
    if (preview_) {
        const float demo[][2] = {{0.32f, 0.36f}, {0.36f, 0.49f}, {0.49f, 0.49f}, {0.49f, 0.49f}};
        for (size_t i = 0; i < demoSlots_.size() && i < 4; ++i) out[demoSlots_[i].id] = {demo[i][0], demo[i][1]};
        return out;
    }
    auto chain = chainCopy();
    for (auto& s : chain->slots) out[s->id] = {s->peakIn.exchange(0.f), s->peakOut.exchange(0.f)};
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

juce::File Core::chainFile(const juce::String& name) const {
    auto legal = juce::File::createLegalFileName(name.trim());
    if (legal.isEmpty()) legal = "cadena";
    return chainsDir().getChildFile(legal + "-" + juce::String::toHexString(name.trim().hashCode()) + ".json");
}

juce::String Core::currentChain() const { juce::ScopedLock sl(lock_); return chainName_; }
bool Core::chainModified() const { juce::ScopedLock sl(lock_); return chainModified_; }
juce::String Core::chainLoadStatus() const { juce::ScopedLock sl(lock_); return chainLoadStatus_; }

std::vector<ChainInfo> Core::chainInfos() const {
    std::vector<ChainInfo> out;
    if (preview_) {
        out.push_back({u8("Auriculares DT 990"), u8("FabFilter Pro-Q 4, Sonarworks SoundID Reference"), 2});
        out.push_back({u8("Monitores de estudio"), u8("Sonarworks SoundID Reference"), 1});
        out.push_back({u8("Solo limitador"), "Pro-L 2", 1});
        return out;
    }
    for (auto& f : chainsDir().findChildFiles(juce::File::findFiles, false, "*.json")) {
        auto parsed = juce::JSON::parse(f);
        auto* o = parsed.getDynamicObject();
        if (!o) continue;
        ChainInfo info;
        info.name = o->getProperty("name").toString();
        juce::StringArray names;
        if (auto* arr = o->getProperty("plugins").getArray())
            for (auto& n : *arr) names.add(n.toString());
        info.plugins = names.size();
        info.summary = names.joinIntoString(", ");
        if (info.name.isNotEmpty()) out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const ChainInfo& a, const ChainInfo& b) { return a.name.compareIgnoreCase(b.name) < 0; });
    return out;
}

void Core::saveChain(const juce::String& rawName) {
    const auto name = rawName.trim();
    if (name.isEmpty()) return;
    auto chain = chainCopy();

    juce::DynamicObject::Ptr root = new juce::DynamicObject();
    root->setProperty("name", name);
    juce::Array<juce::var> slotsVar, namesVar;
    for (auto& s : chain->slots) {
        juce::DynamicObject::Ptr o = new juce::DynamicObject();
        o->setProperty("active", s->wantActive.load());
        if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
        if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
        if (s->plugin) {
            juce::MemoryBlock state;
            s->plugin->getStateInformation(state);   // the plugin's own full state: exactly what the editor shows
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
        lastError_ = tr("No se pudo guardar la cadena «", "Couldn't save the chain “") + name + tr("».", "”.");
        changed();
        return;
    }
    tmp.moveFileTo(file);

    {
        juce::ScopedLock sl(lock_);
        chainName_ = name;
        chainModified_ = false;
    }
    chainCache_[name] = chain->slots;   // these are the live instances, and they match the file exactly
    cacheOrder_.erase(std::remove(cacheOrder_.begin(), cacheOrder_.end(), name), cacheOrder_.end());
    cacheOrder_.push_back(name);
    lastError_.clear();
    stateDirty_ = true;
    changed();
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
    if (!slot->prepare(rate, engine::Engine::kMaxBlock).empty()) slot->maxBlock = 0;   // stays listed, skipped when processing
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
        lastError_ = tr("No existe la cadena «", "There is no chain “") + name + tr("».", "”.");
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
    { juce::ScopedLock sl(lock_); chainLoadStatus_ = tr("Cargando «", "Loading “") + name + tr("»…", "”…"); }
    changed();

    auto finish = [this, name, token, result, errors] {
        if (token != loadToken_) return;   // a newer load took over
        std::vector<SlotPtr> slots;
        for (auto& s : *result)
            if (s) slots.push_back(s);
        for (auto& s : slots) ensurePrepared(s);
        applyChain(name, slots);
        lastError_ = errors->isEmpty() ? juce::String() : errors->joinIntoString("  ");
        changed();
    };

    const double rate = engine_.deviceInfo().sampleRate > 0 ? engine_.deviceInfo().sampleRate : 48000.0;
    for (size_t i = 0; i < pending.size(); ++i) {
        juce::PluginDescription d;
        auto xml = juce::parseXML(pending[i].descriptionXml);
        if (!xml || !d.loadFromXml(*xml)) {
            errors->add(tr("Un plugin de la cadena no se pudo leer.", "A plug-in in the chain couldn't be read."));
            if (--*remaining == 0) finish();
            continue;
        }
        host_->instantiate(d, rate, engine::Engine::kMaxBlock,
            [this, token, i, d, state = pending[i].state, active = pending[i].active, alias = pending[i].alias, result, remaining, errors, finish, name](std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err) {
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
                    errors->add(tr("No se pudo cargar ", "Couldn't load ") + d.name + ": " + err);
                }
                {
                    juce::ScopedLock sl(lock_);
                    chainLoadStatus_ = tr("Cargando «", "Loading “") + name + tr("» (", "” (") + juce::String(int(result->size()) - *remaining + 1) + "/" + juce::String(int(result->size())) + u8(")…");
                }
                if (--*remaining == 0) finish();
                else changed();
            });
    }
}

// ------------------------------------------------------------------ settings

void Core::setOutputs(int mainOut, bool analyzerOn, int analyzerOut) {
    auto c = engine_.config();
    c.mainOut = mainOut;
    c.analyzerEnabled = analyzerOn;
    c.analyzerOut = analyzerOut;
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

void Core::setHttpPort(int port) {
    if (port < 1024 || port > 65535 || port == httpPort_) { changed(); return; }
    httpPort_ = port;
    stateDirty_ = true;
    changed();
}

void Core::setMeterSettings(const MeterSettings& s) {
    meters_ = s;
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

void Core::regenerateToken() {
    juce::Random r;
    token_ = juce::String::toHexString(r.nextInt64()) + juce::String::toHexString(r.nextInt64());
    stateDirty_ = true;
    changed();
}

// ------------------------------------------------------------------ interface, bypass, apps

void Core::applyLanguage() {
    bool en = ui_.language == 2;
    if (ui_.language == 0) en = !juce::SystemStats::getDisplayLanguage().startsWithIgnoreCase("es");
    englishUI() = en;
}

void Core::setUiPrefs(const UiPrefs& p) {
    const bool langChanged = p.language != ui_.language;
    ui_ = p;
    applyLanguage();
    stateDirty_ = true;
    if (langChanged && !lastError_.isEmpty()) lastError_.clear();   // written in the other language
    changed();
}

void Core::setBypass(bool on) {
    engine_.setBypass(on);
    changed();
}

void Core::startHttp() {
    http_.stop();
    httpError_ = {};
    if (httpEnabled_) httpError_ = http_.start(httpPort_, [this](const control::HttpRequest& r) { return handleHttp(r); });
}

void Core::setHttpEnabled(bool on) {
    httpEnabled_ = on;
    if (!preview_) startHttp();
    stateDirty_ = true;
    changed();
}

std::vector<AppRow> Core::appRows() const {
    std::vector<AppRow> pinned, loose;
    std::map<juce::String, const platform::AudioApp*> playing;
    const auto apps = audioApps();
    for (auto& a : apps)
        if (a.viaDriver) playing[u8(a.name)] = &a;
    for (auto& [name, p] : appPrefs_) {
        if (!p.pinned) continue;
        AppRow r;
        r.name = name;
        r.bundleID = p.bundleID;
        r.pinned = true;
        r.gainDb = p.gainDb;
        r.muted = p.muted;
        if (auto it = playing.find(name); it != playing.end()) { r.playing = r.viaDriver = true; if (r.bundleID.isEmpty()) r.bundleID = u8(it->second->bundleID); }
        pinned.push_back(r);
    }
    for (auto& [name, a] : playing) {
        auto it = appPrefs_.find(name);
        if (it != appPrefs_.end() && it->second.pinned) continue;
        AppRow r;
        r.name = name;
        r.bundleID = u8(a->bundleID);
        r.playing = r.viaDriver = true;
        if (it != appPrefs_.end()) { r.gainDb = it->second.gainDb; r.muted = it->second.muted; }
        loose.push_back(r);
    }
    pinned.insert(pinned.end(), loose.begin(), loose.end());
    return pinned;
}

std::vector<platform::AudioApp> Core::outsideApps() const {
    std::vector<platform::AudioApp> out;
    for (auto& a : audioApps())
        if (!a.viaDriver) out.push_back(a);
    return out;
}

void Core::setAppGain(const juce::String& name, float db) {
    appPrefs_[name].gainDb = juce::jlimit(kAppMinDb, kAppMaxDb, db);
    pushAppGains();
    stateDirty_ = true;
    changed();
}

void Core::setAppMuted(const juce::String& name, bool muted) {
    appPrefs_[name].muted = muted;
    pushAppGains();
    stateDirty_ = true;
    changed();
}

void Core::setAppPinned(const juce::String& name, const juce::String& bundleID, bool pinned) {
    auto& p = appPrefs_[name];
    p.pinned = pinned;
    if (bundleID.isNotEmpty()) p.bundleID = bundleID;
    stateDirty_ = true;
    changed();
}

void Core::pushAppGains() {
    if (preview_) return;
    std::vector<std::pair<int, float>> gains;
    for (auto& a : audioApps()) {
        auto it = appPrefs_.find(u8(a.name));
        if (it == appPrefs_.end()) continue;
        const auto& p = it->second;
        const float g = p.muted || p.gainDb <= kAppMinDb ? 0.f : juce::Decibels::decibelsToGain(p.gainDb);
        if (g == 1.f) continue;
        for (int pid : a.pids) gains.push_back({pid, g});
    }
    engine_.setAppGains(gains);
}

std::map<juce::String, float> Core::takeAppPeaks() {
    std::map<juce::String, float> out;
    if (preview_) {
        const std::pair<const char*, float> demo[] = {{"Spotify", 0.42f}, {"Brave Browser", 0.18f}, {"Firefox", 0.08f}};
        for (auto& [n, v] : demo) out[n] = v * (0.8f + 0.2f * juce::Random::getSystemRandom().nextFloat());
        return out;
    }
    // The window and the menu-bar panel both read these; a second reader within a frame gets the same values.
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now - appPeakTime_ < 25.0) return appPeakCache_;
    appPeakTime_ = now;
    std::map<int, juce::String> byPid;
    for (auto& a : audioApps())
        for (int pid : a.pids) byPid[pid] = u8(a.name);
    for (auto& [pid, peak] : engine_.takeAppPeaks())
        if (auto it = byPid.find(pid); it != byPid.end()) out[it->second] = std::max(out[it->second], peak);
    appPeakCache_ = out;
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

std::vector<juce::String> Core::outputDevices() const {
    std::vector<juce::String> out;
    if (preview_) return {u8("Babyface Pro (73013074)"), u8("AirPods Pro de Jorge"), u8("Altavoces del MacBook Pro")};
    for (auto& n : engine::Engine::outputDevices()) out.push_back(u8(n));
    return out;
}

void Core::pickDevice() {
    auto cfg = engine_.config();
    std::string want = preferredDevice_.toStdString();
    if (!engine::Engine::deviceAvailable(want) && fallbackDevice_.isNotEmpty() && engine::Engine::deviceAvailable(fallbackDevice_.toStdString()))
        want = fallbackDevice_.toStdString();
    if (cfg.deviceName == want) return;
    cfg.deviceName = want;
    // Another device may have fewer outputs: the pairs that do not exist fall back to the first ones.
    engine_.setConfig(cfg);
}

void Core::setAnalyzerDevice(const juce::String& name) {
    auto cfg = engine_.config();
    const std::string n = name.toStdString();   // "" = follow the listening device
    if (cfg.analyzerDevice == n) return;
    cfg.analyzerDevice = n;
    // Keep the pair if the new device has it; otherwise the first one (a different device can use outputs 1/2).
    const uint32_t ch = outputChannels(n.empty() ? activeDevice() : name);
    if (ch > 0 && uint32_t(cfg.analyzerOut) + 2 > ch) cfg.analyzerOut = 0;
    if (n.empty() && cfg.analyzerOut == cfg.mainOut) cfg.analyzerOut = cfg.mainOut == 0 ? 2 : 0;
    engine_.setConfig(cfg);
    stateDirty_ = true;
    changed();
}

uint32_t Core::outputChannels(const juce::String& device) const {
    if (preview_) return device.containsIgnoreCase("Babyface") ? 14 : 2;
    return engine::Engine::outputChannels(device.toStdString());
}

std::vector<double> Core::sampleRates() const {
    if (preview_) return {44100, 48000, 88200, 96000, 176400, 192000};
    return engine::Engine::sampleRates(activeDevice().toStdString());
}

void Core::setSampleRate(double rate) {
    if (preview_ || rate == deviceInfo().sampleRate) return;
    engine::Engine::setSampleRate(activeDevice().toStdString(), rate);   // the rate listener restarts the engine
}

void Core::setOutputDevice(const juce::String& name) {
    if (name.isEmpty() || name == preferredDevice_) return;
    // What was playing until now is where audio goes back to if the new device goes away.
    if (activeDevice().isNotEmpty() && activeDevice() != name) fallbackDevice_ = activeDevice();
    preferredDevice_ = name;
    auto cfg = engine_.config();
    if (!preview_) {
        // The copy stays where it was going: pin it to the device it was using before listening moves away.
        if (cfg.analyzerDevice.empty()) cfg.analyzerDevice = activeDevice().toStdString();
        cfg.mainOut = 0;
        // Only when copy and listening end up on the same device can their pairs clash.
        if (cfg.analyzerDevice == name.toStdString() && cfg.analyzerOut == cfg.mainOut) cfg.analyzerOut = 2;
        engine_.setConfig(cfg);
    }
    stateDirty_ = true;
    if (preview_) { changed(); return; }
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
        juce::String name = u8(info.name);
        if (name.contains(" (")) name = name.upToFirstOccurrenceOf(" (", false, false);
        return name;
    }
    switch (engine_.state()) {
    case State::NoDriver: return tr("El driver Zero Hijack no está disponible", "The Zero Hijack driver isn't available");
    case State::NoDevice: return tr("Interfaz de audio desconectada", "Audio interface disconnected");
    default: return tr("Parado", "Stopped");
    }
}

// ------------------------------------------------------------------ persistence

void Core::saveState() {
    stateDirty_ = false;
    juce::DynamicObject::Ptr root = new juce::DynamicObject();
    auto cfg = engine_.config();
    root->setProperty("deviceName", preferredDevice_);
    root->setProperty("fallbackDevice", fallbackDevice_);
    {
        juce::DynamicObject::Ptr l = new juce::DynamicObject();
        for (auto& [dev, frames] : learntSafety_) l->setProperty(dev, frames);
        root->setProperty("learntSafety", juce::var(l.get()));
    }
    root->setProperty("mainOut", cfg.mainOut);
    root->setProperty("analyzerEnabled", cfg.analyzerEnabled);
    root->setProperty("analyzerOut", cfg.analyzerOut);
    root->setProperty("analyzerDevice", u8(cfg.analyzerDevice));
    root->setProperty("bufferFrames", int(cfg.bufferFrames));
    root->setProperty("takeDefault", takeDefault_);
    root->setProperty("httpPort", httpPort_);
    root->setProperty("readDelay", int(cfg.readDelay));
    root->setProperty("meterHold", meters_.holdSeconds);
    root->setProperty("meterDiffWindow", meters_.diffWindowSeconds);
    root->setProperty("meterRange", meters_.rangeDb);
    {
        juce::Array<juce::var> e;
        for (double v : edges_) e.add(v);
        root->setProperty("monitorEdges", e);
    }
    root->setProperty("token", token_);
    root->setProperty("nextId", nextId_);
    root->setProperty("chainName", currentChain());
    root->setProperty("chainModified", chainModified());
    root->setProperty("httpEnabled", httpEnabled_);
    root->setProperty("favoritePlugins", favorites_.joinIntoString("\n"));
    root->setProperty("recentPlugins", recents_.joinIntoString("\n"));
    {
        juce::DynamicObject::Ptr u = new juce::DynamicObject();
        u->setProperty("level", 2);   // 2 = the switches below are the user's own (older versions had presets)
        u->setProperty("language", ui_.language);
        const std::pair<const char*, bool> flags[] = {
            {"latencyBreakdown", ui_.latencyBreakdown}, {"samples", ui_.samples}, {"delta", ui_.delta}, {"lufs", ui_.lufs},
            {"outsideRows", ui_.outsideRows}, {"appLevel", ui_.appLevel}, {"driverHealth", ui_.driverHealth},
            {"rawCopyInChain", ui_.rawCopyInChain}, {"crossovers", ui_.crossovers}, {"formatMaker", ui_.formatMaker}, {"trayFull", ui_.trayFull}, {"trayMeter", ui_.trayMeter}, {"trayLatency", ui_.trayLatency}};
        for (auto& [k, v] : flags) u->setProperty(k, v);
        root->setProperty("ui", juce::var(u.get()));
    }
    {
        juce::Array<juce::var> apps;
        for (auto& [name, p] : appPrefs_) {
            if (!p.pinned && p.gainDb == 0.f && !p.muted) continue;
            juce::DynamicObject::Ptr a = new juce::DynamicObject();
            a->setProperty("name", name);
            a->setProperty("bundleID", p.bundleID);
            a->setProperty("pinned", p.pinned);
            a->setProperty("gainDb", p.gainDb);
            a->setProperty("muted", p.muted);
            apps.add(juce::var(a.get()));
        }
        root->setProperty("apps", apps);
    }

    juce::Array<juce::var> slotsVar;
    {
        juce::ScopedLock sl(lock_);
        for (auto& s : chain_->slots) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("id", s->id);
            o->setProperty("active", s->wantActive.load());
            if (!s->alias.empty()) o->setProperty("alias", u8(s->alias));
            if (auto xml = s->description.createXml()) o->setProperty("description", xml->toString());
            if (s->plugin) {
                juce::MemoryBlock state;
                s->plugin->getStateInformation(state);
                o->setProperty("state", state.toBase64Encoding());
            }
            slotsVar.add(juce::var(o.get()));
        }
        // Slots that have not finished loading yet must survive a quit.
        for (auto& p : pending_) {
            juce::DynamicObject::Ptr o = new juce::DynamicObject();
            o->setProperty("id", p.id);
            o->setProperty("active", p.active);
            if (p.alias.isNotEmpty()) o->setProperty("alias", p.alias);
            o->setProperty("description", p.descriptionXml);
            o->setProperty("state", p.state.toBase64Encoding());
            slotsVar.add(juce::var(o.get()));
        }
    }
    root->setProperty("slots", slotsVar);

    dataDir().createDirectory();
    auto file = dataDir().getChildFile("state.json");
    auto tmp = dataDir().getChildFile("state.json.tmp");
    if (tmp.replaceWithText(juce::JSON::toString(juce::var(root.get())))) tmp.moveFileTo(file);
}

void Core::loadState() {
    auto parsed = juce::JSON::parse(dataDir().getChildFile("state.json"));
    auto* o = parsed.getDynamicObject();
    if (!o) return;
    engine::Config cfg;
    cfg.deviceName = o->getProperty("deviceName").toString().toStdString();
    if (cfg.deviceName.empty()) cfg.deviceName = "Babyface";
    preferredDevice_ = u8(cfg.deviceName);
    fallbackDevice_ = o->getProperty("fallbackDevice").toString();
    if (auto* l = o->getProperty("learntSafety").getDynamicObject())
        for (auto& p : l->getProperties()) learntSafety_[p.name.toString()] = int(p.value);
    cfg.mainOut = int(o->getProperty("mainOut"));
    cfg.analyzerEnabled = o->hasProperty("analyzerEnabled") ? bool(o->getProperty("analyzerEnabled")) : true;
    cfg.analyzerOut = o->hasProperty("analyzerOut") ? int(o->getProperty("analyzerOut")) : 4;
    cfg.analyzerDevice = o->getProperty("analyzerDevice").toString().toStdString();
    if (o->hasProperty("bufferFrames")) cfg.bufferFrames = uint32_t(int(o->getProperty("bufferFrames")));
    if (o->hasProperty("readDelay")) cfg.readDelay = uint32_t(std::max(0, int(o->getProperty("readDelay"))));
    engine_.setConfig(cfg);
    if (o->hasProperty("meterHold")) meters_.holdSeconds = double(o->getProperty("meterHold"));
    if (o->hasProperty("meterDiffWindow")) meters_.diffWindowSeconds = double(o->getProperty("meterDiffWindow"));
    if (o->hasProperty("meterRange")) meters_.rangeDb = int(o->getProperty("meterRange"));
    if (auto* arr = o->getProperty("monitorEdges").getArray(); arr && arr->size() == 4)
        setMonitorEdges({double((*arr)[0]), double((*arr)[1]), double((*arr)[2]), double((*arr)[3])});
    if (o->hasProperty("takeDefault")) takeDefault_ = bool(o->getProperty("takeDefault"));
    if (o->hasProperty("httpPort")) httpPort_ = int(o->getProperty("httpPort"));
    if (o->getProperty("token").toString().isNotEmpty()) token_ = o->getProperty("token").toString();
    nextId_ = std::max(1, int(o->getProperty("nextId")));
    chainName_ = o->getProperty("chainName").toString();
    chainModified_ = bool(o->getProperty("chainModified"));
    if (chainName_.isNotEmpty() && !chainFile(chainName_).existsAsFile()) chainName_ = {};
    httpEnabled_ = bool(o->getProperty("httpEnabled"));
    favorites_ = juce::StringArray::fromLines(o->getProperty("favoritePlugins").toString());
    favorites_.removeEmptyStrings();
    recents_ = juce::StringArray::fromLines(o->getProperty("recentPlugins").toString());
    recents_.removeEmptyStrings();
    if (auto* u = o->getProperty("ui").getDynamicObject()) {
        ui_.language = int(u->getProperty("language"));
        // Saved under the old Essential / Expert presets the switches were not chosen: start from everything shown.
        const bool chosen = int(u->getProperty("level")) == 2;
        auto flag = [&](const char* k, bool& v) { if (chosen && u->hasProperty(k)) v = bool(u->getProperty(k)); };
        flag("latencyBreakdown", ui_.latencyBreakdown); flag("samples", ui_.samples); flag("delta", ui_.delta); flag("lufs", ui_.lufs);
        flag("outsideRows", ui_.outsideRows); flag("appLevel", ui_.appLevel); flag("driverHealth", ui_.driverHealth);
        flag("rawCopyInChain", ui_.rawCopyInChain); flag("crossovers", ui_.crossovers); flag("formatMaker", ui_.formatMaker); flag("trayFull", ui_.trayFull); flag("trayMeter", ui_.trayMeter); flag("trayLatency", ui_.trayLatency);
    }
    applyLanguage();
    if (auto* arr = o->getProperty("apps").getArray())
        for (auto& a : *arr) {
            const juce::String name = a["name"].toString();
            if (name.isEmpty()) continue;
            appPrefs_[name] = {a["bundleID"].toString(), bool(a["pinned"]), float(double(a["gainDb"])), bool(a["muted"])};
        }

    if (auto* arr = o->getProperty("slots").getArray())
        for (auto& sv : *arr) {
            SavedSlot s;
            s.id = int(sv["id"]);
            s.active = bool(sv["active"]);
            s.descriptionXml = sv["description"].toString();
            s.state.fromBase64Encoding(sv["state"].toString());
            s.alias = sv["alias"].toString();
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

    auto finish = [this, loaded, order] {
        std::vector<SlotPtr> slots;
        for (int id : *order)
            if (loaded->count(id)) slots.push_back((*loaded)[id]);
        pending_.clear();
        rebuildChainFrom(std::move(slots));
        if (engine_.state() == engine::State::Running) restartEngine();   // prepare the late arrivals
    };

    auto counter = std::make_shared<int>(int(pending_.size()));
    for (auto& saved : pending_) {
        juce::PluginDescription d;
        auto xml = juce::parseXML(saved.descriptionXml);
        if (!xml || !d.loadFromXml(*xml)) {
            if (--*counter == 0) finish();
            continue;
        }
        const double rate = 48000.0;
        host_->instantiate(d, rate, engine::Engine::kMaxBlock, [this, saved, d, loaded, counter, finish](std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err) {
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
                lastError_ = tr("No se pudo recuperar ", "Couldn't restore ") + d.name + ": " + err;
            }
            if (--*counter == 0) finish();
        });
    }
}

// ------------------------------------------------------------------ HTTP control

juce::String Core::statusJson() const {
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
    o->setProperty("error", lastError_);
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
        const int64_t m = const_cast<engine::Health&>(h).minMargin.exchange(INT64_MAX);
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
        o->setProperty("httpPort", httpPort_);
        o->setProperty("meterHold", meters_.holdSeconds);
        o->setProperty("meterDiffWindow", meters_.diffWindowSeconds);
        o->setProperty("meterRange", meters_.rangeDb);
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

control::HttpResponse Core::handleHttp(const control::HttpRequest& r) {
    control::HttpResponse res;
    auto tok = r.query.find("token");
    if (tok == r.query.end() || juce::String(tok->second) != token_) {
        res.status = 403;
        res.body = "{\"error\":\"token\"}";
        return res;
    }
    juce::StringArray parts = juce::StringArray::fromTokens(juce::String(r.path), "/", "");
    parts.removeEmptyStrings();
    auto err = [&](int code, const char* msg) {
        res.status = code;
        res.body = juce::String("{\"error\":\"") .toStdString() + msg + "\"}";
        return res;
    };
    if (parts.size() == 1 && parts[0] == "status") { res.body = statusJson().toStdString(); return res; }
    if (parts.size() == 2 && parts[0] == "all" && (parts[1] == "on" || parts[1] == "off")) {
        setAllActive(parts[1] == "on");
    } else if (parts.size() == 2 && parts[0] == "bypass" && (parts[1] == "on" || parts[1] == "off" || parts[1] == "toggle")) {
        setBypass(parts[1] == "toggle" ? !bypass() : parts[1] == "on");
    } else if ((parts.size() == 3 || parts.size() == 4) && parts[0] == "plugin" && parts[2] == "alias") {
        const int id = parts[1].getIntValue();
        if (!findSlot(id)) return err(404, "plugin");
        const juce::String alias = parts.size() == 4 ? parts[3] : juce::String();   // no name restores the original
        juce::MessageManager::callAsync([this, id, alias] { setAlias(id, alias); });
    } else if (parts.size() == 3 && parts[0] == "plugin") {
        const int id = parts[1].getIntValue();
        if (!findSlot(id)) return err(404, "plugin");
        if (parts[2] == "toggle") toggleActive(id);
        else if (parts[2] == "on") setActive(id, true);
        else if (parts[2] == "off") setActive(id, false);
        else return err(404, "action");
    } else if (parts.size() == 3 && parts[0] == "chain" && parts[1] == "save") {
        const juce::String name = parts[2];
        juce::MessageManager::callAsync([this, name] { saveChain(name); });
    } else if (parts.size() == 2 && parts[0] == "chain") {
        juce::StringArray names;
        for (auto& c : chainInfos()) names.add(c.name);
        juce::String name = parts[1];
        if (name == "next" || name == "prev") {
            if (names.isEmpty()) return err(404, "chain");
            int i = names.indexOf(currentChain());
            i = name == "next" ? (i + 1) % names.size() : (i <= 0 ? names.size() - 1 : i - 1);
            name = names[i];
        }
        if (!names.contains(name)) return err(404, "chain");
        juce::MessageManager::callAsync([this, name] { loadChain(name); });
    } else if (parts.size() == 2 && parts[0] == "monitor") {
        const juce::String n = parts[1].trim().toLowerCase();
        static const juce::StringArray valid{"off", "stereo", "full", "mono", "left", "right", "side", "lows", "lowmids", "mids", "highs", "veryhighs"};
        if (!valid.contains(n)) return err(404, "monitor");
        juce::MessageManager::callAsync([this, n] { toggleMonitor(n); });
    } else if (parts.size() == 2 && parts[0] == "stats" && parts[1] == "reset") {
        resetCounters();
    } else if (parts.size() == 2 && parts[0] == "buffer") {
        const int n = parts[1].getIntValue();
        if (n != 0 && (n < 32 || n > 2048)) return err(400, "buffer");
        juce::MessageManager::callAsync([this, n] { setBuffer(uint32_t(n)); });
    } else if (parts.size() == 2 && parts[0] == "window" && (parts[1] == "show" || parts[1] == "hide")) {
        const bool show = parts[1] == "show";
        juce::MessageManager::callAsync([this, show] { if (onWindowRequest) onWindowRequest(show); });
    } else {
        return err(404, "route");
    }
    res.body = statusJson().toStdString();
    return res;
}

}  // namespace zh::app
