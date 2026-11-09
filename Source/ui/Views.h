#pragma once
#include <map>

#include <set>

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
    juce::ToggleButton fixBuffer;
    juce::TextButton install, start, later;
    juce::StringArray devices;
    bool installing = false;
    juce::Rectangle<int> driverRow, deviceRow, bufferRow, footArea;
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

// The console (docs/DESIGN.md §4): header with the scene and Bypass all, a channel strip per endpoint, footer.
class ConsoleView : public juce::Component, private juce::Timer {
public:
    explicit ConsoleView(app::Core& c);
    ~ConsoleView() override;
    std::function<void()> onSettings;
    std::function<void()> onMatrix;                                 // the routing matrix window
    std::function<void(int strip)> onOpen;                          // a strip's header was clicked: open its drawer
    std::function<void(const juce::String& owner)> onAddPlugin;    // the strip's + : add to that chain
    bool preview = false;                                           // offline render: demo levels
    std::set<juce::String> openApps;                                // System drawer: apps showing their plug-ins
    int drawerScroll = 0;                                           // the drawer scrolls when it is taller than the window
    bool mini = false;                                              // the menu bar's mini console (docs/DESIGN.md §5)
    static constexpr int kMiniHeight = 470;
    // The menu bar lists the apps playing through System above the strips: a label, then one row each (fader and stereo meter).
    static constexpr int kMiniAppsLabel = 26, kMiniAppH = 36, kMiniMaxApps = 4;
    int miniHeight() const;   // kMiniHeight plus the Apps list
    int headerInset = 16;                                           // left padding of the header (the window's buttons)
    int bannerSpace = 0;                                            // room under the header for the window's banners
    std::function<void(bool twice)> onDragWindow;                   // a press on the header's empty part
    // A latency figure is hovered (pin false) or clicked (pin true): the breakdown for that endpoint's plug-ins, under
    // `screenArea`. onLatencyLeave: the pointer left it (a pinned card stays).
    std::function<void(juce::Rectangle<int> screenArea, const std::vector<app::SlotView>& slots, int parts, bool pin)> onLatency;   // parts: 1 driver, 2 buffer, 4 output device (0: only the plug-ins)
    std::function<void()> onLatencyLeave;
    std::function<void(const juce::String& apps)> onRoutingHelp;   // the System drawer's footnote action
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void rebuild();                                                 // re-read the endpoints from Core
    void timerTick() { timerCallback(); }                           // offline render: advance the meters
    void openDrawer(int strip);                                     // -1 closes it (×, Esc)
    bool keyPressed(const juce::KeyPress&) override;
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    bool dragging() const { return dragStrip >= 0 || dragApp.isNotEmpty() || dragRoute.isNotEmpty() || dragWidth; }

private:
    struct Strip;
    void timerCallback() override;
    juce::Rectangle<int> stripsArea() const;
    void paintHeader(juce::Graphics&, juce::Rectangle<int>);
    void paintStrip(juce::Graphics&, Strip&, juce::Rectangle<int>);
    void paintFooter(juce::Graphics&, juce::Rectangle<int>);
    void paintCompact(juce::Graphics&, Strip&, juce::Rectangle<int>, bool selected);
    void paintMini(juce::Graphics&);
    void paintStatusNotice(juce::Graphics&, juce::Rectangle<int>);   // bypass / altered, inside the header so the strips stay put
    void paintMiniStrip(juce::Graphics&, Strip&, juce::Rectangle<int>, bool selected);
    void paintDrawer(juce::Graphics&, Strip&, juce::Rectangle<int>);
    int section(juce::Graphics&, juce::Rectangle<int>& area, const juce::String& label, int height, int labelDrop = 0);   // label column + hairline; returns content x
    int problemCount() const;
    void toggleMute(Strip&);
    void showSceneMenu();
    void showAddOutputMenu();
    void showAddInputMenu();
    void showSourceMenu(const juce::String& inputName);
    // The device row above the strips (docs/DESIGN.md §4.2): main input; main output, its secondaries and their +.
    void paintDevices(juce::Graphics&, juce::Rectangle<int> row, int inputsEnd, int outputsX, int outputsEnd);
    void showMainDeviceMenu(bool output);
    void showAddSecondaryMenu();
    void showSecondaryMenu(const juce::String& uid, juce::Rectangle<int> at);
    juce::Rectangle<int> mainInputHit, mainOutputHit, addSecondaryHit;
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> secondaryHits;   // device UID → its name in the row
    void showFooterMenu();
    void resetMeasurements(Strip&);
    void startPluginMatch(int id);
    void startChainMatch(bool main, std::vector<int> slotIds);
    void pollMatch();
    void stopMatch();
    bool matching() const { return matchOn; }
    bool slotCanMatch(int id) const;
    juce::String matchReadout() const;
    bool matchingStrip(const Strip&) const;
    bool measuringSlot(int id) const { return matchOn && !matchChain && id == matchSlot; }
    void meterScale(int& floorDb, int& topDb) const;
    float meterPos(float lin) const;

    app::Core& core;
    std::vector<Strip> strips;
    juce::Rectangle<int> scenePicker, bypassButton, settingsButton, matrixButton, addInput, addOutput;
    int dragStrip = -1;
    int open = -1;   // strip whose drawer is open
    juce::Rectangle<int> backToFull, drawerLatency, drawerFader, routeHelp, toMicRow, toMixRow, drawerTitle, footerHit, dropoutsHit, drawerReadout;
    juce::String footerRateBuffer, footerDropouts;   // the footer text as last painted, for the accessibility layer
    juce::Rectangle<int> sourceHit;   // the Source dropdown in the input drawer
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> routeFaders, routeConnects;
    std::map<juce::String, juce::String> routeLabels;   // what each send fader is called, for VoiceOver
    juce::String dragRoute;
    juce::String outsideNames;
    bool dragDrawerFader = false;
    int drawerContentH = 0;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    float inLufs = -200.f;   // System loudness, for the Δ meter
    int hoveredLatency = -2;   // strip index whose latency is under the pointer; -2 none
    int hoveredSlot = 0;       // plug-in row under the pointer; 0 is none. Preview paints Pro-L 2 until the pointer moves
    int latencyAt(juce::Point<int>) const;   // the Altered banner's way out
    juce::Rectangle<int> drawerClose, drawerMute, drawerBypass, drawerKeys, drawerAdd, drawerRemove;
    struct ListenHit { juce::String name, label; juce::Rectangle<int> r; bool on = false; };
    std::vector<ListenHit> listenHits;   // the Listen segments as last painted
    std::vector<std::pair<int, juce::Rectangle<int>>> drawerChecks, drawerNames, drawerMore;   // slot id → check / name / ⋯
    void showSlotMenu(int id, juce::Rectangle<int> at);
    void showRouteMenu(int strip, juce::Rectangle<int> at);
    void showChainMenu(int strip, juce::Rectangle<int> at);
    std::vector<std::pair<juce::String, juce::Rectangle<int>>> appChevrons, appAdds, appFaders, appMutes;
    struct AppPin { juce::String key, name, bundleID; bool pinned; juce::Rectangle<int> r; };
    std::vector<AppPin> appPins;           // each app row's pin: a pinned app stays listed while it is silent
    juce::Rectangle<int> pinAppHit;        // "+ Pin app" under the list
    std::unique_ptr<juce::FileChooser> appChooser;
    void showPinMenu();
    juce::String dragApp;                                           // the app whose row fader is being dragged     // app key → chevron / its "+ Add plug-in"   // slot id → check mark / name
    std::map<juce::String, app::AppPeak> appLevels;                 // linear left and right peak per app, sampled on the timer
    void stereoBars(juce::Graphics&, juce::Rectangle<int> area, float left, float right) const;   // two thin horizontal meters, L over R
    bool removable(const Strip&) const;
    bool renamable(const Strip&) const;
    static bool takesVolumeKeys(const Strip&);
    void toggleVolumeKeys(const Strip&);
    void zeroStrip(Strip&);
    void beginRename(int strip);
    void armRename(int strip);
    void commitRename();
    void cancelRename();
    juce::TextEditor nameEdit;
    DbEntry dbEntry;
    std::vector<DbEntry::Field> dbFields;   // the dB numbers painted beside faders, from the last paint
    void volumeField(const Strip& s, juce::Rectangle<int> r, float px);
    void routeField(const juce::String& key, juce::Rectangle<int> r);
    void appField(const juce::String& key, juce::Rectangle<int> r, float px);
    int wantRename = -1, renameIndex = -1;
    bool renaming = false;
    bool dragWidth = false, widthAll = false;
    int widthStrip = -1;     // the strip whose right edge is dragged (Option held: every strip)
    int stripWidth = 143;    // live value while an edge is dragged. The saved ones live in UiPrefs.
    int widthDragOrigin = 0;
    std::vector<int> stripWs;                                   // each strip's width from the last paint
    std::vector<std::pair<int, juce::Rectangle<int>>> stripEdges;   // strip index → the grab area on its right edge
    int edgeAt(juce::Point<int> p) const;
    int slotsExtra = 0;                     // plug-in slots added above the usual four when the fader section is shortened
    // Motion (docs/MOTION.md): value tweens toward a target, stepped by a 60 Hz timer that runs only while something moves.
    // With Reduce Motion on they jump to the target.
    struct Tween { float cur = 0.f, tgt = 0.f, inMs = 120.f, outMs = 90.f; unsigned seen = 0; };
    int faderRest = 0, faderFill = 0;   // what slots and fader share, and the fader's height at four slots (for the keyboard route)
    unsigned paintSerial = 0;   // counts paints, so a tween nobody asked about lately can be dropped
    std::map<juce::int64, Tween> tweens;
    static juce::int64 tweenKey(char tag, const juce::Rectangle<int>& r) {   // no string is built per paint
        return (juce::int64(tag) << 56) ^ (juce::int64(r.getX()) << 40) ^ (juce::int64(r.getY()) << 24) ^ (juce::int64(r.getWidth()) << 12) ^ juce::int64(r.getHeight());
    }
    float an(juce::int64 key, bool target, float inMs = 120.f, float outMs = 90.f);   // eased 0..1
    float hv(const juce::Rectangle<int>& r) { return an(tweenKey('h', r), hot(r), 100.f, 75.f); }
    void kickMotion();
    void stepMotion();
    struct MotionTimer : juce::Timer { std::function<void()> tick; void timerCallback() override { if (tick) tick(); } } motionTimer;
    double lastStepMs = 0, drawerStartMs = -1e9, closeStartMs = -1e9;
    juce::Image closeShot;
    int drawerSlideDir = 0;   // 0: slides down from above; +1 / -1: comes in from the right / left
    void paintContent(juce::Graphics&);
    std::map<juce::String, double> pulseStart;   // strip key → when a state began (altered, bypassed): one ring, 400 ms
    bool reduceMotion = false;
    // VoiceOver and keyboard: every painted control gets a transparent, focusable twin placed over it (rebuilt after paints).
    struct A11ySpec {
        juce::String name;
        int kind = 0;   // 0 button, 1 toggle, 2 slider
        juce::Rectangle<int> r;
        bool on = false;
        std::function<void()> press;
        std::function<double()> get;
        std::function<void(double)> set;
        double lo = 0, hi = 1, step = 1.0, fine = 0.1;
        juce::String unit = " dB";
        std::function<juce::String()> describe;   // read live: the numbers a painted readout shows
    };
    std::vector<A11ySpec> a11yShown;
    std::vector<std::unique_ptr<juce::Component>> a11yItems;
    bool a11yDirty = false;
    void collectA11y(std::vector<A11ySpec>& out);
    void syncA11y();
    void pressAt(juce::Point<int> p);
    void applyVolume(Strip& s, float db);
    void applyLevel(Strip& s, float level);   // a strip on a device with its own volume (Strip::ownLevel)
    static float faderPos(const Strip& s);
    static juce::String volumeText(const Strip& s);
    juce::Rectangle<int> drawVolume(juce::Graphics& g, const Strip& s, juce::Rectangle<int> r, float numPx, float unitPx, bool centred, int minX = 0);
    bool atUnity = false;       // the dragged fader sits on its 0 dB detent
    float snapUnity(float db, const juce::ModifierKeys& mods);
    void meterMarks(juce::Graphics& g, juce::Rectangle<int> meterBox, int x, int labelsFrom = -1) const;   // hairline scale beside a peak meter; labelsFrom: the left limit for dB numbers (none when -1)
    bool dragFader = false;                 // the line above the meters is dragged: the fader section's height
    int faderHeight = 0, faderDragOrigin = 0, faderLive = 0, faderMaxLive = 0;   // live value, where the drag began, the current height, the most that fits
    juce::Rectangle<int> faderHandleHit;
    juce::Point<int> hoverPos{-1, -1};      // the pointer, for the hover cues drawn in paint
    bool hot(const juce::Rectangle<int>& r) const { return !r.isEmpty() && r.contains(hoverPos); }
    bool clickableAt(juce::Point<int> p) const;
    void growWindowFor(int stripsTotal);
    int ticks = 0;
    // Loudness match. One at a time: a plug-in, the monitor chain, or another endpoint's chain.
    bool matchOn = false;
    bool matchChain = false;   // the whole chain, rather than one plug-in
    bool matchMain = false;    // the engine measures the monitor chain
    int matchSlot = -1;        // the plug-in, or the first slot of another chain
    int matchLast = -1;        // the last slot, when that chain has more than one
    int matchTicks = 0;
    float matchProgress = 0.f;
};

}  // namespace zh::ui
