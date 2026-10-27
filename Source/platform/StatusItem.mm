#include "StatusItem.h"

#import <AppKit/AppKit.h>
#include <CoreAudio/CoreAudio.h>

#include <algorithm>
#include <array>
#include <vector>

// Receives the item's clicks.
@interface ZHStatusTarget : NSObject
@property(nonatomic, assign) zh::platform::StatusItem::ClickHandler* handler;
- (void)clicked:(NSStatusBarButton*)sender;
@end

@implementation ZHStatusTarget
- (void)clicked:(NSStatusBarButton*)sender {
    if (!self.handler || !*self.handler) return;
    NSRect r = [sender.window convertRectToScreen:[sender convertRect:sender.bounds toView:nil]];
    // Cocoa screens grow upwards from the bottom of the main screen; JUCE's grow downwards from its top.
    const CGFloat mainH = NSScreen.screens.firstObject.frame.size.height;
    (*self.handler)(int(r.origin.x), int(mainH - r.origin.y - r.size.height), int(r.size.width), int(r.size.height));
}
@end

namespace zh::platform {

struct StatusItem::Impl {
    ClickHandler handler;
    NSStatusItem* item = nil;
    ZHStatusTarget* target = nil;
    id monitor = nil;
    std::function<void()> onOutside;
    std::string symbol = "-";
    NSImage* symbolImage = nil;   // the configured SF Symbol for `symbol`, built once per device
    float levels[2] = {};
    bool hasLevels = false;
};

namespace {
// Two level-meter bars (left, right) standing on a common baseline (not a centred waveform).
void drawBars(CGFloat x, const CGFloat* heights) {
    for (int i = 0; i < 2; ++i) {
        // The full-height track, faint (the image is a template: alpha becomes a lighter shade of the menu-bar tint).
        [[NSColor colorWithWhite:0 alpha:0.28] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x + 2 + i * 6, 2, 4, 14) xRadius:1 yRadius:1] fill];
        [[NSColor blackColor] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x + 2 + i * 6, 2, 4, heights[i]) xRadius:1 yRadius:1] fill];
    }
}

// Level bars and, when known, the device's symbol, drawn as a template image so macOS tints it for light and
// dark menu bars.
NSImage* symbolImageFor(const std::string& symbolName) {
    if (symbolName.empty()) return nil;
    NSImage* sym = [NSImage imageWithSystemSymbolName:[NSString stringWithUTF8String:symbolName.c_str()] accessibilityDescription:nil];
    return [sym imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:13 weight:NSFontWeightMedium]];
}

NSImage* makeIcon(NSImage* sym, const float* levels) {
    std::array<CGFloat, 2> heights{10, 14};
    if (levels)
        for (size_t i = 0; i < 2; ++i) heights[i] = 3 + 11 * std::clamp(CGFloat(levels[int(i)]), CGFloat(0), CGFloat(1));
    const CGFloat symW = sym ? sym.size.width : 0, symH = sym ? sym.size.height : 0;
    const CGFloat w = 14 + (sym ? symW + 3 : 0);
    NSImage* image = [NSImage imageWithSize:NSMakeSize(w, 18) flipped:NO drawingHandler:^BOOL(NSRect) {
        drawBars(0, heights.data());
        if (sym) [sym drawInRect:NSMakeRect(17, (18 - symH) / 2, symW, symH)];
        return YES;
    }];
    [image setTemplate:YES];
    return image;
}

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

// SF Symbol for an output device, from its name and how it is connected. Anything unrecognised gets speakers.
std::string symbolFor(const std::string& name) {
    UInt32 transport = 0;
    AudioObjectPropertyAddress a{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size) == noErr) {
        std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
        AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data());
        for (auto id : ids) {
            CFStringRef cf = nullptr;
            UInt32 s = sizeof cf;
            AudioObjectPropertyAddress n{kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
            if (AudioObjectGetPropertyData(id, &n, 0, nullptr, &s, &cf) != noErr || !cf) continue;
            const bool match = name == [(__bridge NSString*)cf UTF8String];
            CFRelease(cf);
            if (!match) continue;
            AudioObjectPropertyAddress t{kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
            s = sizeof transport;
            AudioObjectGetPropertyData(id, &t, 0, nullptr, &s, &transport);
            break;
        }
    }
    const std::string n = lower(name);
    auto has = [&](const char* k) { return n.find(k) != std::string::npos; };
    if (has("airpods max")) return "airpodsmax";
    if (has("airpods pro")) return "airpodspro";
    if (has("airpods")) return "airpods";
    if (has("beats")) return "beats.headphones";
    if (has("homepod")) return "homepod";
    if (transport == kAudioDeviceTransportTypeAirPlay) return "airplayaudio";
    if (transport == kAudioDeviceTransportTypeHDMI || transport == kAudioDeviceTransportTypeDisplayPort || has("display") || has("monitor"))
        return "display";
    if (transport == kAudioDeviceTransportTypeBluetooth || transport == kAudioDeviceTransportTypeBluetoothLE || has("headphones") ||
        has("auriculares") || has("headset"))
        return "headphones";
    if (transport == kAudioDeviceTransportTypeBuiltIn) return "laptopcomputer";
    return "hifispeaker.2";
}
}  // namespace

StatusItem::StatusItem(ClickHandler onClick) : impl(std::make_unique<Impl>()) {
    impl->handler = std::move(onClick);
    impl->target = [ZHStatusTarget new];
    impl->target.handler = &impl->handler;

    impl->item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    impl->item.button.image = makeIcon(nil, nullptr);
    impl->item.button.imagePosition = NSImageLeading;
    impl->item.button.toolTip = @"Zero Hijack";
    impl->item.button.target = impl->target;
    impl->item.button.action = @selector(clicked:);
    [impl->item.button sendActionOn:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown];
    impl->item.autosaveName = @"com.zerohijack.statusitem";   // menu-bar managers (Bartender, Ice) remember it
    impl->item.visible = YES;
}

StatusItem::~StatusItem() {
    stopWatching();
    if (impl->item) [NSStatusBar.systemStatusBar removeStatusItem:impl->item];
}

void StatusItem::setTitle(const std::string& title) {
    NSString* t = [NSString stringWithUTF8String:title.c_str()];
    if ([impl->item.button.title isEqualToString:t]) return;
    NSFont* f = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightSemibold];
    impl->item.button.attributedTitle = [[NSAttributedString alloc] initWithString:t.length ? [@" " stringByAppendingString:t] : @""
                                                                        attributes:@{NSFontAttributeName : f}];
}

void StatusItem::setDevice(const std::string& name) {
    const std::string sym = name.empty() ? std::string() : symbolFor(name);
    if (sym == impl->symbol) return;
    impl->symbol = sym;
    impl->symbolImage = symbolImageFor(sym == "-" ? std::string() : sym);
    impl->item.button.image = makeIcon(impl->symbolImage, impl->hasLevels ? impl->levels : nullptr);
}

void StatusItem::setLevels(const float* levels) {
    if (!levels && !impl->hasLevels) return;
    if (levels && impl->hasLevels && std::equal(levels, levels + 2, impl->levels)) return;
    impl->hasLevels = levels != nullptr;
    if (levels) std::copy(levels, levels + 2, impl->levels);
    impl->item.button.image = makeIcon(impl->symbolImage, levels);
}

void StatusItem::watchOutsideClicks(std::function<void()> onOutside) {
    stopWatching();
    impl->onOutside = std::move(onOutside);
    Impl* p = impl.get();
    impl->monitor = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown
                                                           handler:^(NSEvent*) {
                                                               auto f = p->onOutside;
                                                               if (f) dispatch_async(dispatch_get_main_queue(), ^{ f(); });
                                                           }];
}

void StatusItem::stopWatching() {
    if (impl->monitor) [NSEvent removeMonitor:impl->monitor];
    impl->monitor = nil;
    impl->onOutside = nullptr;
}

}  // namespace zh::platform
