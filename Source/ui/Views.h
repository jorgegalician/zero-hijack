#pragma once

// Pieces shared by the views of the UI (not part of the public interface).

#include "app/Core.h"
#include "app/Text.h"
#include "ui/Look.h"
#include "ui/Widgets.h"

namespace zh::ui {

// App icons by bundle id, rendered once.
juce::Image appIcon(const juce::String& bundleID, const juce::String& name);
void drawAppIcon(juce::Graphics& g, const juce::String& bundleID, const juce::String& name, juce::Rectangle<float> r);

// "−3,5 dB", "−∞ dB", "+2,0 dB"
juce::String fmtGain(float db, bool muted);
// "48 kHz"
juce::String fmtRate(double rate);

// First run: install the driver if it is missing, pick the output, choose the optional extras, and only then let Zero Hijack
// take over the system sound output. Covers the whole window until it is done.
class SetupSheet : public juce::Component {
public:
    explicit SetupSheet(app::Core& c);
    void refresh();   // the driver's state and the device list may have changed
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override {}   // modal: nothing behind it takes clicks

private:
    juce::Rectangle<int> card() const;
    bool driverReady() const;
    void finish(bool takeOver);

    app::Core& core;
    juce::ComboBox device;
    juce::ToggleButton rawCopy, fixBuffer;
    juce::TextButton install, start, later;
    juce::StringArray devices;
    bool installing = false;
    juce::Rectangle<int> driverRow, deviceRow, rawRow, bufferRow, footArea;
};

// Adds a plugin from the installed list: a dialog over the main window.
class PluginBrowser : public juce::Component, private juce::TextEditor::Listener {
public:
    PluginBrowser(app::Core& c, int afterSlot, juce::String appKey = {}, juce::String appName = {});   // appKey: into that app's own chain
    ~PluginBrowser() override;
    std::function<void()> onClose;
    void paint(juce::Graphics&) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void visibilityChanged() override;

private:
    class Row;
    class List;
    void textEditorTextChanged(juce::TextEditor&) override;
    void refilter();
    void refreshList();
    void addSelected(bool afterSelected);
    juce::Rectangle<int> dialog() const;
    juce::String hintText() const;
    juce::String countText() const;

    app::Core& core;
    int afterSlot;
    juce::String appKey, appName;
    juce::TextEditor search;
    juce::TextButton chipAll, chipAU, chipVST3, scan, refresh, close;
    std::unique_ptr<List> list;
    juce::Array<juce::PluginDescription> all, shown;
    juce::String format;          // "" all, "AudioUnit", "VST3"
    juce::String group = "all";   // all | recent | fav | maker:<name>
    std::vector<std::pair<juce::String, int>> makers;
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> navRects;
    int selected = 0;
    juce::String scanText;
    juce::Rectangle<int> searchBox, footArea, navArea, headerArea;
};

}  // namespace zh::ui
