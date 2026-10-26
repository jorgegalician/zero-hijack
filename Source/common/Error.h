#pragma once

#include <string>

namespace zh {

// What went wrong, as a code. Low-level modules (engine, driver link, chain, plugin host, HTTP server, platform) report
// these and never text: the UI maps a code to a message in the user's language, so nothing leaks across languages.
enum class Err : int {
    None = 0,
    NoDriver,            // the driver is not installed, or coreaudiod has not loaded it
    DriverNoReply,       // the driver is there but did not answer the attach: almost always an older version
    DriverOutdated,      // the driver answered and speaks another protocol version
    DriverBusy,          // another user's Zero Hijack owns the driver
    DriverRefused,       // the driver did not accept this app as its client
    DriverRate,          // the driver could not follow the interface's sample rate
    NoMemory,            // the shared block could not be created
    NoDevice,            // the output device is not there
    NoOutputs,           // the output device has no output channels
    IoProcFailed,        // AudioDeviceCreateIOProcID failed (detail: OSStatus)
    StartFailed,         // AudioDeviceStart failed (detail: OSStatus)
    SideRate,            // the unprocessed copy's device reports no sample rate
    SideNoPair,          // the unprocessed copy's device does not have that channel pair
    SideOpen,            // the unprocessed copy's device could not be opened or started
    PluginNotLoaded,
    PluginNoLayout,      // the plug-in accepts neither stereo nor mono
    PluginIntelOnly,     // the plug-in has no Apple Silicon code
    PluginLoad,          // the plug-in failed to load (detail: its own message)
    PluginRestore,
    PluginUnreadable,
    ChainMissing,        // detail: chain name
    ChainSave,           // detail: chain name
    PortOpen,            // the HTTP port could not be opened (detail: port and system message)
    SocketCreate,
    LoginItem,           // changing launch at login failed (detail: system message)
    CrashRecovered,      // the app quit unexpectedly last time
    SafeMode,            // detail: the plug-in that was blocked
    InstallFailed,       // installing or removing the driver failed (detail: system message)
    UnsupportedOS,
};

struct Error {
    Err code = Err::None;
    std::string detail;   // free-form extra (a name, an OSStatus); shown after the message, never translated

    Error() = default;
    Error(Err c, std::string d = {}) : code(c), detail(std::move(d)) {}
    explicit operator bool() const { return code != Err::None; }
    bool ok() const { return code == Err::None; }
};

}  // namespace zh
