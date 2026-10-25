#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

#include "app/Core.h"
#include "platform/StatusItem.h"
#include "ui/Look.h"

namespace zh::ui {

// "1,50 ms" for a number of samples at a sample rate (Spanish decimal comma throughout the UI).
juce::String fmtMs(double samples, double rate);

// Peak bars, peak readout (max since reset, click to clear) and LUFS-S for the signal entering and leaving the chain.
class Meters : public juce::Component, private juce::Timer {
public:
    explicit Meters(app::Core& c);
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    app::Core& core;
    float level[4] = {0, 0, 0, 0}, hold[4] = {0, 0, 0, 0};
    int holdAge[4] = {0, 0, 0, 0};
    float peakMax[2] = {0, 0};     // linear, per group (entrada, salida), max since click
    static constexpr int kMaxWin = 90;   // 3 s of timer ticks (30 Hz)
    float peakHist[2][kMaxWin] = {};     // per-tick peaks for the live difference
    int histPos = 0;
    float peakRecent[2] = {0, 0};        // max of the last diffWindowSeconds
    int rangeDb = 60;
    float lufs[2] = {-200.f, -200.f};
};

// Isolated listening: stereo component (mono, L, R, side) and frequency band, combinable, applied after the whole chain.
class ListenBar : public juce::Component, private juce::ChangeListener {
public:
    explicit ListenBar(app::Core& c);
    ~ListenBar() override;
    void resized() override;
    void paint(juce::Graphics&) override;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    struct Item { juce::TextButton button; juce::String key; bool isChannel; };
    app::Core& core;
    std::vector<std::unique_ptr<Item>> items;
    juce::TextButton normal;
    bool active = false;
};

// "Ajustes": interface, isolated-listening crossovers, meter behaviour and remote control.
class SettingsPanel : public juce::Component {
public:
    explicit SettingsPanel(app::Core& c);
    ~SettingsPanel() override;
    void resized() override;

private:
    class Page;
    juce::Viewport view;
    std::unique_ptr<Page> page;
};

// Coloured notes under the header: what needs the user's attention, and nothing when all is well.
class Banner : public juce::Component {
public:
    enum class Level { Info, Warn, Error };
    struct Message { Level level; juce::String text; };
    void setMessages(std::vector<Message> m);
    int preferredHeight() const { return messages.empty() ? 0 : int(messages.size()) * 24 + 16; }
    void paint(juce::Graphics&) override;

private:
    std::vector<Message> messages;
};

class ChainPanel : public juce::Component, private juce::ListBoxModel, private juce::ChangeListener {
public:
    explicit ChainPanel(app::Core& c);
    ~ChainPanel() override;
    void resized() override;
    void paint(juce::Graphics&) override;

private:
    class Row;
    int getNumRows() override { return int(rows.size()); }
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow(int row, bool, juce::Component* existing) override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void showAddMenu();

    app::Core& core;
    std::vector<app::SlotView> rows;
    juce::ListBox list;
    juce::TextButton add, refreshList, scanVst3;
    juce::Label scanStatus;
    juce::Rectangle<int> titleArea, emptyArea;
};

class PresetsPanel : public juce::Component, private juce::ListBoxModel, private juce::ChangeListener {
public:
    explicit PresetsPanel(app::Core& c);
    ~PresetsPanel() override;
    void resized() override;
    void paint(juce::Graphics&) override;

private:
    class Row;
    int getNumRows() override { return names.size(); }
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow(int row, bool, juce::Component* existing) override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;

    app::Core& core;
    juce::StringArray names;
    juce::ListBox list;
    juce::TextEditor nameField;
    juce::TextButton save;
    juce::Rectangle<int> emptyArea;
};

// Saved chains: plugins, order and exact settings, loaded together.
class ChainsPanel : public juce::Component, private juce::ListBoxModel, private juce::ChangeListener {
public:
    explicit ChainsPanel(app::Core& c);
    ~ChainsPanel() override;
    void resized() override;
    void paint(juce::Graphics&) override;

private:
    class Row;
    int getNumRows() override { return int(infos.size()); }
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow(int row, bool, juce::Component* existing) override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;

    app::Core& core;
    std::vector<app::ChainInfo> infos;
    juce::ListBox list;
    juce::TextEditor nameField;
    juce::TextButton save;
    juce::String loadStatus, current;
    bool modified = false;
    juce::Rectangle<int> emptyArea;
};

class StreamDeckPanel : public juce::Component, private juce::ListBoxModel, private juce::ChangeListener {
public:
    explicit StreamDeckPanel(app::Core& c);
    ~StreamDeckPanel() override;
    void resized() override;
    void paint(juce::Graphics&) override;

private:
    class Row;
    int getNumRows() override { return int(entries.size()); }
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow(int row, bool, juce::Component* existing) override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void rebuild();

    app::Core& core;
    std::vector<std::pair<juce::String, juce::String>> entries;   // label, url
    juce::ListBox list;
    juce::TextButton regenerate;
    juce::Rectangle<int> infoArea;
    bool serverOk = true;
    juce::String serverText;
};

class GraphPanel : public juce::Component, private juce::ChangeListener {
public:
    explicit GraphPanel(app::Core& c);
    ~GraphPanel() override;
    void resized() override;

private:
    class Canvas;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    app::Core& core;
    std::unique_ptr<Canvas> canvas;
    juce::Viewport viewport;
};

class MainComponent : public juce::Component, private juce::ChangeListener {
public:
    explicit MainComponent(app::Core& c);
    ~MainComponent() override;
    void resized() override;
    void paint(juce::Graphics&) override;
    void mouseUp(const juce::MouseEvent&) override;

    // Renders every tab of this component (not the screen) to PNG files in `dir`.
    void snapshotTabs(const juce::File& dir);

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void refresh();

    Look look;
    app::Core& core;
    Meters meters;
    Banner banner;
    ListenBar listen;
    juce::TabbedComponent tabs{juce::TabbedButtonBar::TabsAtTop};
    juce::TextButton useDriver;   // call to action, only shown while the system output is not Zero Hijack
    juce::TooltipWindow tooltip{this, 500};

    juce::String statusText;
    juce::Colour statusColour;
    struct Stat { juce::String caption, value; juce::Colour colour; };
    std::vector<Stat> stats;
    juce::Rectangle<int> headerArea;
    struct TipArea : juce::Component, juce::SettableTooltipClient {};
    TipArea cutsHit, driverHit;   // transparent button over the "cuts" figure: click to reset the counters
    static constexpr int kStatWidth = 128;
};

class MainWindow : public juce::DocumentWindow {
public:
    explicit MainWindow(app::Core& c);
    void closeButtonPressed() override { setVisible(false); }   // the app lives in the menu bar; only its menu quits it
    std::function<void(bool)> onVisible;
    void visibilityChanged() override { if (onVisible) onVisible(isVisible()); }
    void snapshotTabs(const juce::File& dir) { if (auto* m = dynamic_cast<MainComponent*>(getContentComponent())) m->snapshotTabs(dir); }
    void show();
};

// Menu-bar icon: status, per-plugin toggles, presets, show window, quit.
class Tray {
public:
    Tray(app::Core& c, std::function<void()> showWindow, std::function<void()> quit);
    std::vector<std::string> currentTitles() const { return item->currentTitles(); }

private:
    std::vector<platform::MenuEntry> buildMenu();
    app::Core& core;
    std::function<void()> showWindow, quit;
    std::unique_ptr<platform::StatusItem> item;
};

}  // namespace zh::ui
