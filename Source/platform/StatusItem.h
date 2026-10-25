#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace zh::platform {

struct MenuEntry {
    std::string title;
    bool enabled = true;
    bool checked = false;
    bool separator = false;
    std::function<void()> action;   // runs on the main thread
    std::vector<MenuEntry> children;   // when not empty this entry opens a submenu
};

// A native menu-bar item. The menu is rebuilt by `builder` every time it is about to open, so it always shows
// the current state.
class StatusItem {
public:
    using Builder = std::function<std::vector<MenuEntry>()>;
    explicit StatusItem(Builder builder);
    ~StatusItem();

    // Titles the menu would show right now (diagnostics).
    std::vector<std::string> currentTitles() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}  // namespace zh::platform
