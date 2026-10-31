#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

#include "app/Core.h"
#include "platform/StatusItem.h"
#include "ui/Look.h"

namespace zh::ui {

// "1,50 ms" for a number of samples at a sample rate (decimal separator of the interface language).
juce::String fmtMs(double samples, double rate);

class MainComponent;
class SettingsWindow;

// Hides a window and, once the event that closed it has unwound, drops its native peer. A hidden peer keeps Retina-size
// IOSurface / Metal backing stores alive (about 90 MB per window); show() adds it to the desktop again.
inline void releaseWindow(juce::DocumentWindow& w) {
    w.setVisible(false);
    juce::MessageManager::callAsync([s = juce::Component::SafePointer<juce::DocumentWindow>(&w)] {
        if (s && !s->isVisible()) s->removeFromDesktop();
    });
}

// "Acerca de Zero Hijack".
class AboutWindow : public juce::DocumentWindow {
public:
    AboutWindow();
    void closeButtonPressed() override { releaseWindow(*this); }
    void show();
};

// Settings in their own window, one page per section.
class SettingsWindow : public juce::DocumentWindow {
public:
    enum Page { General, Audio, Listen, Meters, Shortcuts, Interface, Advanced };
    explicit SettingsWindow(app::Core& c);
    void closeButtonPressed() override { releaseWindow(*this); }
    void show(int page = -1);
    void snapshot(const juce::File& dir);   // every page to PNG (offline preview)
};

// Every route of the app as a matrix: inputs down the side, outputs across the top.
class MatrixWindow : public juce::DocumentWindow {
public:
    explicit MatrixWindow(app::Core& c);
    void closeButtonPressed() override { releaseWindow(*this); }
    void show();
    void snapshot(const juce::File& dir);
};

class MainWindow : public juce::DocumentWindow {
public:
    explicit MainWindow(app::Core& c);
    ~MainWindow() override;
    void closeButtonPressed() override { releaseWindow(*this); }   // the app lives in the menu bar; only its menu quits it
    std::function<void(bool)> onVisible;
    void visibilityChanged() override;
    void show();
    void showSettings(int page = -1);
    void showAbout();
    void showMatrix();
    void snapshot(const juce::File& dir);   // offline preview: every view of the app to PNG files in `dir`

private:
    app::Core& core;
    std::unique_ptr<SettingsWindow> settings;
    std::unique_ptr<AboutWindow> about;
    std::unique_ptr<MatrixWindow> matrix;
};

// Menu-bar item and its panel: status, bypass, chains, plugins, pinned apps and listening.
class Tray {
public:
    Tray(app::Core& c, std::function<void()> showWindow, std::function<void()> showAbout, std::function<void()> quit);
    ~Tray();
    std::vector<std::string> currentTitles() const;   // what the panel shows, for /status diagnostics
    static void snapshot(app::Core& c, const juce::File& file);

private:
    class Panel;
    void toggle(int x, int y, int w, int h);
    void hide(bool evenIfPinned = false);
    void reposition();
    void setPinned(bool on);
    bool pinned = false;   // the panel stays open when clicking elsewhere
    app::Core& core;
    juce::Rectangle<int> anchor;
    std::function<void()> showWindow, showAbout, quit;
    std::unique_ptr<platform::StatusItem> item;
    juce::String shownDevice;   // whose symbol the menu-bar icon shows
    std::unique_ptr<juce::Timer> iconTimer;
    static constexpr int kIconMs = 80;   // the bars have 12 steps: 12 Hz shows all of them
    float iconLevel[2] = {};
    int iconIdle = 0;
    void animateIcon();
    std::unique_ptr<Panel> panel;
    std::unique_ptr<juce::Timer> titleTimer;
};

}  // namespace zh::ui
