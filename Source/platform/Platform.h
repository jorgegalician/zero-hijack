#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/Error.h"

namespace zh::platform {

// An app that is currently producing audio, and where that audio is going.
struct AudioApp {
    int pid = 0;
    std::vector<int> pids;       // every process of the app that plays audio (helpers included)
    std::string name;
    std::string bundleID;        // of the app itself, also when the audio comes from one of its helpers
    bool viaDriver = false;      // plays into Zero Hijack: goes through the chain
    bool viaInterface = false;   // plays straight into the audio interface: bypasses the chain
    std::string otherDevice;     // any other output device name (built-in speakers, HDMI, ...)
};

// `interfaceUID`: the UID of the output device the chain plays through (the audio of apps that bypass Zero Hijack and go
// straight to it is reported as `viaInterface`).
std::vector<AudioApp> runningAudioApps(const std::string& interfaceUID);

// A light tick on a Force Touch trackpad (the system setting decides whether it is felt). For a detent, not for every event.
void hapticTick();

// The "Reduce motion" accessibility setting of macOS.
bool reduceMotion();

// Apps open right now that show in the Dock: candidates to pin in the volume list.
struct NamedApp { std::string name, bundleID; };
std::vector<NamedApp> regularApps();
// Name and bundle id of the app bundle at `path`; empty bundle id if it is not an app.
NamedApp appAt(const std::string& path);

// The app's icon as PNG, `px` pixels square; empty when the app cannot be found.
std::vector<unsigned char> appIconPNG(const std::string& bundleID, int px);

// Tells (from any thread) when the answer of runningAudioApps() may have changed: a process appeared or went, started or
// stopped playing, or moved to another device. Notifications, not polling: one callback per change, a few per second at most.
class AudioAppsWatcher {
public:
    explicit AudioAppsWatcher(std::function<void()> changed);
    ~AudioAppsWatcher();
    AudioAppsWatcher(const AudioAppsWatcher&) = delete;
    AudioAppsWatcher& operator=(const AudioAppsWatcher&) = delete;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

// Calls `changed` on the main thread when an application launches or quits (for conflictingApps()).
void watchAppLaunches(std::function<void()> changed);

// Other audio routers that would capture the same audio (Audio Hijack, SoundSource, Loopback, ...).
std::vector<std::string> conflictingApps();

// Paired headphones and speakers connected over Bluetooth right now. macOS makes an output device of them only once
// something asks to play through them (AirPods taken out of the case connect without one), so Core Audio may not list
// them yet. The address is written "34-0e-22-c3-d3-94"; the UIDs of their Core Audio devices start with it. Empty when
// Zero Hijack may not use Bluetooth.
struct BluetoothAudio { std::string address, name; };
std::vector<BluetoothAudio> connectedBluetoothAudio();
// Asks macOS to bring up the device's audio connection: its output device appears in Core Audio once it is up.
void connectBluetoothAudio(const std::string& address);

// In-ear detection of AirPods and other Bluetooth headphones, read from their Core Audio device (custom properties 'iede'
// and 'iesb'). Empty when the device has no in-ear detection or it is switched off.
struct InEarStatus { bool bothIn = false; };
std::optional<InEarStatus> inEarStatus(const std::string& deviceUID);

// Pause or resume the Now Playing app, as the AirPods do when a bud comes out. False if the system did not accept the command.
bool sendMediaCommand(bool play);

// Called when the user opens the app again while it is already running (Finder, Spotlight, `open`).
void setReopenHandler(std::function<void()> handler);

// True once macOS has announced a shutdown, restart or log-out; a quit request then must be honoured.
bool systemIsShuttingDown();

// Window chrome of the design: the title bar is transparent and the content (which draws its own title) extends under it.
// `barHeight`: the app's own title strip at the top of the window, in points. The close, minimise and zoom buttons are moved to
// sit in the middle of it and start at the same left margin as the content (the system puts them 7 pt from the corner).
void styleWindow(void* nativeView, unsigned backgroundARGB, int barHeight = 44);

// Lets the window be moved from content that stands in for its title bar: call on mouse down there.
// A double click zooms the window, as the native title bar does.
void dragWindow(void* nativeView, bool doubleClick);

// Opens the Shortcuts app.
void openShortcutsApp();

// Launch at login. Enabled, it registers a login agent that also relaunches the app if it quits abnormally (a crash, a
// kill): a normal quit stays quit. Falls back to a plain login item if the agent cannot be registered.
bool launchAtLogin();
Error setLaunchAtLogin(bool enabled);

// True when this run was started by the system at login (not by the user opening the app).
bool launchedAtLogin();

// SHA-1 of the certificate this app is signed with, as 40 upper-case hex digits; empty for an ad-hoc or unsigned build.
std::string appSigningCertSHA1();

// Called when the Mac goes to sleep / wakes up.
void setPowerHandlers(std::function<void()> willSleep, std::function<void()> didWake);

// Architectures of the executable inside a bundle (plug-in, app): "arm64", "x86_64". Empty if it is not a bundle.
std::vector<std::string> bundleArchitectures(const std::string& path);

// The driver that travels inside the app (empty if this build has none) and what is installed on the system.
std::string bundledDriverPath();
std::string installedDriverVersion();   // "none" when absent

// Runs shell commands as root behind the system's administrator prompt. No error on success; a cancelled prompt is an error.
Error runAsAdministrator(const std::string& shellCommands);
void moveAppToTrash();

// Decimal separator of the user's region ("." or ","), thousands grouping excluded.
std::string decimalSeparator();

// Small HTTPS GET for the update check. The callback may run on any thread.
std::string updateManifestURL();   // "" when this build has none
void fetchText(const std::string& url, std::function<void(bool ok, const std::string& body)> done);

// Places a text on the pasteboard.
void copyToPasteboard(const std::string& text);

// Opens the folder holding the system's crash reports for Zero Hijack.
void revealCrashReports();

}  // namespace zh::platform
