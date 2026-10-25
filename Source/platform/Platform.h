#pragma once

#include <functional>
#include <string>
#include <vector>

namespace zh::platform {

// An app that is currently producing audio, and where that audio is going.
struct AudioApp {
    int pid = 0;
    std::string name;
    std::string bundleID;
    bool viaDriver = false;      // plays into Zero Hijack: goes through the chain
    bool viaInterface = false;   // plays straight into the audio interface: bypasses the chain
    std::string otherDevice;     // any other output device name (built-in speakers, HDMI, ...)
};

std::vector<AudioApp> runningAudioApps(const std::string& interfaceNeedle);

// Other audio routers that would capture the same audio (Audio Hijack, SoundSource, Loopback, ...).
std::vector<std::string> conflictingApps();

// Called when the user opens the app again while it is already running (Finder, Spotlight, `open`).
void setReopenHandler(std::function<void()> handler);

// True once macOS has announced a shutdown, restart or log-out; a quit request then must be honoured.
bool systemIsShuttingDown();

bool launchAtLogin();
std::string setLaunchAtLogin(bool enabled);   // empty on success, otherwise a message

}  // namespace zh::platform
