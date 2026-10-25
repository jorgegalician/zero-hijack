#include "PluginHost.h"

#include <AudioToolbox/AudioToolbox.h>
#include <sys/resource.h>

#include <thread>

namespace zh::hosting {

namespace {

void addFormats(juce::AudioPluginFormatManager& m) {
    m.addFormat(std::make_unique<juce::AudioUnitPluginFormat>());
    m.addFormat(std::make_unique<juce::VST3PluginFormat>());
}

}  // namespace

class PluginHost::ScanThread : public juce::Thread {
public:
    ScanThread(PluginHost& h, bool force, juce::String onlyFormat, std::function<void(const juce::String&)> progress, std::function<void()> done)
        : juce::Thread("plugin scan"), host(h), force(force), onlyFormat(std::move(onlyFormat)), progress(std::move(progress)), done(std::move(done)) {}

    ~ScanThread() override { stopThread(120000); }

    // Plugins are probed in batches by a handful of long-lived child processes (not one process per plugin).
    // A child that crashes or hangs on one plugin is restarted right after it, and that plugin is blacklisted.
    void run() override {
        struct Job { juce::String format, identifier; };
        std::vector<Job> jobs;
        for (int i = 0; i < host.formats_.getNumFormats(); ++i) {
            auto* fmt = host.formats_.getFormat(i);
            if (onlyFormat.isNotEmpty() && fmt->getName() != onlyFormat) continue;
            auto ids = fmt->searchPathsForPlugins(fmt->getDefaultLocationsToSearch(), true, true);
            for (auto& id : ids) {
                if (!force && (host.known_.getTypeForFile(id) != nullptr || host.known_.getBlacklistedFiles().contains(id))) continue;
                jobs.push_back({fmt->getName(), id});
            }
        }
        // Chunks never mix formats, since the child opens one format at a time.
        struct Chunk { juce::String format; std::vector<juce::String> ids; };
        std::vector<Chunk> chunks;
        for (auto& j : jobs) {
            if (chunks.empty() || chunks.back().format != j.format || chunks.back().ids.size() >= 60) chunks.push_back({j.format, {}});
            chunks.back().ids.push_back(j.identifier);
        }

        std::atomic<size_t> next{0}, finished{0};
        const size_t total = jobs.size();
        juce::File self = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
        juce::File tmp = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("zero-hijack-scan");
        tmp.deleteRecursively();
        tmp.createDirectory();

        auto report = [&] {
            if (!progress) return;
            juce::String msg = "Escaneando plugins: " + juce::String(finished.load()) + " / " + juce::String(total);
            juce::MessageManager::callAsync([p = progress, msg] { p(msg); });
        };

        auto worker = [&](int n) {
            for (;;) {
                const size_t ci = next.fetch_add(1);
                if (ci >= chunks.size() || threadShouldExit()) return;
                const Chunk& chunk = chunks[ci];
                const size_t count = chunk.ids.size();
                size_t from = 0;
                while (from < count && !threadShouldExit()) {
                    auto dir = tmp.getChildFile("w" + juce::String(n));
                    dir.deleteRecursively();
                    dir.createDirectory();
                    auto list = dir.getChildFile("list.txt");
                    auto progressFile = dir.getChildFile("progress.txt");
                    juce::String text;
                    for (size_t i = from; i < count; ++i) text << chunk.ids[i] << "\n";
                    list.replaceWithText(text);
                    progressFile.replaceWithText("0");

                    juce::ChildProcess child;
                    if (!child.start(juce::StringArray{self.getFullPathName(), "--scan", chunk.format, list.getFullPathName(),
                                                       dir.getFullPathName(), progressFile.getFullPathName()})) {
                        for (size_t i = from; i < count; ++i) host.known_.addToBlacklist(chunk.ids[i]);
                        finished += count - from;
                        break;
                    }
                    int lastIndex = -1;
                    auto lastChange = juce::Time::getMillisecondCounter();
                    while (child.isRunning() && !threadShouldExit()) {
                        juce::Thread::sleep(250);
                        const int idx = progressFile.loadFileAsString().getIntValue();
                        if (idx != lastIndex) {
                            lastIndex = idx;
                            lastChange = juce::Time::getMillisecondCounter();
                        } else if (juce::Time::getMillisecondCounter() - lastChange > 40000) {
                            child.kill();   // stuck on one plugin
                            break;
                        }
                    }
                    if (threadShouldExit()) { child.kill(); return; }
                    child.waitForProcessToFinish(2000);
                    const bool clean = child.getExitCode() == 0 && lastIndex >= 0 &&
                                       dir.getChildFile(juce::String(int(count - from) - 1) + ".xml").existsAsFile();
                    const int last = juce::jmax(0, progressFile.loadFileAsString().getIntValue());
                    const int doneUpTo = clean ? int(count - from) : last;   // results exist for [0, doneUpTo)
                    for (int i = 0; i < doneUpTo + (clean ? 0 : 0); ++i) {
                        if (auto xml = juce::parseXML(dir.getChildFile(juce::String(i) + ".xml")))
                            for (auto* e : xml->getChildIterator()) {
                                juce::PluginDescription d;
                                if (d.loadFromXml(*e) && !d.isInstrument) host.known_.addType(d);
                            }
                    }
                    if (clean) {
                        finished += count - from;
                        break;
                    }
                    // The child died or hung while on index `last`: if it left no result, that plugin is bad.
                    if (!dir.getChildFile(juce::String(last) + ".xml").existsAsFile()) {
                        host.known_.addToBlacklist(chunk.ids[from + size_t(last)]);
                    } else if (auto xml = juce::parseXML(dir.getChildFile(juce::String(last) + ".xml"))) {
                        for (auto* e : xml->getChildIterator()) {
                            juce::PluginDescription d;
                            if (d.loadFromXml(*e) && !d.isInstrument) host.known_.addType(d);
                        }
                    }
                    finished += size_t(last) + 1;
                    from += size_t(last) + 1;
                    report();
                }
                host.save();   // keep progress if the app is quit mid-scan
                report();
            }
        };

        std::vector<std::thread> pool;
        for (int n = 0; n < 2; ++n) pool.emplace_back(worker, n);
        for (auto& t : pool) t.join();
        host.save();
        tmp.deleteRecursively();
        host.scanning_ = false;
        if (done) juce::MessageManager::callAsync(done);
    }

    PluginHost& host;
    bool force;
    juce::String onlyFormat;
    std::function<void(const juce::String&)> progress;
    std::function<void()> done;
};

PluginHost::PluginHost(const juce::File& dataDir) : dataDir_(dataDir) {
    dataDir_.createDirectory();
    addFormats(formats_);
    if (auto xml = juce::parseXML(dataDir_.getChildFile("plugins.xml"))) known_.recreateFromXml(*xml);
}

PluginHost::~PluginHost() { thread_.reset(); }

juce::Array<juce::PluginDescription> PluginHost::effects() const {
    juce::Array<juce::PluginDescription> out;
    for (auto& d : known_.getTypes())
        if (!d.isInstrument && !known_.getBlacklistedFiles().contains(d.fileOrIdentifier)) out.add(d);
    std::sort(out.begin(), out.end(), [](const juce::PluginDescription& a, const juce::PluginDescription& b) {
        int c = a.manufacturerName.compareIgnoreCase(b.manufacturerName);
        return c != 0 ? c < 0 : a.name.compareIgnoreCase(b.name) < 0;
    });
    return out;
}

void PluginHost::scanAsync(bool force, const juce::String& onlyFormat, std::function<void(const juce::String&)> progress, std::function<void()> done) {
    if (scanning_.exchange(true)) return;
    thread_.reset();
    thread_ = std::make_unique<ScanThread>(*this, force, onlyFormat, std::move(progress), std::move(done));
    thread_->startThread();
}

namespace {
juce::String fourCC(UInt32 v) {
    char c[5] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v), 0};
    return juce::String::fromUTF8(c);
}
}  // namespace

int PluginHost::quickListAudioUnits() {
    int added = 0;
    AudioComponentDescription any{};
    for (AudioComponent c = AudioComponentFindNext(nullptr, &any); c != nullptr; c = AudioComponentFindNext(c, &any)) {
        AudioComponentDescription d{};
        AudioComponentGetDescription(c, &d);
        if (d.componentType != kAudioUnitType_Effect && d.componentType != kAudioUnitType_MusicEffect) continue;
        CFStringRef cf = nullptr;
        AudioComponentCopyName(c, &cf);
        const juce::String full = cf ? juce::String::fromCFString(cf) : juce::String();
        if (cf) CFRelease(cf);
        if (full.isEmpty()) continue;
        UInt32 version = 0;
        AudioComponentGetVersion(c, &version);

        juce::PluginDescription pd;
        pd.pluginFormatName = "AudioUnit";
        pd.category = "Effects";
        pd.manufacturerName = full.contains(": ") ? full.upToFirstOccurrenceOf(": ", false, false) : juce::String();
        pd.name = full.contains(": ") ? full.fromFirstOccurrenceOf(": ", false, false) : full;
        pd.descriptiveName = full;
        pd.version = juce::String((version >> 16) & 0xffff) + "." + juce::String((version >> 8) & 0xff) + "." + juce::String(version & 0xff);
        pd.fileOrIdentifier = "AudioUnit:Effects/" + fourCC(d.componentType) + "," + fourCC(d.componentSubType) + "," + fourCC(d.componentManufacturer);
        pd.uniqueId = pd.deprecatedUid = pd.fileOrIdentifier.hashCode();
        pd.lastInfoUpdateTime = juce::Time::getCurrentTime();
        pd.isInstrument = false;
        pd.numInputChannels = 2;
        pd.numOutputChannels = 2;
        if (known_.getTypeForFile(pd.fileOrIdentifier) == nullptr && !known_.getBlacklistedFiles().contains(pd.fileOrIdentifier)) {
            known_.addType(pd);
            ++added;
        }
    }
    save();
    return added;
}

void PluginHost::instantiate(const juce::PluginDescription& d, double sampleRate, int blockSize, Callback cb) {
    formats_.createPluginInstanceAsync(d, sampleRate, blockSize,
        [cb = std::move(cb)](std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err) { cb(std::move(p), err); });
}

void PluginHost::save() {
    if (auto xml = known_.createXml()) xml->writeTo(dataDir_.getChildFile("plugins.xml"));
}

int PluginHost::runScanChild(const juce::StringArray& args) {
    // args: --scan <format> <listfile> <outdir> <progressfile>
    if (args.size() < 5) return 2;
    setpriority(PRIO_PROCESS, 0, 15);   // a background scan must not compete with the audio thread
    juce::AudioPluginFormatManager m;
    addFormats(m);
    juce::AudioPluginFormat* fmt = nullptr;
    for (int i = 0; i < m.getNumFormats(); ++i)
        if (m.getFormat(i)->getName() == args[1]) fmt = m.getFormat(i);
    if (!fmt) return 2;
    juce::StringArray ids;
    ids.addLines(juce::File(args[2]).loadFileAsString());
    ids.removeEmptyStrings();
    juce::File outDir(args[3]), progress(args[4]);
    for (int i = 0; i < ids.size(); ++i) {
        progress.replaceWithText(juce::String(i));   // written before the risky call, so the parent knows who crashed
        juce::OwnedArray<juce::PluginDescription> found;
        fmt->findAllTypesForFile(found, ids[i]);
        juce::XmlElement root("PLUGINS");
        for (auto* d : found) root.addChildElement(d->createXml().release());
        root.writeTo(outDir.getChildFile(juce::String(i) + ".xml"));
    }
    return 0;
}

}  // namespace zh::hosting
