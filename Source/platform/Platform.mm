#include "Platform.h"

#import <AppKit/AppKit.h>
#import <CoreAudio/CoreAudio.h>
#import <ServiceManagement/ServiceManagement.h>
#import <objc/runtime.h>

#include <atomic>

#include <libproc.h>
#include <unistd.h>

#include <algorithm>
#include <map>

namespace zh::platform {

namespace {

template <typename T>
bool getProp(AudioObjectID obj, AudioObjectPropertySelector sel, T& out,
             AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    AudioObjectPropertyAddress a{sel, scope, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, &out) == noErr;
}

std::string cfToStd(CFStringRef s) {
    if (!s) return {};
    char buf[512] = {};
    CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8);
    return buf;
}

std::string stringProp(AudioObjectID obj, AudioObjectPropertySelector sel) {
    CFStringRef s = nullptr;
    if (!getProp(obj, sel, s) || !s) return {};
    std::string r = cfToStd(s);
    CFRelease(s);
    return r;
}

std::vector<AudioObjectID> idList(AudioObjectID obj, AudioObjectPropertySelector sel,
                                  AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
    AudioObjectPropertyAddress a{sel, scope, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(obj, &a, 0, nullptr, &size) != noErr || size == 0) return {};
    std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
    AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, ids.data());
    return ids;
}

}  // namespace

namespace {

// Name shown to the user for a process, and the bundle id of the app it belongs to. Audio is often produced by a
// helper (Brave, Chrome, Electron apps) that has no app of its own, so the helper is attributed to the app that
// contains it.
std::string displayName(pid_t pid, const std::string& bundleID, std::string& appBundle) {
    appBundle = bundleID;
    @autoreleasepool {
        const bool helper = bundleID.find(".helper") != std::string::npos;
        NSRunningApplication* r = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
        if (r.localizedName && !helper) return r.localizedName.UTF8String;

        // The app whose bundle id is the longest prefix of the helper's id.
        NSString* want = [NSString stringWithUTF8String:bundleID.c_str()];
        NSRunningApplication* best = nil;
        for (NSRunningApplication* a in NSWorkspace.sharedWorkspace.runningApplications) {
            NSString* id = a.bundleIdentifier;
            if (!id.length || a.activationPolicy == NSApplicationActivationPolicyProhibited) continue;
            if ([want hasPrefix:[id stringByAppendingString:@"."]] && (!best || id.length > best.bundleIdentifier.length)) best = a;
        }
        if (best.localizedName) {
            appBundle = best.bundleIdentifier.UTF8String;
            return best.localizedName.UTF8String;
        }

        // Fall back to the first ".app" in the executable's path.
        char path[PROC_PIDPATHINFO_MAXSIZE] = {};
        if (proc_pidpath(pid, path, sizeof path) > 0) {
            std::string p = path;
            auto end = p.find(".app/");
            if (end != std::string::npos) {
                auto start = p.rfind('/', end);
                return p.substr(start == std::string::npos ? 0 : start + 1, end - (start == std::string::npos ? 0 : start + 1));
            }
        }
        if (r.localizedName) return r.localizedName.UTF8String;
    }
    char short_name[64] = {};
    if (proc_name(pid, short_name, sizeof short_name) > 0) return short_name;   // command-line tools such as afplay
    return bundleID.empty() ? "pid " + std::to_string(pid) : bundleID;
}

}  // namespace

std::vector<AudioApp> runningAudioApps(const std::string& interfaceNeedle) {
    std::map<std::string, AudioApp> byName;   // several helper processes of one app become one entry
    const pid_t self = getpid();
    for (AudioObjectID proc : idList(kAudioObjectSystemObject, kAudioHardwarePropertyProcessObjectList)) {
        UInt32 runningOut = 0, runningIn = 0;
        if (!getProp(proc, kAudioProcessPropertyIsRunningOutput, runningOut) || !runningOut) continue;
        getProp(proc, kAudioProcessPropertyIsRunningInput, runningIn);
        pid_t pid = 0;
        getProp(proc, kAudioProcessPropertyPID, pid);
        const std::string ownBundle = stringProp(proc, kAudioProcessPropertyBundleID);
        if (pid == self || ownBundle == "com.zerohijack.app") continue;   // our playback into the interface is the chain itself

        bool toDriver = false, toInterface = false;
        std::string other;
        for (AudioObjectID dev : idList(proc, kAudioProcessPropertyDevices, kAudioObjectPropertyScopeOutput)) {
            const std::string uid = stringProp(dev, kAudioDevicePropertyDeviceUID);
            const std::string name = stringProp(dev, kAudioObjectPropertyName);
            if (uid == "com.zerohijack.device") toDriver = true;
            else if (!interfaceNeedle.empty() && name.find(interfaceNeedle) != std::string::npos) toInterface = true;
            else if (!name.empty()) other = name;
        }
        // CoreAudio lists every device a process has open, inputs included: a DAW that records from the interface
        // and plays into Zero Hijack lists both. When Zero Hijack is there, the interface is taken as its input.
        if (toDriver && runningIn) toInterface = false;

        AudioApp app;
        app.pid = pid;
        app.pids = {pid};
        app.name = displayName(pid, ownBundle, app.bundleID);
        app.viaDriver = toDriver;
        app.viaInterface = toInterface;
        app.otherDevice = other;
        auto it = byName.find(app.name);
        if (it == byName.end()) {
            byName[app.name] = app;
        } else {
            it->second.pids.push_back(pid);
            if (app.bundleID != ownBundle || it->second.bundleID.empty()) it->second.bundleID = app.bundleID;
            it->second.viaDriver = it->second.viaDriver || app.viaDriver;
            it->second.viaInterface = it->second.viaInterface || app.viaInterface;
            if (it->second.otherDevice.empty()) it->second.otherDevice = app.otherDevice;
        }
    }
    std::vector<AudioApp> apps;
    for (auto& [name, app] : byName) apps.push_back(std::move(app));
    return apps;
}

std::vector<NamedApp> regularApps() {
    std::vector<NamedApp> out;
    @autoreleasepool {
        for (NSRunningApplication* a in NSWorkspace.sharedWorkspace.runningApplications) {
            if (a.activationPolicy != NSApplicationActivationPolicyRegular || !a.localizedName || !a.bundleIdentifier) continue;
            if ([a.bundleIdentifier isEqualToString:@"com.zerohijack.app"]) continue;
            out.push_back({a.localizedName.UTF8String, a.bundleIdentifier.UTF8String});
        }
    }
    std::sort(out.begin(), out.end(), [](const NamedApp& x, const NamedApp& y) { return strcasecmp(x.name.c_str(), y.name.c_str()) < 0; });
    return out;
}

NamedApp appAt(const std::string& path) {
    NamedApp a;
    @autoreleasepool {
        NSBundle* b = [NSBundle bundleWithPath:[NSString stringWithUTF8String:path.c_str()]];
        if (!b.bundleIdentifier) return a;
        a.bundleID = b.bundleIdentifier.UTF8String;
        NSString* name = [NSFileManager.defaultManager displayNameAtPath:b.bundlePath];
        if ([name hasSuffix:@".app"]) name = [name stringByDeletingPathExtension];
        a.name = name.UTF8String;
    }
    return a;
}

std::vector<unsigned char> appIconPNG(const std::string& bundleID, int px) {
    std::vector<unsigned char> out;
    if (bundleID.empty()) return out;
    @autoreleasepool {
        NSURL* url = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:[NSString stringWithUTF8String:bundleID.c_str()]];
        if (!url) return out;
        NSImage* icon = [NSWorkspace.sharedWorkspace iconForFile:url.path];
        NSBitmapImageRep* rep = [[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:px pixelsHigh:px bitsPerSample:8
                                                                   samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
                                                                       bytesPerRow:0 bitsPerPixel:0] autorelease];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        [icon drawInRect:NSMakeRect(0, 0, px, px) fromRect:NSZeroRect operation:NSCompositingOperationCopy fraction:1.0];
        [NSGraphicsContext restoreGraphicsState];
        NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        out.assign(static_cast<const unsigned char*>(png.bytes), static_cast<const unsigned char*>(png.bytes) + png.length);
    }
    return out;
}

std::vector<std::string> conflictingApps() {
    static const char* const ids[][2] = {
        {"com.rogueamoeba.audiohijack", "Audio Hijack"}, {"com.rogueamoeba.soundsource", "SoundSource"},
        {"com.rogueamoeba.loopback", "Loopback"},        {"com.existential.audiodevice.BlackHole", "BlackHole"},
        {"com.GroundControl.Soundflower", "Soundflower"}};
    std::vector<std::string> found;
    @autoreleasepool {
        for (NSRunningApplication* a in NSWorkspace.sharedWorkspace.runningApplications) {
            for (auto& id : ids)
                if ([a.bundleIdentifier isEqualToString:[NSString stringWithUTF8String:id[0]]]) found.push_back(id[1]);
        }
    }
    return found;
}

namespace {
std::atomic<bool> gShuttingDown{false};
std::function<void()> gReopen;
}  // namespace

bool systemIsShuttingDown() { return gShuttingDown.load(); }

// JUCE's application delegate does not implement the "reopen" event, so the method is added to it at run time.
void setReopenHandler(std::function<void()> handler) {
    gReopen = std::move(handler);
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        id delegate = NSApp.delegate;
        if (delegate) {
            SEL sel = @selector(applicationShouldHandleReopen:hasVisibleWindows:);
            IMP imp = imp_implementationWithBlock(^BOOL(id, NSApplication*, BOOL) {
                if (gReopen) gReopen();
                return YES;
            });
            class_addMethod([delegate class], sel, imp, "c@:@c");
        }
        [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceWillPowerOffNotification
                                                                    object:nil
                                                                     queue:nil
                                                                usingBlock:^(NSNotification*) { gShuttingDown = true; }];
    });
}

void styleWindow(void* nativeView) {
    NSView* view = static_cast<NSView*>(nativeView);
    NSWindow* w = view.window;
    if (!w) return;
    w.titlebarAppearsTransparent = YES;
    w.titleVisibility = NSWindowTitleHidden;
    w.styleMask |= NSWindowStyleMaskFullSizeContentView;
    w.backgroundColor = [NSColor colorWithSRGBRed:0x0e / 255.0 green:0x10 / 255.0 blue:0x13 / 255.0 alpha:1.0];
    w.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
}

void dragWindow(void* nativeView, bool doubleClick) {
    NSWindow* w = static_cast<NSView*>(nativeView).window;
    NSEvent* e = NSApp.currentEvent;
    if (!w || !e) return;
    if (doubleClick) [w performZoom:nil];
    else if (e.type == NSEventTypeLeftMouseDown) [w performWindowDragWithEvent:e];
}

void openShortcutsApp() {
    NSURL* url = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:@"com.apple.shortcuts"];
    if (url) [NSWorkspace.sharedWorkspace openApplicationAtURL:url configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
}

bool launchAtLogin() { return SMAppService.mainAppService.status == SMAppServiceStatusEnabled; }

std::string setLaunchAtLogin(bool enabled) {
    NSError* error = nil;
    BOOL ok = enabled ? [SMAppService.mainAppService registerAndReturnError:&error]
                      : [SMAppService.mainAppService unregisterAndReturnError:&error];
    if (ok) return {};
    return error ? error.localizedDescription.UTF8String : "no se pudo cambiar el arranque con el sistema";
}

}  // namespace zh::platform
