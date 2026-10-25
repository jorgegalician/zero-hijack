#include <juce_gui_extra/juce_gui_extra.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

#include "app/Core.h"
#include "app/Text.h"
#include "hosting/PluginHost.h"
#include "platform/Platform.h"
#include "ui/Look.h"
#include "ui/Panels.h"

namespace zh::app {
extern Core* gIntentCore;   // Shortcuts actions (intents/IntentsBridge.cpp)
}

namespace {
zh::app::Core* gCore = nullptr;
char gCrashPath[1024] = {};   // filled at start-up: nothing may allocate inside the crash handler

// If the app is terminated or crashes while Zero Hijack is the default output, the Mac would go silent.
void restoreAndExit(int) {
    if (gCore) gCore->emergencyRestore();
    zh::app::Core::markerFile().deleteFile();   // a deliberate termination is not a crash
    _exit(0);
}
void crashHandler(void* sig) {
    // Our handler takes the crash, so macOS writes no report: leave the backtrace next to the app's data, with
    // calls that are safe inside a signal handler, before anything else can fail.
    const int fd = gCrashPath[0] ? ::open(gCrashPath, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
    if (fd >= 0) {
        char head[64];
        const int n = snprintf(head, sizeof head, "signal %d\n", int(reinterpret_cast<intptr_t>(sig)));
        ::write(fd, head, size_t(n));
        void* frames[128];
        backtrace_symbols_fd(frames, backtrace(frames, 128), fd);
        ::close(fd);
    }
    if (gCore) gCore->emergencyRestore();
}
}  // namespace

// The app menu (next to the Apple menu): About and Settings, with their usual shortcuts. No other menus.
class AppMenu : public juce::MenuBarModel {
public:
    juce::StringArray getMenuBarNames() override { return {}; }
    juce::PopupMenu getMenuForIndex(int, const juce::String&) override { return {}; }
    void menuItemSelected(int, int) override {}
};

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
                window->snapshot(dir);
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
        zh::app::Core::markerFile().getSiblingFile("last-crash.txt").getFullPathName().copyToUTF8(gCrashPath, sizeof gCrashPath);
        juce::SystemStats::setApplicationCrashHandler(crashHandler);
        core->start();
        zh::app::gIntentCore = core.get();
        window = std::make_unique<zh::ui::MainWindow>(*core);
        tray = std::make_unique<zh::ui::Tray>(*core, [this] { window->show(); }, [this] { window->showAbout(); }, [this] { quit(); });
        core->trayDump = [this] { return tray ? tray->currentTitles() : std::vector<std::string>(); };
        window->onVisible = [this](bool v) { core->windowVisible = v; };
        core->onWindowRequest = [this](bool show) { if (show) window->show(); else window->setVisible(false); };
        zh::platform::setReopenHandler([this] { if (window) window->show(); });   // clicking the app again brings the window back
        {
            juce::PopupMenu extra;
            extra.addItem(zh::tr("Acerca de Zero Hijack", "About Zero Hijack"), [this] { window->showAbout(); });
            extra.addSeparator();
            juce::PopupMenu::Item settings(zh::tr("Ajustes…", "Settings…"));
            settings.setAction([this] { window->showSettings(); });
            settings.shortcutKeyDescription = juce::String::fromUTF8("\xe2\x8c\x98,");
            extra.addItem(std::move(settings));
            juce::MenuBarModel::setMacMainMenu(&appMenu, &extra);
        }
        // Started as a login item right after boot: stay in the menu bar. Started by hand: show the window.
        const bool justBooted = juce::Time::getMillisecondCounter() < 150000;
        if (!(justBooted && zh::platform::launchAtLogin())) window->show();
    }

    void shutdown() override {
        if (core && gCore) core->shutdown();
        gCore = nullptr;
        zh::app::gIntentCore = nullptr;
        tray.reset();
        window.reset();
        core.reset();
        lock.reset();
        juce::MenuBarModel::setMacMainMenu(nullptr);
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
    AppMenu appMenu;
    std::unique_ptr<zh::ui::Look> look;
    std::unique_ptr<juce::InterProcessLock> lock;
    std::unique_ptr<zh::app::Core> core;
    std::unique_ptr<zh::ui::MainWindow> window;
    std::unique_ptr<zh::ui::Tray> tray;
};

START_JUCE_APPLICATION(ZeroHijackApp)
