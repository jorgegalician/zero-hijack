#pragma once

#include <functional>
#include <memory>
#include <string>

namespace zh::platform {

// A native menu-bar item that opens the app's own panel instead of a menu.
class StatusItem {
public:
    // Called on a click with the item's frame in top-left-origin screen coordinates (JUCE's).
    using ClickHandler = std::function<void(int x, int y, int w, int h)>;
    explicit StatusItem(ClickHandler onClick);
    ~StatusItem();

    // Short text next to the icon (the added latency); empty shows the icon alone.
    void setTitle(const std::string& title);

    // While a panel is shown, a click anywhere outside the app calls `onOutside` once.
    void watchOutsideClicks(std::function<void()> onOutside);
    void stopWatching();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}  // namespace zh::platform
