#include "StatusItem.h"

#import <AppKit/AppKit.h>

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
};

namespace {
// Five level bars, drawn as a template image so macOS tints it for light and dark menu bars.
NSImage* makeIcon() {
    NSImage* image = [NSImage imageWithSize:NSMakeSize(18, 18) flipped:NO drawingHandler:^BOOL(NSRect) {
        const CGFloat heights[5] = {5, 11, 15, 10, 6};
        [[NSColor blackColor] setFill];
        for (int i = 0; i < 5; ++i) {
            NSBezierPath* bar = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(1.5 + i * 3.4, 9 - heights[i] / 2, 2.2, heights[i])
                                                                xRadius:1.1 yRadius:1.1];
            [bar fill];
        }
        return YES;
    }];
    [image setTemplate:YES];
    return image;
}
}  // namespace

StatusItem::StatusItem(ClickHandler onClick) : impl(std::make_unique<Impl>()) {
    impl->handler = std::move(onClick);
    impl->target = [ZHStatusTarget new];
    impl->target.handler = &impl->handler;

    impl->item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    impl->item.button.image = makeIcon();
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
