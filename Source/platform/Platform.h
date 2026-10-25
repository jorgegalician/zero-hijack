#pragma once

#include <functional>
#include <string>
#include <vector>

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

std::vector<AudioApp> runningAudioApps(const std::string& interfaceNeedle);

// Apps open right now that show in the Dock: candidates to pin in the volume list.
struct NamedApp { std::string name, bundleID; };
std::vector<NamedApp> regularApps();
// Name and bundle id of the app bundle at `path`; empty bundle id if it is not an app.
NamedApp appAt(const std::string& path);

// The app's icon as PNG, `px` pixels square; empty when the app cannot be found.
std::vector<unsigned char> appIconPNG(const std::string& bundleID, int px);

// Other audio routers that would capture the same audio (Audio Hijack, SoundSource, Loopback, ...).
std::vector<std::string> conflictingApps();

// Called when the user opens the app again while it is already running (Finder, Spotlight, `open`).
void setReopenHandler(std::function<void()> handler);

// True once macOS has announced a shutdown, restart or log-out; a quit request then must be honoured.
bool systemIsShuttingDown();

// Window chrome of the design: the title bar is transparent and the content (which draws its own title) extends under it.
void styleWindow(void* nativeView);

// Lets the window be moved from content that stands in for its title bar: call on mouse down there.
// A double click zooms the window, as the native title bar does.
void dragWindow(void* nativeView, bool doubleClick);

// Opens the Shortcuts app.
void openShortcutsApp();

bool launchAtLogin();
std::string setLaunchAtLogin(bool enabled);   // empty on success, otherwise a message

}  // namespace zh::platform
