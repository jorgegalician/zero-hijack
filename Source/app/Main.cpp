#include <juce_gui_extra/juce_gui_extra.h>
#include <signal.h>
#include <unistd.h>

#include "app/Core.h"
#include "hosting/PluginHost.h"
#include "platform/Platform.h"
#include "ui/Look.h"
#include "ui/Panels.h"

namespace {
zh::app::Core* gCore = nullptr;

// If the app is terminated or crashes while Zero Hijack is the default output, the Mac would go silent.
void restoreAndExit(int) {
    if (gCore) gCore->emergencyRestore();
    zh::app::Core::markerFile().deleteFile();   // a deliberate termination is not a crash
    _exit(0);
}
void crashHandler(void*) {
    if (gCore) gCore->emergencyRestore();
}
}  // namespace

class ZeroHijackApp : public juce::JUCEApplication {
public:
    const juce::String getApplicationName() override { return "Zero Hijack"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }   // `--scan` children run alongside the app

    void initialise(const juce::String& commandLine) override {
        auto args = juce::StringArray::fromTokens(commandLine, true);
        if (args.size() >= 1 && args[0] == "--scan") {
            // JUCE hands us the arguments tokenised; the identifier may contain spaces and arrives quoted.
            auto params = juce::JUCEApplicationBase::getCommandLineParameterArray();
            setApplicationReturnValue(zh::hosting::PluginHost::runScanChild(params));
            quit();
            return;
        }

        look = std::make_unique<zh::ui::Look>();
        juce::LookAndFeel::setDefaultLookAndFeel(look.get());   // menu-bar menus and alerts use the same theme

        if (args.size() >= 2 && args[0] == "--preview") {
            // Offline rendering of the UI with demo data: no engine, no HTTP, no settings touched.
            core = std::make_unique<zh::app::Core>();
            core->startPreview();
            window = std::make_unique<zh::ui::MainWindow>(*core);
            window->setVisible(true);
            const juce::File dir(args[1]);
            juce::Timer::callAfterDelay(600, [this, dir] {
                window->snapshotTabs(dir);
                quit();
            });
            return;
        }

        lock = std::make_unique<juce::InterProcessLock>("ZeroHijack-single-instance");
        if (!lock->enter(0)) {
            // Already running: it is a menu-bar app, so just leave.
            quit();
            return;
        }

        core = std::make_unique<zh::app::Core>();
        gCore = core.get();
        for (int sig : {SIGTERM, SIGINT, SIGHUP}) ::signal(sig, restoreAndExit);
        juce::SystemStats::setApplicationCrashHandler(crashHandler);
        core->start();
        window = std::make_unique<zh::ui::MainWindow>(*core);
        tray = std::make_unique<zh::ui::Tray>(*core, [this] { window->show(); }, [this] { quit(); });
        core->trayDump = [this] { return tray ? tray->currentTitles() : std::vector<std::string>(); };
        window->onVisible = [this](bool v) { core->windowVisible = v; };
        core->onWindowRequest = [this](bool show) { if (show) window->show(); else window->setVisible(false); };
        zh::platform::setReopenHandler([this] { if (window) window->show(); });   // clicking the app again brings the window back
        // Started as a login item right after boot: stay in the menu bar. Started by hand: show the window.
        const bool justBooted = juce::Time::getMillisecondCounter() < 150000;
        if (!(justBooted && zh::platform::launchAtLogin())) window->show();
    }

    void shutdown() override {
        if (core && gCore) core->shutdown();
        gCore = nullptr;
        tray.reset();
        window.reset();
        core.reset();
        lock.reset();
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
        look.reset();
    }

    // Cmd+Q and the window's own controls only hide the window: a menu-bar app quits from its menu. A real
    // shutdown, restart or log-out still goes through.
    void systemRequestedQuit() override {
        if (zh::platform::systemIsShuttingDown() || !window || !window->isVisible()) quit();
        else window->setVisible(false);
    }

    void anotherInstanceStarted(const juce::String&) override {
        if (window) window->show();
    }

private:
    std::unique_ptr<zh::ui::Look> look;
    std::unique_ptr<juce::InterProcessLock> lock;
    std::unique_ptr<zh::app::Core> core;
    std::unique_ptr<zh::ui::MainWindow> window;
    std::unique_ptr<zh::ui::Tray> tray;
};

START_JUCE_APPLICATION(ZeroHijackApp)
