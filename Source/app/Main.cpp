#include <juce_gui_extra/juce_gui_extra.h>
#include <dispatch/dispatch.h>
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
int gCrashFd = -1;   // opened at start-up: nothing may open or allocate inside the crash handler

// A crash leaves a one-line flag next to the app's data and then takes its normal course. Only async-signal-safe calls
// are made here (write, signal, raise): CoreAudio, allocation and file APIs inside a signal handler can deadlock. The
// handler is installed with SA_RESETHAND, so raising the signal again reaches the system's default action and macOS
// writes its crash report (~/Library/Logs/DiagnosticReports). Putting the system's output back is not done here any
// more: the driver hides itself when the app is gone, which makes macOS move the output to a real device.
void crashHandler(int sig, siginfo_t*, void*) {
    if (gCrashFd >= 0) {
        char msg[] = "signal 00\n";
        msg[7] = char('0' + (sig / 10) % 10);
        msg[8] = char('0' + sig % 10);
        [[maybe_unused]] const ssize_t n = ::write(gCrashFd, msg, sizeof msg - 1);
        ::fsync(gCrashFd);
    }
    ::signal(sig, SIG_DFL);
    ::raise(sig);
}

void installCrashFlag(const juce::File& file) {
    gCrashFd = ::open(file.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    struct sigaction sa {};
    sa.sa_sigaction = crashHandler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP}) ::sigaction(sig, &sa, nullptr);
}

// SIGTERM, SIGINT and SIGHUP are handled as ordinary events on a dispatch source instead of inside a signal handler:
// they quit the app the normal way (which puts the system output back), with a hard exit if that takes too long.
std::vector<dispatch_source_t> gSignalSources;
void installTerminationHandlers() {
    for (int sig : {SIGTERM, SIGINT, SIGHUP}) {
        ::signal(sig, SIG_IGN);
        dispatch_source_t src = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, uintptr_t(sig), 0, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0));
        dispatch_source_set_event_handler(src, ^{
            dispatch_async(dispatch_get_main_queue(), ^{
                if (gCore) gCore->emergencyRestore();
                zh::app::Core::markerFile().deleteFile();   // a deliberate termination is not a crash
                if (auto* app = juce::JUCEApplicationBase::getInstance()) app->systemRequestedQuit();
            });
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ _exit(0); });
        });
        dispatch_resume(src);
        gSignalSources.push_back(src);
    }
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

        zh::decimalSeparator() = zh::platform::decimalSeparator();
        if (args.size() >= 2 && args[0] == "--set-login") {
            // For scripts and tests: turn launch at login (and the relaunch-after-crash agent) on or off, then leave.
            const auto e = zh::platform::setLaunchAtLogin(args[1] == "on");
            std::fprintf(stderr, "%s\n", e ? ("error: " + e.detail).c_str() : (zh::platform::launchAtLogin() ? "launch at login: on" : "launch at login: off"));
            setApplicationReturnValue(e ? 1 : 0);
            quit();
            return;
        }

        look = std::make_unique<zh::ui::Look>();
        juce::LookAndFeel::setDefaultLookAndFeel(look.get());   // menu-bar menus and alerts use the same theme

        if (args.size() >= 2 && args[0] == "--preview") {
            // Offline rendering of the UI with demo data: no engine, no HTTP, no settings touched.
            if (juce::SystemStats::getEnvironmentVariable("ZH_PREVIEW_THEME", {}) == "light") {
                zh::ui::pal::setLight(true);
                look->refreshColours();
            }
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
        installTerminationHandlers();
        zh::app::Core::markerFile().getParentDirectory().createDirectory();
        installCrashFlag(zh::app::Core::markerFile().getSiblingFile("last-crash.txt"));
        core->onTheme = [this](bool light) {
            zh::ui::pal::setLight(light);
            look->refreshColours();
            for (int i = 0; i < juce::Desktop::getInstance().getNumComponents(); ++i) {
                auto* c = juce::Desktop::getInstance().getComponent(i);
                if (auto* peer = c->getPeer()) zh::platform::styleWindow(peer->getNativeHandle(), light, zh::ui::pal::bg.getARGB());
                if (auto* dw = dynamic_cast<juce::DocumentWindow*>(c)) dw->setBackgroundColour(zh::ui::pal::bg);
                c->sendLookAndFeelChange();
                c->repaint();
            }
        };
        core->start();
        zh::app::gIntentCore = core.get();
        window = std::make_unique<zh::ui::MainWindow>(*core);
        tray = std::make_unique<zh::ui::Tray>(*core, [this] { window->show(); }, [this] { window->showAbout(); }, [this] { quit(); });
        core->trayDump = [this] { return tray ? tray->currentTitles() : std::vector<std::string>(); };
        core->applyThemeNow();
        window->onVisible = [this](bool v) { core->windowVisible = v; };
        core->onWindowRequest = [this](bool show) { if (show) window->show(); else window->setVisible(false); };
        zh::platform::setReopenHandler([this] { if (window) window->show(); });   // clicking the app again brings the window back
        {
            juce::PopupMenu extra;
            extra.addItem(zh::tr("about_zero_hijack_d62a"), [this] { window->showAbout(); });
            extra.addSeparator();
            juce::PopupMenu::Item settings(zh::tr("settings_fdaa"));
            settings.setAction([this] { window->showSettings(); });
            settings.shortcutKeyDescription = juce::String::fromUTF8("\xe2\x8c\x98,");
            extra.addItem(std::move(settings));
            juce::MenuBarModel::setMacMainMenu(&appMenu, &extra);
        }
        // Started by the system at login: stay in the menu bar. Started by hand: show the window. A first run always shows it.
        if (!(zh::platform::launchedAtLogin() && !core->firstRun())) window->show();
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

    // Quit (app menu, ⌘Q, Dock, the menu-bar panel) really quits. Closing the window only hides it: the app keeps
    // processing audio from the menu bar.
    void systemRequestedQuit() override { quit(); }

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
