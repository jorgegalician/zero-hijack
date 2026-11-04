#include "Platform.h"

#import <AppKit/AppKit.h>
#import <CoreAudio/CoreAudio.h>
#import <ServiceManagement/ServiceManagement.h>
#import <Security/Security.h>
#import <CommonCrypto/CommonDigest.h>
#import <CoreBluetooth/CoreBluetooth.h>
#import <IOBluetooth/IOBluetooth.h>
#import <objc/runtime.h>

#include <atomic>
#include <dlfcn.h>

#include <libproc.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <set>

// Target of connectBluetoothAudio()'s asynchronous connection: there is nothing to do when it completes, the output
// device appearing in Core Audio is what tells.
@interface ZHBluetoothConnect : NSObject
@end
@implementation ZHBluetoothConnect
- (void)connectionComplete:(IOBluetoothDevice*)device status:(IOReturn)status {}
@end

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

std::vector<AudioApp> runningAudioApps(const std::string& interfaceUID) {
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
            if (uid == "com.zerohijack.device") toDriver = true;
            else if (!interfaceUID.empty() && uid == interfaceUID) toInterface = true;
            else if (const std::string name = stringProp(dev, kAudioObjectPropertyName); !name.empty()) other = name;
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

void hapticTick() {
    [[NSHapticFeedbackManager defaultPerformer] performFeedbackPattern:NSHapticFeedbackPatternAlignment
                                                       performanceTime:NSHapticFeedbackPerformanceTimeNow];
}

bool reduceMotion() {
    return [[NSWorkspace sharedWorkspace] accessibilityDisplayShouldReduceMotion];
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

struct AudioAppsWatcher::Impl {
    std::function<void()> changed;
    dispatch_queue_t queue = nullptr;
    std::set<AudioObjectID> watched;   // process objects with listeners; touched on `queue` only

    static OSStatus onEvent(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
        auto* i = static_cast<Impl*>(self);
        if (i->changed) i->changed();
        return noErr;
    }
    static OSStatus onListChange(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self) {
        auto* i = static_cast<Impl*>(self);
        dispatch_async(i->queue, ^{ i->resync(); });
        if (i->changed) i->changed();
        return noErr;
    }
    static constexpr AudioObjectPropertySelector kSels[2] = {kAudioProcessPropertyIsRunningOutput, kAudioProcessPropertyDevices};
    void listen(AudioObjectID proc, bool on) {
        for (auto sel : kSels) {
            AudioObjectPropertyAddress a{sel, sel == kAudioProcessPropertyDevices ? kAudioObjectPropertyScopeOutput : kAudioObjectPropertyScopeGlobal,
                                         kAudioObjectPropertyElementMain};
            if (on) AudioObjectAddPropertyListener(proc, &a, &Impl::onEvent, this);
            else AudioObjectRemovePropertyListener(proc, &a, &Impl::onEvent, this);
        }
    }
    void resync() {
        std::set<AudioObjectID> now;
        for (AudioObjectID p : idList(kAudioObjectSystemObject, kAudioHardwarePropertyProcessObjectList)) now.insert(p);
        for (auto p : now) if (!watched.count(p)) listen(p, true);
        for (auto p : watched) if (!now.count(p)) listen(p, false);
        watched = std::move(now);
    }
};

AudioAppsWatcher::AudioAppsWatcher(std::function<void()> changed) : impl(std::make_unique<Impl>()) {
    impl->changed = std::move(changed);
    impl->queue = dispatch_queue_create("com.zerohijack.apps-watcher", DISPATCH_QUEUE_SERIAL);
    AudioObjectPropertyAddress a{kAudioHardwarePropertyProcessObjectList, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectAddPropertyListener(kAudioObjectSystemObject, &a, &Impl::onListChange, impl.get());
    Impl* i = impl.get();
    dispatch_async(impl->queue, ^{ i->resync(); });
}

AudioAppsWatcher::~AudioAppsWatcher() {
    AudioObjectPropertyAddress a{kAudioHardwarePropertyProcessObjectList, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &a, &Impl::onListChange, impl.get());
    Impl* i = impl.get();
    dispatch_sync(impl->queue, ^{
        for (auto p : i->watched) i->listen(p, false);
        i->watched.clear();
    });
    i->changed = nullptr;
    dispatch_release(impl->queue);
}

void watchAppLaunches(std::function<void()> changed) {
    static std::function<void()> handler;
    handler = std::move(changed);
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        for (NSNotificationName name : {NSWorkspaceDidLaunchApplicationNotification, NSWorkspaceDidTerminateApplicationNotification})
            [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:name
                                                                        object:nil
                                                                         queue:NSOperationQueue.mainQueue
                                                                    usingBlock:^(NSNotification*) { if (handler) handler(); }];
    });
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

std::vector<BluetoothAudio> connectedBluetoothAudio() {
    std::vector<BluetoothAudio> out;
    // Denied, IOBluetooth answers nothing; not asked yet, the first call asks.
    const auto auth = CBManager.authorization;
    if (auth == CBManagerAuthorizationDenied || auth == CBManagerAuthorizationRestricted) return out;
    @autoreleasepool {
        for (IOBluetoothDevice* d in IOBluetoothDevice.pairedDevices)
            if (d.isConnected && d.deviceClassMajor == kBluetoothDeviceClassMajorAudio && d.addressString)
                out.push_back({d.addressString.UTF8String, d.name ? d.name.UTF8String : ""});
    }
    return out;
}

void connectBluetoothAudio(const std::string& address) {
    static ZHBluetoothConnect* target = [[ZHBluetoothConnect alloc] init];
    @autoreleasepool {
        IOBluetoothDevice* d = [IOBluetoothDevice deviceWithAddressString:[NSString stringWithUTF8String:address.c_str()]];
        [d openConnection:target];
    }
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

// The three window buttons, centred in a title strip `barH` tall and `left` points from the edge. The title bar view is made as
// tall as the strip, so the buttons can sit in its middle.
static void placeWindowButtons(NSWindow* w, CGFloat barH, CGFloat left) {
    NSButton* close = [w standardWindowButton:NSWindowCloseButton];
    NSButton* mini = [w standardWindowButton:NSWindowMiniaturizeButton];
    NSButton* zoom = [w standardWindowButton:NSWindowZoomButton];
    NSView* bar = close.superview;
    NSView* container = bar.superview;
    NSView* host = container.superview;
    if (!close || !mini || !zoom || !bar || !container || !host) return;
    container.frame = NSMakeRect(0, NSHeight(host.frame) - barH, NSWidth(host.frame), barH);
    bar.frame = container.bounds;
    const CGFloat gap = 20.0;
    const CGFloat y = (barH - NSHeight(close.frame)) / 2.0;
    int i = 0;
    for (NSButton* b in @[close, mini, zoom]) {
        [b setFrameOrigin:NSMakePoint(left + gap * i, y)];
        ++i;
    }
}

static char kButtonsInstalled;

void styleWindow(void* nativeView, unsigned argb, int barHeight) {
    NSView* view = static_cast<NSView*>(nativeView);
    NSWindow* w = view.window;
    if (!w) return;
    const CGFloat barH = barHeight, left = 18.0;
    if (!objc_getAssociatedObject(w, &kButtonsInstalled)) {
        objc_setAssociatedObject(w, &kButtonsInstalled, @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        // The system lays its buttons out again when the window is resized or leaves full screen: put them back.
        __unsafe_unretained NSWindow* ww = w;
        for (NSString* name in @[NSWindowDidResizeNotification, NSWindowDidExitFullScreenNotification, NSWindowDidEnterFullScreenNotification]) {
            [[NSNotificationCenter defaultCenter] addObserverForName:name object:w queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification*) {
                placeWindowButtons(ww, barH, left);
            }];
        }
    }
    w.titlebarAppearsTransparent = YES;
    w.titleVisibility = NSWindowTitleHidden;
    w.styleMask |= NSWindowStyleMaskFullSizeContentView;
    w.backgroundColor = [NSColor colorWithSRGBRed:((argb >> 16) & 0xff) / 255.0 green:((argb >> 8) & 0xff) / 255.0 blue:(argb & 0xff) / 255.0 alpha:1.0];
    w.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];   // the app is dark only
    placeWindowButtons(w, barH, left);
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

namespace {
constexpr NSString* kAgentPlist = @"com.zerohijack.app.agent.plist";
SMAppService* agentService() { return [SMAppService agentServiceWithPlistName:kAgentPlist]; }
}  // namespace

bool launchAtLogin() {
    return agentService().status == SMAppServiceStatusEnabled || SMAppService.mainAppService.status == SMAppServiceStatusEnabled;
}

Error setLaunchAtLogin(bool enabled) {
    NSError* error = nil;
    if (!enabled) {
        [agentService() unregisterAndReturnError:&error];
        error = nil;
        [SMAppService.mainAppService unregisterAndReturnError:&error];
        return {};
    }
    // The agent starts the app at login and starts it again if it dies. Registering it replaces the plain login item.
    if ([agentService() registerAndReturnError:&error]) {
        NSError* ignored = nil;
        [SMAppService.mainAppService unregisterAndReturnError:&ignored];
        return {};
    }
    const std::string agentFailure = error ? error.localizedDescription.UTF8String : "";
    error = nil;
    if ([SMAppService.mainAppService registerAndReturnError:&error]) return {};   // no crash relaunch, but it does start at login
    return Error{Err::LoginItem, error ? error.localizedDescription.UTF8String : agentFailure};
}

bool launchedAtLogin() {
    for (NSString* a in NSProcessInfo.processInfo.arguments)
        if ([a isEqualToString:@"--login"]) return true;
    // The system tells a login item's launch apart in the "open application" event (keyAELaunchedAsLogInItem).
    NSAppleEventDescriptor* ev = NSAppleEventManager.sharedAppleEventManager.currentAppleEvent;
    return [ev paramDescriptorForKeyword:keyAELaunchedAsLogInItem] != nil;
}

std::string appSigningCertSHA1() {
    std::string out;
    SecCodeRef self = nullptr;
    if (SecCodeCopySelf(kSecCSDefaultFlags, &self) != errSecSuccess) return out;
    SecStaticCodeRef staticCode = nullptr;
    CFDictionaryRef info = nullptr;
    if (SecCodeCopyStaticCode(self, kSecCSDefaultFlags, &staticCode) == errSecSuccess &&
        SecCodeCopySigningInformation(staticCode, kSecCSSigningInformation, &info) == errSecSuccess) {
        auto* certs = (CFArrayRef) CFDictionaryGetValue(info, kSecCodeInfoCertificates);   // leaf first
        if (certs && CFArrayGetCount(certs) > 0) {
            CFDataRef der = SecCertificateCopyData((SecCertificateRef) CFArrayGetValueAtIndex(certs, 0));
            unsigned char sha[CC_SHA1_DIGEST_LENGTH];
            CC_SHA1(CFDataGetBytePtr(der), CC_LONG(CFDataGetLength(der)), sha);
            CFRelease(der);
            static const char hex[] = "0123456789ABCDEF";
            for (unsigned char b : sha) { out += hex[b >> 4]; out += hex[b & 15]; }
        }
    }
    if (info) CFRelease(info);
    if (staticCode) CFRelease(staticCode);
    CFRelease(self);
    return out;
}

namespace {
std::function<void()> gWillSleep, gDidWake;
}

void setPowerHandlers(std::function<void()> willSleep, std::function<void()> didWake) {
    gWillSleep = std::move(willSleep);
    gDidWake = std::move(didWake);
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        auto* center = NSWorkspace.sharedWorkspace.notificationCenter;
        [center addObserverForName:NSWorkspaceWillSleepNotification object:nil queue:NSOperationQueue.mainQueue
                        usingBlock:^(NSNotification*) { if (gWillSleep) gWillSleep(); }];
        [center addObserverForName:NSWorkspaceDidWakeNotification object:nil queue:NSOperationQueue.mainQueue
                        usingBlock:^(NSNotification*) { if (gDidWake) gDidWake(); }];
    });
}

std::vector<std::string> bundleArchitectures(const std::string& path) {
    std::vector<std::string> out;
    @autoreleasepool {
        NSBundle* b = [NSBundle bundleWithPath:[NSString stringWithUTF8String:path.c_str()]];
        for (NSNumber* n in b.executableArchitectures) {
            switch (n.intValue) {
            case NSBundleExecutableArchitectureARM64: out.push_back("arm64"); break;
            case NSBundleExecutableArchitectureX86_64: out.push_back("x86_64"); break;
            default: out.push_back("other"); break;
            }
        }
    }
    return out;
}

std::string bundledDriverPath() {
    @autoreleasepool {
        NSString* p = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"ZeroHijack.driver"];
        return [NSFileManager.defaultManager fileExistsAtPath:p] ? p.UTF8String : "";
    }
}

std::string installedDriverVersion() {
    @autoreleasepool {
        NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:@"/Library/Audio/Plug-Ins/HAL/ZeroHijack.driver/Contents/Info.plist"];
        if (!info) return "none";
        return [NSString stringWithFormat:@"%@ (%@)", info[@"CFBundleShortVersionString"], info[@"CFBundleVersion"]].UTF8String;
    }
}

Error runAsAdministrator(const std::string& shellCommands) {
    @autoreleasepool {
        NSMutableString* escaped = [NSMutableString stringWithUTF8String:shellCommands.c_str()];
        [escaped replaceOccurrencesOfString:@"\\" withString:@"\\\\" options:0 range:NSMakeRange(0, escaped.length)];
        [escaped replaceOccurrencesOfString:@"\"" withString:@"\\\"" options:0 range:NSMakeRange(0, escaped.length)];
        NSString* src = [NSString stringWithFormat:@"do shell script \"%@\" with administrator privileges", escaped];
        NSDictionary* err = nil;
        NSAppleScript* script = [[NSAppleScript alloc] initWithSource:src];
        [script executeAndReturnError:&err];
        if (!err) return {};
        const int code = [err[NSAppleScriptErrorNumber] intValue];
        if (code == -128) return Error{Err::InstallFailed, "cancelled"};
        NSString* msg = err[NSAppleScriptErrorMessage];
        return Error{Err::InstallFailed, msg ? msg.UTF8String : "unknown error"};
    }
}

void moveAppToTrash() {
    @autoreleasepool {
        NSError* e = nil;
        [NSFileManager.defaultManager trashItemAtURL:NSBundle.mainBundle.bundleURL resultingItemURL:nil error:&e];
    }
}

std::string decimalSeparator() {
    @autoreleasepool {
        NSString* s = [NSLocale.currentLocale objectForKey:NSLocaleDecimalSeparator];
        return s.length ? s.UTF8String : ".";
    }
}

std::string updateManifestURL() {
#ifdef ZH_UPDATE_URL
    return ZH_UPDATE_URL;
#else
    return {};
#endif
}

void fetchText(const std::string& url, std::function<void(bool, const std::string&)> done) {
    @autoreleasepool {
        NSURL* u = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
        if (!u || ![u.scheme isEqualToString:@"https"]) { done(false, {}); return; }
        NSURLSessionConfiguration* cfg = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        cfg.timeoutIntervalForRequest = 10;
        cfg.HTTPCookieStorage = nil;
        NSURLSession* session = [NSURLSession sessionWithConfiguration:cfg];
        [[session dataTaskWithURL:u completionHandler:^(NSData* data, NSURLResponse* resp, NSError* err) {
            const bool ok = !err && data && [resp isKindOfClass:NSHTTPURLResponse.class] && ((NSHTTPURLResponse*) resp).statusCode == 200 && data.length < 64 * 1024;
            done(ok, ok ? std::string(static_cast<const char*>(data.bytes), data.length) : std::string());
        }] resume];
        [session finishTasksAndInvalidate];
    }
}

void copyToPasteboard(const std::string& text) {
    @autoreleasepool {
        [NSPasteboard.generalPasteboard clearContents];
        [NSPasteboard.generalPasteboard setString:[NSString stringWithUTF8String:text.c_str()] forType:NSPasteboardTypeString];
    }
}

void revealCrashReports() {
    @autoreleasepool {
        NSURL* dir = [NSURL fileURLWithPath:[NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs/DiagnosticReports"]];
        [NSWorkspace.sharedWorkspace openURL:dir];
    }
}

}  // namespace zh::platform

#include "Workgroup.h"

namespace juce { AudioWorkgroup makeRealAudioWorkgroup(os_workgroup_t handle); }   // JUCE's own factory (not in its public headers)

namespace zh::platform {
juce::AudioWorkgroup workgroupFromHandle(void* osWorkgroup) { return juce::makeRealAudioWorkgroup(static_cast<os_workgroup_t>(osWorkgroup)); }
std::optional<InEarStatus> inEarStatus(const std::string& deviceUID) {
    CFStringRef cf = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(deviceUID.data()), CFIndex(deviceUID.size()), kCFStringEncodingUTF8, false);
    if (!cf) return std::nullopt;
    AudioObjectID dev = kAudioObjectUnknown;
    AudioObjectPropertyAddress t{kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof dev;
    const OSStatus err = AudioObjectGetPropertyData(kAudioObjectSystemObject, &t, sizeof cf, &cf, &size, &dev);
    CFRelease(cf);
    if (err != noErr || dev == kAudioObjectUnknown) return std::nullopt;
    UInt32 enabled = 0;
    UInt32 status[2] = {0, 0};
    AudioObjectPropertyAddress ede{'iede', kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectPropertyAddress esb{'iesb', kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    size = sizeof enabled;
    if (AudioObjectGetPropertyData(dev, &ede, 0, nullptr, &size, &enabled) != noErr || enabled != 1) return std::nullopt;
    size = sizeof status;
    if (AudioObjectGetPropertyData(dev, &esb, 0, nullptr, &size, status) != noErr || size != sizeof status) return std::nullopt;
    return InEarStatus{status[0] == 1 && status[1] == 1};
}

// MediaRemote is private. Playing and pausing by command (not the play/pause key, which toggles) is the only way to act
// on the Now Playing app of the system; macOS 15.4 and later still accept it from apps without entitlements.
bool sendMediaCommand(bool play) {
    using Send = Boolean (*)(int, CFDictionaryRef);
    static Send send = [] {
        void* h = dlopen("/System/Library/PrivateFrameworks/MediaRemote.framework/MediaRemote", RTLD_NOW);
        return h ? reinterpret_cast<Send>(dlsym(h, "MRMediaRemoteSendCommand")) : nullptr;
    }();
    return send && send(play ? 0 : 1, nullptr);
}

}  // namespace zh::platform
