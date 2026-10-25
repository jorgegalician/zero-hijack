#include "StatusItem.h"

#import <AppKit/AppKit.h>

// Receives the menu's "about to open" and item clicks.
@interface ZHStatusMenuTarget : NSObject <NSMenuDelegate>
@property(nonatomic, assign) zh::platform::StatusItem::Builder* builder;
@property(nonatomic, assign) std::vector<std::function<void()>>* actions;
@property(nonatomic, weak) NSMenu* rootMenu;
- (void)fire:(NSMenuItem*)sender;
- (void)fill:(NSMenu*)menu with:(const std::vector<zh::platform::MenuEntry>&)entries;
@end

@implementation ZHStatusMenuTarget
- (void)fill:(NSMenu*)menu with:(const std::vector<zh::platform::MenuEntry>&)entries {
    for (auto& e : entries) {
        if (e.separator) {
            [menu addItem:[NSMenuItem separatorItem]];
            continue;
        }
        NSString* title = [NSString stringWithUTF8String:e.title.c_str()];
        if (!e.children.empty()) {
            NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
            NSMenu* sub = [[NSMenu alloc] initWithTitle:title];
            sub.autoenablesItems = NO;
            [self fill:sub with:e.children];
            item.submenu = sub;
            [menu addItem:item];
            continue;
        }
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:e.action ? @selector(fire:) : nil keyEquivalent:@""];
        item.target = self;
        item.tag = NSInteger(self.actions->size());
        self.actions->push_back(e.action);
        item.enabled = e.enabled && e.action != nullptr;
        item.state = e.checked ? NSControlStateValueOn : NSControlStateValueOff;
        [menu addItem:item];
    }
}
- (void)menuNeedsUpdate:(NSMenu*)menu {
    if (menu != self.rootMenu) return;   // submenus are filled together with the root
    [menu removeAllItems];
    self.actions->clear();
    [self fill:menu with:(*self.builder)()];
}
- (void)fire:(NSMenuItem*)sender {
    const size_t i = size_t(sender.tag);
    if (i < self.actions->size() && (*self.actions)[i]) {
        auto action = (*self.actions)[i];   // the menu is rebuilt on the next open; keep this call self-contained
        action();
    }
}
@end

namespace zh::platform {

struct StatusItem::Impl {
    Builder builder;
    std::vector<std::function<void()>> actions;
    NSStatusItem* item = nil;
    NSMenu* menu = nil;
    ZHStatusMenuTarget* target = nil;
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

StatusItem::StatusItem(Builder builder) : impl(std::make_unique<Impl>()) {
    impl->builder = std::move(builder);
    impl->target = [ZHStatusMenuTarget new];
    impl->target.builder = &impl->builder;
    impl->target.actions = &impl->actions;

    impl->item = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    impl->item.button.image = makeIcon();
    impl->item.button.toolTip = @"Zero Hijack";
    impl->item.autosaveName = @"com.zerohijack.statusitem";   // menu-bar managers (Bartender, Ice) remember it
    impl->item.visible = YES;

    impl->menu = [[NSMenu alloc] initWithTitle:@"Zero Hijack"];
    impl->menu.delegate = impl->target;
    impl->menu.autoenablesItems = NO;
    impl->target.rootMenu = impl->menu;
    [impl->target menuNeedsUpdate:impl->menu];   // never empty, even before the first open
    impl->item.menu = impl->menu;
}

StatusItem::~StatusItem() {
    if (impl->item) [NSStatusBar.systemStatusBar removeStatusItem:impl->item];
}

std::vector<std::string> StatusItem::currentTitles() const {
    std::vector<std::string> titles;
    std::function<void(const std::vector<MenuEntry>&, const std::string&)> walk = [&](const std::vector<MenuEntry>& entries, const std::string& indent) {
        for (auto& e : entries) {
            titles.push_back(e.separator ? "---" : indent + (e.checked ? "✓ " : "") + e.title + (e.children.empty() ? "" : " ▸"));
            walk(e.children, indent + "    ");
        }
    };
    walk(impl->builder(), "");
    return titles;
}

}  // namespace zh::platform
