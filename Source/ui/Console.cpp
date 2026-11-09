// The main window's console (docs/DESIGN.md §4.1, §4.2, §4.4): a header with the scene and the global bypass, one channel
// strip per endpoint (inputs, then outputs) and a footer with the running format. Everything is painted here; the strip's
// hit areas are kept from the last paint so clicks land on what was drawn.
#include "Panels.h"
#include "Views.h"
#include "platform/Platform.h"

#include <array>
#include <cmath>
#include <set>
#include <tuple>

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {

constexpr int kCompactH = 118, kLabelW = 110, kRowH = 40;
constexpr int kScaleRoom = 10;   // extra room above a row whose fader shows dB numbers, so they clear the hairline above
constexpr int kStripDesign = 143, kStripMin = 112, kStripMax = 280;
// Everything in a strip except the fader section (header, route, chain, slots, latency, readout, keys), and the least that one keeps.
constexpr int kStripFixedH = 371, kFaderMin = 140, kStripBottomH = 91;   // the readout and keys under the fader section
constexpr int kHeaderH = 44, kDeviceRowH = 30, kFooterH = 38, kSlotH = 28, kSlots = 4, kMiniMargin = 22;
constexpr const char* kCheck = "M5 12.5l4.5 4.5L19 7.5";
constexpr const char* kTrash = "M4 7h16M10 11v6M14 11v6M5 7l1 13h12l1-13M9 7V4h6v3";
constexpr const char* kReload = "M20 11a8 8 0 1 0-2.3 5.7M20 4v7h-7";

float toDb(float lin) { return lin > 1e-6f ? 20.f * std::log10(lin) : -100.f; }

juce::String routeKey(const String& input, const String& dest) { return "route:" + input + "\t" + dest; }
bool splitRoute(const String& key, String& input, String& dest) {
    if (!key.startsWith("route:")) return false;
    const auto rest = key.substring(6);
    const int tab = rest.indexOfChar('\t');
    if (tab < 0) return false;
    input = rest.substring(0, tab);
    dest = rest.substring(tab + 1);
    return true;
}
// The volume-keys glyph: a small keyboard, outlined, in `r`'s centre.
void keyboardGlyph(Graphics& g, juce::Rectangle<float> r, juce::Colour c) {
    const auto k = r.withSizeKeepingCentre(13.f, 9.f);
    g.setColour(c);
    g.drawRoundedRectangle(k.reduced(0.6f), 1.8f, 1.2f);
    for (int i = 0; i < 4; ++i) g.fillRect(k.getX() + 2.5f + 2.3f * float(i), k.getY() + 2.6f, 1.2f, 1.2f);
    g.fillRect(k.getX() + 4.f, k.getBottom() - 3.4f, k.getWidth() - 8.f, 1.2f);
}

void dots(Graphics& g, int x, int y, int w, juce::Colour c) {
    g.setColour(c);
    for (int dx = 0; dx < w; dx += 3) g.fillRect(x + dx, y, 1, 1);
}

// A vertical fader's own scale: hairlines at 0 (longer), -6, -12 and -24 dB on the fader law, starting at `x`. The meter
// beside it is linear in dB, so its marks do not fit the fader.
void vFaderMarks(Graphics& g, juce::Rectangle<int> track, int x) {
    for (const float db : {0.f, -6.f, -12.f, -24.f}) {
        const int y = track.getBottom() - int(float(track.getHeight()) * kSendLaw.pos(db));
        g.setColour(db == 0.f ? faint.withAlpha(0.7f) : fainter.withAlpha(0.7f));
        g.fillRect(x, y, db == 0.f ? 5 : 3, 1);
    }
}

void lamp(Graphics& g, juce::Rectangle<float> r, juce::Colour c, bool filled, bool diamond = false) {
    if (diamond) {
        juce::Path p;
        const auto cx = r.getCentreX(), cy = r.getCentreY(), h = r.getWidth() / 2.f + 0.5f;
        p.startNewSubPath(cx, cy - h); p.lineTo(cx + h, cy); p.lineTo(cx, cy + h); p.lineTo(cx - h, cy); p.closeSubPath();
        g.setColour(c);
        g.fillPath(p);
        return;
    }
    g.setColour(c);
    if (filled) g.fillRect(r);
    else g.drawRect(r, 1.2f);
}

}  // namespace

// ------------------------------------------------------------------ model

void ConsoleView::meterScale(int& floorDb, int& topDb) const {
    const auto m = core.meterSettings();
    floorDb = -std::max(1, m.rangeDb);
    topDb = m.topDb > floorDb ? m.topDb : floorDb + 6;
}

// Hairline marks at the meter's own steps (6, 12 or 18 dB, by its range), 0 dB a little longer. `x` is where the marks start.
void ConsoleView::meterMarks(Graphics& g, juce::Rectangle<int> box, int x, int labelsFrom) const {
    int floorDb, topDb;
    meterScale(floorDb, topDb);
    const int span = std::max(1, topDb - floorDb);
    const int step = span <= 36 ? 6 : (span <= 72 ? 12 : 18);
    for (int db = (floorDb / step) * step; db < topDb; db += step) {
        if (db <= floorDb) continue;
        const int y = box.getBottom() - int(float(box.getHeight()) * float(db - floorDb) / float(span));
        g.setColour(db == 0 ? faint.withAlpha(0.7f) : fainter.withAlpha(0.7f));
        g.fillRect(x, y, db == 0 ? 6 : 3, 1);
        if (labelsFrom >= 0 && x - 3 - labelsFrom >= 20) {   // the dB number, right-aligned against the mark, when the strip is wide enough
            g.setFont(fonts::mono(9.f));
            g.setColour(faint);
            g.drawText(String(db).replace("-", u8("−")), x - 3 - 24, y - 6, 24, 12, juce::Justification::centredRight);
        }
    }
}

float ConsoleView::meterPos(float lin) const {
    int floorDb, topDb;
    meterScale(floorDb, topDb);
    return juce::jlimit(0.f, 1.f, (toDb(lin) - float(floorDb)) / float(topDb - floorDb));
}

struct ConsoleView::Strip {
    enum Kind { System, Input, Main, Output } kind = Main;
    String name, device, deviceHead, deviceTail, route, chain, key;   // key: the chain owner ("" main, "in:…", "out:…")
    String routeLabel, routeValue, drawerLabel;
    String line1, line2;   // strip header: the audio interface, then the input or output on it
    std::vector<app::SlotView> slots;
    double latencyMs = 0, baseMs = 0;   // baseMs: what a bypassed strip still adds
    float peakL = 0, peakR = 0, volumeDb = 0;
    float maxPeakDb = -100.f, lufs = -200.f, holdL = 0, holdR = 0;
    // 3 s of max(L, R) at the 30 Hz timer. recentPeak is the loudest sample in the difference window.
    static constexpr int kHist = 90;
    std::array<float, kHist> hist{};
    int histPos = 0;
    int holdAgeL = 0, holdAgeR = 0;
    float recentPeak = 0.f;
    int channel = 0, meters = 2;
    bool mono = true;
    bool muted = false, altered = false, hasFader = true, showLufs = true, listenKey = false, bypassed = false;
    std::optional<float> ownLevel;   // the fader is the device's own volume (0..1), shown in %
    bool volumeKeys = false;         // the Mac volume keys move this strip (one strip at most)
    juce::Rectangle<int> lampHit;   // the state lamp: a click mutes the strip
    // Hit areas from the last paint.
    juce::Rectangle<int> header, fader, keyM, keyB, keyK, latency, routeHit, chainHit, readout;
    std::vector<std::pair<int, juce::Rectangle<int>>> checks;   // slot id → its check mark
    std::vector<std::pair<int, juce::Rectangle<int>>> names;    // slot id → the row's name: a click opens the plug-in
    int latencyParts = 7;   // what the latency card lists for this strip: 1 driver, 2 buffer, 4 the output device
    juce::Rectangle<int> add;
};


// A click at `p`, as if the mouse had done it: the keyboard and VoiceOver use the same code paths as the pointer.
void ConsoleView::pressAt(juce::Point<int> p) {
    const auto now = juce::Time::getCurrentTime();
    juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), p.toFloat(), juce::ModifierKeys(), 0.f, 0.f, 0.f, 0.f, 0.f, this, this, now,
                       p.toFloat(), now, 1, false);
    mouseDown(e);
    mouseUp(e);
}

// Faders catch on 0 dB: within half a dB of unity the value holds there and the trackpad ticks once as it lands.
// Hold Option to move through it.
float ConsoleView::snapUnity(float db, const juce::ModifierKeys& mods) {
    if (mods.isAltDown() || std::abs(db) >= 0.5f) { atUnity = false; return db; }
    if (!atUnity) { atUnity = true; platform::hapticTick(); }
    return 0.f;
}

// Where a strip's fader sits (0..1) and what its number says: the device's own volume in %, else dB on the fader law.
float ConsoleView::faderPos(const Strip& s) { return s.ownLevel ? *s.ownLevel : kSendLaw.pos(s.hasFader ? s.volumeDb : 0.f); }
String ConsoleView::volumeText(const Strip& s) { return s.ownLevel ? num(std::round(*s.ownLevel * 100.f), 0) : dbText(s.hasFader ? s.volumeDb : 0.f); }

// The volume number with its unit after it, small and faint like the latency's "ms", aligned right (or centred) in `r`.
// Returns where the number is, for the typed field.
// A number that would reach left of `minX` steps down in size until it fits.
juce::Rectangle<int> ConsoleView::drawVolume(Graphics& g, const Strip& s, juce::Rectangle<int> r, float numPx, float unitPx, bool centred, int minX) {
    const String n = volumeText(s);
    const String unit = s.ownLevel ? "%" : "dB";
    const auto unitFont = fonts::sans(unitPx, 500);
    const int uw = textWidth(unitFont, unit), gap = std::max(2, int(unitPx * 0.3f));
    auto numFont = fonts::mono(numPx, 300);
    while (numPx > 14.f && r.getRight() - (textWidth(numFont, n) + gap + uw) < minX) numFont = fonts::mono(numPx -= 1.f, 300);
    const int nw = textWidth(numFont, n);
    const int x = centred ? r.getCentreX() - (nw + gap + uw) / 2 : r.getRight() - (nw + gap + uw);
    g.setFont(numFont);
    g.setColour(s.muted ? dim : text);
    g.drawText(n, x, r.getY(), nw + 2, r.getHeight(), juce::Justification::centredLeft);
    g.setFont(unitFont);
    g.setColour(faint);
    const int base = int(numPx * 0.18f);   // sits on the number's baseline, not its centre
    g.drawText(unit, x + nw + gap, r.getY() + base, uw + 2, r.getHeight(), juce::Justification::centredLeft);
    return {x, r.getY(), nw, r.getHeight()};
}

void ConsoleView::applyLevel(Strip& s, float level) {
    s.ownLevel = juce::jlimit(0.f, 1.f, level);
    core.setOwnVolume(s.kind == Strip::Main ? String() : s.name, *s.ownLevel);
    repaint();
}

void ConsoleView::applyVolume(Strip& s, float db) {
    s.volumeDb = db;
    if (s.kind == Strip::Main) core.setMainGainDb(s.volumeDb);
    else if (s.kind == Strip::Output && s.key != "zh-mic") core.setOutputGainDb(s.name, s.volumeDb);
    else if (s.kind == Strip::Input) core.setInputGainDb(s.name, s.volumeDb);
    repaint();
}

// The painted dB numbers next to faders take a typed value: a click opens the field over the number.
void ConsoleView::volumeField(const Strip& s, juce::Rectangle<int> r, float px) {
    const auto kind = s.kind;
    const String name = s.name;
    auto find = [this, kind, name]() -> Strip* {
        for (auto& st : strips) if (st.kind == kind && st.name == name) return &st;
        return nullptr;
    };
    if (s.ownLevel) {
        dbFields.push_back({r, 0.f, 100.f, false, [find] { auto* st = find(); return st && st->ownLevel ? std::round(*st->ownLevel * 100.f) : 0.f; },
                            [this, find](float pct) { if (auto* st = find()) applyLevel(*st, pct / 100.f); }, px});
        return;
    }
    dbFields.push_back({r, -60.f, 6.f, true, [find] { auto* st = find(); return st ? st->volumeDb : 0.f; },
                        [this, find](float db) { if (auto* st = find()) { applyVolume(*st, db); core.broadcast(); } }, px});
}

void ConsoleView::routeField(const String& key, juce::Rectangle<int> r) {
    auto get = [this, key]() -> float {
        if (key.startsWith("sys:")) return core.systemSendDb(key.fromFirstOccurrenceOf(":", false, false));
        String input, dest;
        return splitRoute(key, input, dest) ? core.routeDb(input, dest) : 0.f;
    };
    auto set = [this, key](float db) {
        if (key.startsWith("sys:")) core.setSystemSendDb(key.fromFirstOccurrenceOf(":", false, false), db);
        else { String input, dest; if (splitRoute(key, input, dest)) core.setRouteDb(input, dest, db); }
        core.broadcast();
        repaint();
    };
    dbFields.push_back({r, -60.f, 6.f, true, get, set, 13.f});
}

void ConsoleView::appField(const String& key, juce::Rectangle<int> r, float px) {
    auto get = [this, key]() -> float {
        for (auto& a : core.appRows()) if (a.key == key) return a.muted ? -100.f : a.gainDb;
        return 0.f;
    };
    auto set = [this, key](float db) {
        for (auto& a : core.appRows()) if (a.key == key && a.muted) core.setAppMuted(key, false);
        core.setAppGain(key, db);
        repaint();
    };
    dbFields.push_back({r, kAppLaw.minDb, kAppLaw.maxDb, false, get, set, px});
}

void ConsoleView::collectA11y(std::vector<A11ySpec>& out) {
    out.clear();
    auto press = [this](juce::Rectangle<int> r) { return [this, r] { pressAt(r.getCentre()); }; };
    auto add = [&](const String& name, int kind, juce::Rectangle<int> r, bool on = false) {
        if (r.isEmpty() || name.isEmpty()) return;
        A11ySpec sp;
        sp.name = name;
        sp.kind = kind;
        sp.r = r;
        sp.on = on;
        sp.press = press(r);
        out.push_back(std::move(sp));
    };
    add(tr("a11y_scene") + ": " + (core.currentScene().isNotEmpty() ? core.currentScene() : tr("no_scene_6b0f")), 0, scenePicker);
    add(tr("bypass_0a5c"), 1, bypassButton, core.bypass());
    add(tr("matrix_title"), 0, matrixButton);
    add(tr("settings_257f"), 0, settingsButton);
    for (auto& s : strips) {
        const String who = s.name;
        add(tr("a11y_open") + " " + who, 0, s.header);
        add(tr("mute_3d6a") + " " + who, 1, s.keyM, s.muted);
        add(tr("bypass_0a5c") + " " + who, 1, s.keyB, s.bypassed);
        add(tr("volume_keys_9b2d") + " " + who, 1, s.keyK, s.volumeKeys);
        if (open < 0) {
            add(who + ": " + s.route, 0, s.routeHit);
            add(who + ": " + s.chain, 0, s.chainHit);
            add(tr("a11y_reset_peak") + ": " + who, 0, s.readout);
            if (!out.empty() && out.back().r == s.readout)
                out.back().describe = [this, kind = s.kind, who] {
                    for (auto& st : strips)
                        if (st.kind == kind && st.name == who)
                            return dbText(st.maxPeakDb) + " dB, " + (st.lufs > -100.f ? num(st.lufs, 1) : u8("—")) + " LUFS";
                    return String();
                };
        }
        for (auto& [id, r] : s.checks) {
            String nm = tr("plug_in_lc_3f2e");
            bool active = false;
            for (auto& v : s.slots) if (v.id == id) { nm = u8(v.name); active = v.active; }
            add(who + ": " + nm, 1, r, active);
        }
        for (auto& [id, r] : s.names) {
            String nm = tr("plug_in_lc_3f2e");
            for (auto& v : s.slots) if (v.id == id) nm = u8(v.name);
            add(tr("a11y_open") + " " + nm, 0, r);
        }
        add(tr("add_plug_in_a669") + ": " + who, 0, s.add);
        if (s.hasFader && !s.fader.isEmpty()) {
            A11ySpec sp;
            sp.name = tr("a11y_volume") + " " + who;
            sp.kind = 2;
            sp.r = s.fader;
            sp.lo = kSendLaw.db(0.f);
            sp.hi = kSendLaw.db(1.f);
            const auto kind = s.kind;
            const String name = s.name;
            sp.get = [this, kind, name]() -> double {
                for (auto& st : strips) if (st.kind == kind && st.name == name) return st.ownLevel ? std::round(*st.ownLevel * 100.0) : st.volumeDb;
                return 0.0;
            };
            sp.set = [this, kind, name](double v) {
                for (auto& st : strips)
                    if (st.kind == kind && st.name == name) { st.ownLevel ? applyLevel(st, float(v / 100.0)) : applyVolume(st, float(v)); break; }
            };
            if (s.ownLevel) { sp.lo = 0; sp.hi = 100; sp.unit = " %"; }
            out.push_back(std::move(sp));
        }
    }
    // The two sizes that are otherwise set by dragging: each strip's width, and where the fader section starts.
    if (!mini) {
        for (auto& [idx, r] : stripEdges) {
            if (size_t(idx) >= strips.size() || size_t(idx) >= stripWs.size()) continue;
            A11ySpec sp;
            const String nm = strips[size_t(idx)].name;
            sp.name = tr("a11y_strip_width") + " " + nm;
            sp.kind = 2;
            sp.r = r;
            sp.lo = kStripMin;
            sp.hi = kStripMax;
            sp.step = 8.0;
            sp.fine = 1.0;
            sp.unit = " px";
            sp.get = [this, idx]() -> double { return size_t(idx) < stripWs.size() ? double(stripWs[size_t(idx)]) : double(kStripDesign); };
            sp.set = [this, nm](double w) {
                auto prefs = core.uiPrefs();
                prefs.stripWidths[nm] = juce::jlimit(kStripMin, kStripMax, int(w));
                core.setUiPrefs(prefs);
                int total = 0;
                for (auto sw : stripWs) total += sw;
                growWindowFor(total + std::max(0, int(w) - kStripDesign));
                repaint();
            };
            out.push_back(std::move(sp));
        }
        if (!faderHandleHit.isEmpty() && faderMaxLive > kFaderMin) {
            A11ySpec sp;
            sp.name = tr("a11y_fader_height");
            sp.kind = 2;
            sp.r = faderHandleHit;
            sp.lo = kFaderMin;
            sp.hi = faderMaxLive;
            sp.step = kSlotH;   // a whole slot row at a time
            sp.fine = kSlotH;
            sp.unit = " px";
            sp.get = [this]() -> double { return double(faderLive); };
            sp.set = [this](double h) {
                auto prefs = core.uiPrefs();
                const int rows = (faderRest - int(h)) / kSlotH;
                prefs.faderHeight = rows == kSlots ? 0 : int(h);   // four slots is the default
                core.setUiPrefs(prefs);
                repaint();
            };
            out.push_back(std::move(sp));
        }
    }
    // Per-app volume (the System drawer and the menu-bar window share these faders).
    for (auto& [key, r] : appFaders) {
        String nm = key;
        for (auto& a : core.appRows()) if (a.key == key) nm = a.name;
        A11ySpec sp;
        sp.name = tr("a11y_volume") + " " + nm;
        sp.kind = 2;
        sp.r = r;
        sp.lo = app::Core::kAppMinDb;
        sp.hi = app::Core::kAppMaxDb;
        sp.get = [this, key]() -> double {
            for (auto& a : core.appRows()) if (a.key == key) return a.muted ? double(app::Core::kAppMinDb) : double(a.gainDb);
            return 0.0;
        };
        sp.set = [this, key](double db) {
            for (auto& a : core.appRows()) if (a.key == key && a.muted) core.setAppMuted(key, false);
            core.setAppGain(key, float(db));
            repaint();
        };
        if (!r.isEmpty()) out.push_back(std::move(sp));
    }
    add(tr("a11y_main_input") + ": " + (core.mainDevice(app::Core::Dir::Input).name.isNotEmpty() ? core.mainDevice(app::Core::Dir::Input).name : tr("no_input_3e71")), 0, mainInputHit);
    add(tr("a11y_main_output") + ": " + (core.mainOutputAway() ? core.preferredDevice() + u8(" · ") + tr("absent_77e0") : core.mainDevice(app::Core::Dir::Output).name), 0, mainOutputHit);
    for (auto& [uid, r] : secondaryHits)
        for (auto& d : core.secondaryDevices(app::Core::Dir::Output))
            if (d.uid == uid) add(tr("a11y_secondary_output") + ": " + d.name + (d.present ? String() : u8(" · ") + tr("absent_77e0")), 0, r);
    add(tr("a11y_add_secondary_output"), 0, addSecondaryHit);
    add(tr("a11y_add_input"), 0, addInput);
    add(tr("a11y_add_output"), 0, addOutput);
    if (open >= 0 && size_t(open) < strips.size()) {
        const String who = strips[size_t(open)].name;
        if (renamable(strips[size_t(open)])) add(tr("rename_4e18") + " " + who, 0, drawerTitle);
        if (!drawerFader.isEmpty()) {
            A11ySpec sp;
            sp.name = tr("a11y_volume") + " " + who;
            sp.kind = 2;
            sp.r = drawerFader;
            sp.lo = kSendLaw.db(0.f);
            sp.hi = kSendLaw.db(1.f);
            const auto kind = strips[size_t(open)].kind;
            sp.get = [this, kind, who]() -> double {
                for (auto& st : strips) if (st.kind == kind && st.name == who) return st.ownLevel ? std::round(*st.ownLevel * 100.0) : st.volumeDb;
                return 0.0;
            };
            sp.set = [this, kind, who](double v) {
                for (auto& st : strips)
                    if (st.kind == kind && st.name == who) { st.ownLevel ? applyLevel(st, float(v / 100.0)) : applyVolume(st, float(v)); break; }
            };
            if (strips[size_t(open)].ownLevel) { sp.lo = 0; sp.hi = 100; sp.unit = " %"; }
            out.push_back(std::move(sp));
        }
        for (auto& [k, r] : routeFaders) {
            A11ySpec sp;
            sp.name = tr("a11y_send") + ": " + (routeLabels.count(k) ? routeLabels[k] : k);
            sp.kind = 2;
            sp.r = r;
            sp.lo = -60.0;
            sp.hi = 6.0;
            sp.get = [this, k]() -> double {
                if (k.startsWith("sys:")) return double(core.systemSendDb(k.fromFirstOccurrenceOf(":", false, false)));
                String input, dest;
                return splitRoute(k, input, dest) ? double(core.routeDb(input, dest)) : 0.0;
            };
            sp.set = [this, k](double db) {
                if (k.startsWith("sys:")) core.setSystemSendDb(k.fromFirstOccurrenceOf(":", false, false), float(db));
                else { String input, dest; if (splitRoute(k, input, dest)) core.setRouteDb(input, dest, float(db)); }
                core.broadcast();
                repaint();
            };
            out.push_back(std::move(sp));
        }
        add(tr("mute_3d6a"), 1, drawerMute, strips[size_t(open)].muted);
        add(tr("bypass_0a5c"), 1, drawerBypass, strips[size_t(open)].bypassed);
        add(tr("volume_keys_9b2d"), 1, drawerKeys, strips[size_t(open)].volumeKeys);
        add(strips[size_t(open)].kind == Strip::Output ? tr("remove_output_4c8e") : tr("remove_input_2b5d"), 0, drawerRemove);
        add(tr("add_plug_in_a669"), 0, drawerAdd);
        add(tr("source_8e57"), 0, sourceHit);
        for (auto& [id, r] : drawerChecks) {
            String nm = tr("plug_in_lc_3f2e");
            bool active = false;
            for (auto& v : strips[size_t(open)].slots) if (v.id == id) { nm = u8(v.name); active = v.active; }
            add(nm, 1, r, active);
        }
        const auto rows = core.appRows();
        auto appName = [&](const String& key) { for (auto& a : rows) if (a.key == key) return a.name; return key; };
        for (auto& [k, r] : appMutes) add(tr("mute_3d6a") + " " + appName(k), 1, r);
        for (auto& [k, r] : appAdds) add(tr("add_plug_in_a669") + ": " + appName(k), 0, r);
        for (auto& pin : appPins) add(tr("pin_8a3e") + pin.name, 1, pin.r, pin.pinned);
        add(tr("pin_app_50fe"), 0, pinAppHit);
        for (auto& [k, r] : routeConnects) {
            String from, to;
            add(splitRoute(k, from, to) ? tr("a11y_send") + ": " + from + " → " + to : k, 1, r);
        }
        for (auto& h : listenHits) add(tr("listen_label") + ": " + h.label, 1, h.r, h.on);
    }
    add(tr("buffer_size_7b3e"), 0, footerHit);
    if (!out.empty() && out.back().r == footerHit) out.back().describe = [this] { return footerRateBuffer; };
    add(tr("a11y_reset_dropouts"), 0, dropoutsHit);
    if (!out.empty() && out.back().r == dropoutsHit) out.back().describe = [this] { return footerDropouts; };
}

void ConsoleView::syncA11y() {
    std::vector<A11ySpec> wanted;
    collectA11y(wanted);
    auto same = [](const A11ySpec& a, const A11ySpec& b) { return a.name == b.name && a.kind == b.kind && a.r == b.r && a.on == b.on; };
    if (wanted.size() == a11yShown.size() && std::equal(wanted.begin(), wanted.end(), a11yShown.begin(), same)) return;
    while (a11yItems.size() > wanted.size()) a11yItems.pop_back();
    while (a11yItems.size() < wanted.size()) {
        a11yItems.push_back(std::make_unique<A11yItem>());
        addAndMakeVisible(*a11yItems.back());
    }
    for (size_t i = 0; i < wanted.size(); ++i) {
        auto& item = static_cast<A11yItem&>(*a11yItems[i]);
        const auto& w = wanted[i];
        const bool rebuildHandler = item.kind != w.kind || item.getTitle() != w.name;
        item.kind = w.kind;
        item.on = w.on;
        item.press = w.press;
        item.get = w.get;
        item.set = w.set;
        item.describe = w.describe;
        item.lo = w.lo;
        item.hi = w.hi;
        item.step = w.step;
        item.fine = w.fine;
        item.unit = w.unit;
        item.setTitle(w.name);
        item.setExplicitFocusOrder(int(i) + 1);   // Tab follows the order VoiceOver reads: strip by strip
        item.setBounds(w.r);
        if (rebuildHandler) item.invalidateAccessibilityHandler();
    }
    a11yShown = std::move(wanted);
}

ConsoleView::ConsoleView(app::Core& c) : core(c) {
    setTitle(tr("a11y_console"));
    setFocusContainerType(juce::Component::FocusContainerType::focusContainer);
    setOpaque(true);
    setWantsKeyboardFocus(true);
    startTimerHz(30);
    reduceMotion = platform::reduceMotion();
    motionTimer.tick = [this] { stepMotion(); };
    nameEdit.setMultiLine(false);
    nameEdit.setReturnKeyStartsNewLine(false);
    nameEdit.setJustification(juce::Justification::centredLeft);
    nameEdit.setIndents(0, 0);
    nameEdit.setBorder(juce::BorderSize<int>());
    nameEdit.setScrollbarsShown(false);
    nameEdit.setPopupMenuEnabled(false);
    nameEdit.setSelectAllWhenFocused(false);
    nameEdit.setFont(fonts::sans(28.f, 700));
    nameEdit.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    nameEdit.setColour(juce::TextEditor::textColourId, text);
    nameEdit.setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.35f));
    nameEdit.setColour(juce::TextEditor::highlightedTextColourId, text);
    nameEdit.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    nameEdit.setColour(juce::TextEditor::focusedOutlineColourId, accent);
    nameEdit.setColour(juce::CaretComponent::caretColourId, text);
    nameEdit.onReturnKey = [this] { commitRename(); };
    nameEdit.onEscapeKey = [this] { cancelRename(); };
    nameEdit.onFocusLost = [this] { if (renaming) commitRename(); };
    addChildComponent(nameEdit);
    nameEdit.setVisible(false);
    addChildComponent(dbEntry);
}

float ConsoleView::an(juce::int64 key, bool target, float inMs, float outMs) {
    auto it = tweens.find(key);
    if (it == tweens.end()) {
        if (!target) return 0.f;   // nothing to animate and nothing to remember
        it = tweens.emplace(key, Tween{}).first;
    }
    auto& t = it->second;
    t.seen = paintSerial;
    t.inMs = inMs;
    t.outMs = outMs;
    t.tgt = target ? 1.f : 0.f;
    if (reduceMotion || preview) t.cur = t.tgt;   // the offline render has no time to animate in
    else if (t.cur != t.tgt) kickMotion();
    const float inv = 1.f - t.cur;
    return 1.f - inv * inv * inv;   // ease-out
}

void ConsoleView::kickMotion() {
    if (motionTimer.isTimerRunning()) return;
    lastStepMs = juce::Time::getMillisecondCounterHiRes();
    motionTimer.startTimerHz(60);
}

void ConsoleView::stepMotion() {
    const double now = juce::Time::getMillisecondCounterHiRes();
    const float dt = float(now - lastStepMs);
    lastStepMs = now;
    bool moving = false;
    for (auto it = tweens.begin(); it != tweens.end();) {
        auto& t = it->second;
        if (t.cur != t.tgt) {
            const float step = dt / std::max(1.f, t.tgt > t.cur ? t.inMs : t.outMs);
            t.cur = t.tgt > t.cur ? std::min(t.tgt, t.cur + step) : std::max(t.tgt, t.cur - step);
            moving = true;
        }
        if (t.cur == 0.f && t.tgt == 0.f) it = tweens.erase(it); else ++it;
    }
    for (auto it = pulseStart.begin(); it != pulseStart.end();) {
        if (now - it->second < 400.0) { moving = true; ++it; } else it = pulseStart.erase(it);
    }
    if (now - drawerStartMs < 200.0 || now - closeStartMs < 150.0) moving = true;
    repaint();
    if (!moving) motionTimer.stopTimer();
}

ConsoleView::~ConsoleView() {
    motionTimer.stopTimer();
    stopMatch();
    nameEdit.onReturnKey = nullptr;
    nameEdit.onEscapeKey = nullptr;
    nameEdit.onFocusLost = nullptr;
    removeChildComponent(&nameEdit);
    dbEntry.onFocusLost = nullptr;
    removeChildComponent(&dbEntry);
}

void ConsoleView::rebuild() {
    const auto info = core.deviceInfo();
    const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
    auto ms = [&](int samples) { return 1000.0 * double(samples) / rate; };
    const int base = int(info.bufferFrames) + int(info.safetyOffset) + int(info.latency) + int(info.streamLatency) + (core.isPreview() ? 72 : int(core.engine().driverAddedFrames()));   // same total as the latency card
    std::vector<Strip> next;
    const String devFull = u8(info.name);
    const String keysWho = core.volumeKeysTarget();
    auto fullDevice = [&](const String& uid) {
        if (uid.isNotEmpty())
            if (auto d = engine::Engine::deviceForUID(uid.toStdString()); !d.name.empty()) return String(u8(d.name));
        return devFull;
    };
    const int nOut = 1 + int(core.outputPaths().size());   // the main pair plus every extra output; the virtual mic is not one of them
    auto outputsText = [](int n) { return String(n) + " " + (n == 1 ? tr("output_c3c5") : tr("outputs_3a9e")).toLowerCase(); };
    const String toOutputs = outputsText(nOut);
    auto listenLine = [&] {
        auto word = [](const String& id) -> String {
            if (id == "mono") return tr("mono_2c8b");
            if (id == "side") return tr("side_5b07");
            if (id == "left") return tr("left_8d1f");
            if (id == "right") return tr("right_0e4c");
            if (id == "lows") return tr("lows_7a30");
            if (id == "lowmids") return tr("low_mids_2d95");
            if (id == "mids") return tr("mids_6c48");
            if (id == "highs") return tr("highs_9b12");
            return {};
        };
        const auto a = word(core.monitorChannel()), b = word(core.monitorBand());
        if (a.isNotEmpty() && b.isNotEmpty()) return a + u8(" · ") + b;
        return a.isNotEmpty() ? a : b;
    };
    auto finishDevice = [&](Strip& s, const String& head, const String& tail) {
        s.line1 = head;
        s.line2 = tail;
        if (s.altered) {
            const auto mode = listenLine();
            s.device = mode.isNotEmpty() ? mode : tr("altered_44f0");
            s.line2 = s.device;
            s.deviceHead = {};
            s.deviceTail = {};
        } else {
            s.deviceHead = head;
            s.deviceTail = tail.isEmpty() ? String() : u8(" · ") + tail;
            s.device = head + s.deviceTail;
        }
    };

    // System: every app playing through Zero Hijack. Its chain is the per-app chains; the strip shows the app count.
    {
        Strip s;
        s.kind = Strip::System;
        s.name = tr("system_5f1a");
        const int apps = int(core.appRows().size());   // pinned idle apps count, as on the artboard ("4 apps")
        s.device = String(apps) + " " + (apps == 1 ? tr("app_3c1e") : tr("apps_8a2b"));
        s.line1 = tr("virtual_6d2e");
        s.line2 = s.device;
        s.routeLabel = tr("to_8f3a");
        s.routeValue = toOutputs;
        s.route = s.routeLabel + " " + s.routeValue;
        s.drawerLabel = tr("input_6c2d") + u8(" · ") + tr("system_source_8c40");
        s.hasFader = false;
        s.key = app::Core::kSystemOwner;
        s.latencyParts = 0;   // like an input: only its own plug-ins
        s.slots = core.appSlots(s.key);
        s.chain = s.slots.empty() ? tr("no_chain_41c2") : (core.endpointChain(s.key).isNotEmpty() ? core.endpointChain(s.key) : tr("unsaved_chain_5a90"));
        int pluginLat = 0;
        for (auto& v : s.slots) if (v.active) pluginLat += v.latency;
        s.latencyMs = ms(pluginLat);
        next.push_back(std::move(s));
    }
    for (auto& in : core.inputPaths()) {
        Strip s;
        s.kind = Strip::Input;
        s.name = in.name;
        s.channel = in.channel;
        s.mono = in.mono;
        s.meters = 1;
        const String who = fullDevice(in.deviceUID);
        const String ch = (tr("in_short_7a2d") + " ") + String(in.channel + 1) + (in.mono ? String() : "+" + String(in.channel + 2));
        String tail = ch + (in.mono ? u8(" · ") + tr("mono_2c8b").toLowerCase() : String());
        if (!in.live) tail += u8(" · ") + tr("absent_77e0");
        s.routeLabel = tr("to_8f3a");
        int ears = core.routeOn(in.name, "main") ? 1 : 0;
        for (auto& o : core.outputPaths()) if (core.routeOn(in.name, o.name)) ++ears;
        const bool mic = core.routeOn(in.name, "zh-mic");
        if (mic && ears == 0) s.routeValue = "ZH Mic";
        else if (ears == 0) s.routeValue = tr("not_routed_0c93");
        else if (mic) s.routeValue = outputsText(ears) + u8(" · ZH Mic");
        else s.routeValue = outputsText(ears);
        s.route = s.routeLabel + " " + s.routeValue;
        s.key = app::Core::inputOwner(in.name);
        s.latencyParts = 0;   // an input adds only its own plug-ins
        s.slots = core.inputSlots(in.name);
        s.chain = s.slots.empty() ? tr("no_chain_41c2") : (core.endpointChain(s.key).isNotEmpty() ? core.endpointChain(s.key) : tr("unsaved_chain_5a90"));
        int pluginLat = 0;
        for (auto& v : s.slots) if (v.active) pluginLat += v.latency;
        s.latencyMs = ms(core.isPreview() ? pluginLat : in.latency);
        s.volumeDb = in.gainDb;
        s.muted = in.muted;
        s.showLufs = false;
        s.drawerLabel = tr("input_6c2d") + u8(" · ") + who;
        finishDevice(s, who, tail);
        next.push_back(std::move(s));
    }
    {
        Strip s;
        s.kind = Strip::Main;
        const String pair = String(core.engineConfig().mainOut + 1) + "/" + String(core.engineConfig().mainOut + 2);
        s.name = core.isPreview() ? String("Monitors A") : core.mainStripName();
        s.volumeKeys = keysWho == "main";
        s.routeLabel = tr("from_5a3c");
        s.routeValue = tr("system_5f1a");
        s.route = s.routeLabel + " " + s.routeValue;
        s.key = {};
        s.slots = core.slots();
        s.chain = core.currentChain().isNotEmpty() ? core.currentChain() : (s.slots.empty() ? tr("no_chain_41c2") : tr("unsaved_chain_5a90"));
        s.latencyMs = ms(base + core.totalLatencySamples());
        s.baseMs = ms(base);
        s.volumeDb = core.mainGainDb();
        s.ownLevel = core.ownVolume({});
        s.muted = core.mainOwnMuted();
        s.altered = core.monitorChannel().isNotEmpty() || core.monitorBand().isNotEmpty();
        s.listenKey = true;
        s.drawerLabel = tr("output_2f6b") + u8(" · ") + devFull + ", " + pair;
        finishDevice(s, devFull, tr("out_short_7a1c") + " " + pair);
        next.push_back(std::move(s));
    }
    for (auto& o : core.outputPaths()) {
        Strip s;
        s.kind = Strip::Output;
        s.name = o.name;
        const String pair = String(o.pair + 1) + "/" + String(o.pair + 2);
        const String who = fullDevice(o.deviceUID);
        s.volumeKeys = keysWho == o.name;
        String tail = tr("out_short_7a1c") + " " + pair;
        if (!o.live) tail += u8(" · ") + tr("absent_77e0");
        s.routeLabel = tr("from_5a3c");
        s.routeValue = tr("system_5f1a");
        s.route = s.routeLabel + " " + s.routeValue;
        s.key = app::Core::outputOwner(o.name);
        s.slots = core.outputSlots(o.name);
        s.chain = s.slots.empty() ? tr("no_chain_41c2") : (core.endpointChain(s.key).isNotEmpty() ? core.endpointChain(s.key) : tr("unsaved_chain_5a90"));
        int pluginLat = o.latency;
        if (core.isPreview()) {
            pluginLat = 0;
            for (auto& v : s.slots) if (v.active) pluginLat += v.latency;
        }
        s.latencyMs = ms(base + pluginLat);
        s.baseMs = ms(base);
        s.volumeDb = o.gainDb;
        s.ownLevel = core.ownVolume(o.name);
        s.muted = o.muted;
        s.listenKey = false;
        s.drawerLabel = tr("output_2f6b") + u8(" · ") + who + ", " + pair;
        finishDevice(s, who, tail);
        next.push_back(std::move(s));
    }
    if (core.isPreview()) {
        // The virtual mic, as its own strip on the console (the design's ZH Mic).
        Strip s;
        s.kind = Strip::Output;
        s.name = "ZH Mic";
        s.device = u8("Virtual · Zoom, Discord");
        s.line1 = tr("virtual_6d2e");
        s.line2 = u8("Zoom, Discord");
        s.routeLabel = tr("from_5a3c");
        s.routeValue = "Mic";
        s.route = s.routeLabel + " " + s.routeValue;
        s.chain = tr("no_chain_41c2");
        s.drawerLabel = tr("output_2f6b") + u8(" · Virtual");
        s.latencyMs = 2.83;
        s.latencyParts = 3;   // the virtual microphone: the driver's lead and the buffer, no device
        s.meters = 1;
        s.listenKey = false;
        s.hasFader = true;
        s.key = "zh-mic";
        next.push_back(std::move(s));
    }
    // Levels that are not measured per endpoint yet stay at rest; the main output and System have the engine's meters.
    for (size_t i = 0; i < next.size() && i < strips.size(); ++i)
        if (next[i].kind == strips[i].kind && next[i].key == strips[i].key) {
            next[i].peakL = strips[i].peakL;
            next[i].peakR = strips[i].peakR;
            next[i].maxPeakDb = strips[i].maxPeakDb;
            next[i].holdL = strips[i].holdL;
            next[i].holdR = strips[i].holdR;
            next[i].lufs = strips[i].lufs;
            next[i].hist = strips[i].hist;
            next[i].histPos = strips[i].histPos;
            next[i].holdAgeL = strips[i].holdAgeL;
            next[i].holdAgeR = strips[i].holdAgeR;
            next[i].recentPeak = strips[i].recentPeak;
        }
    for (auto& s : next) {
        s.bypassed = core.bypass() || core.endpointBypassed(s.key);
        if (s.bypassed) s.latencyMs = s.baseMs;
        if (s.altered) continue;   // its line already says how it is altered
        const String word = s.muted ? tr("muted_state_3c1d") : s.bypassed ? tr("bypassed_4d19") : String();
        if (word.isNotEmpty()) { s.deviceTail += u8(" · ") + word; s.device = s.deviceHead + s.deviceTail; s.line2 += u8(" · ") + word; }
    }
    // A state that has just begun gets one ring on its lamp (docs/MOTION.md).
    if (!reduceMotion && !preview)
        for (auto& s : next)
            for (auto& old : strips)
                if (old.name == s.name && old.kind == s.kind && ((s.altered && !old.altered) || (s.bypassed && !old.bypassed))) {
                    pulseStart[s.name] = juce::Time::getMillisecondCounterHiRes();
                    kickMotion();
                }
    strips = std::move(next);
    repaint();
}

void ConsoleView::timerCallback() {
    pollMatch();
    if (a11yDirty) { a11yDirty = false; syncA11y(); }
    if (ticks % 30 == 0) reduceMotion = platform::reduceMotion();   // follows System Settings while the app runs
    constexpr float kRelease = 0.955f;   // 10^(-12/20/30): about 12 dB/s at this 30 Hz timer
    if (preview) {
        appLevels["com.spotify.client"] = {0.20f, 0.16f};
        appLevels["com.brave.Browser"] = {0.08f, 0.09f};
        appLevels["org.mozilla.firefox"] = {0.03f, 0.025f};
    } else {
        for (auto& [k, v] : appLevels) { v.l *= kRelease; v.r *= kRelease; }
        for (auto& [k, v] : core.takeAppPeaksStereo()) {
            auto& lv = appLevels[k];
            lv.l = std::max(lv.l, v.l);
            lv.r = std::max(lv.r, v.r);
        }
    }
    if (++ticks % 8 == 0 && !dragging()) rebuild();
    auto& m = core.engine().meters();
    if (!preview) m.askLoudness();
    const auto ms = core.meterSettings();
    const int win = juce::jlimit(1, Strip::kHist, int(std::lround(ms.diffWindowSeconds * 30.0)));
    const int holdTicks = ms.holdSeconds >= 1000.0 ? 1000000000 : std::max(0, int(std::lround(ms.holdSeconds * 30.0)));
    for (auto& s : strips) {
        float l = 0, r = 0, lufs = -200.f;
        if (preview) {
            // Fixed artboard levels: meter fill, peak tick and loudness, so the offline render matches the boards.
            float fillL = -17.4f, fillR = -18.6f, pkL = -3.2f, pkR = -3.8f, loud = -16.4f;
            struct Lv { const char* name; float fillL, fillR, pkL, pkR, lufs; };
            static const Lv table[] = {
                {"Mic", -28.8f, -28.8f, -21.f, -21.f, -200.f},
                {"Monitors A", -13.8f, -15.f, -5.8f, -6.4f, -13.9f},
                {"Monitors B", -60.f, -60.f, -10.1f, -10.8f, -14.2f},
                {"Headphones", -12.f, -13.2f, -5.8f, -6.4f, -13.1f},
                {"Analyzer", -17.4f, -18.6f, -3.2f, -4.f, -16.4f},
                {"ZH Mic", -23.4f, -23.4f, -16.2f, -16.2f, -19.8f},
            };
            if (s.kind != Strip::System)
                for (auto& e : table)
                    if (s.name == e.name) { fillL = e.fillL; fillR = e.fillR; pkL = e.pkL; pkR = e.pkR; loud = e.lufs; }
            auto lin = [](float db) { return db <= -80.f ? 0.f : std::pow(10.f, db / 20.f); };
            s.peakL = s.muted ? 0.f : lin(fillL);
            s.peakR = s.muted ? 0.f : lin(fillR);
            s.holdL = s.muted ? 0.f : lin(pkL);
            s.holdR = s.muted ? 0.f : lin(pkR);
            s.maxPeakDb = std::max(pkL, pkR);
            s.lufs = loud;
            // 20*log10(lin(a)/lin(b)) is a-b, so the artboard delta still falls out of these peaks.
            s.recentPeak = s.muted ? 0.f : lin(std::max(pkL, pkR));
            if (s.kind == Strip::System) inLufs = loud;
            continue;
        } else if (s.kind == Strip::System) {
            l = m.inL.exchange(0.f); r = m.inR.exchange(0.f); lufs = m.lufsIn.load();
        } else if (s.kind == Strip::Main) {
            l = m.outL.exchange(0.f); r = m.outR.exchange(0.f); lufs = m.lufsOut.load();
        } else {
            std::tie(l, r) = core.takePathPeak(s.key);
        }
        if (s.kind == Strip::System) inLufs = lufs;
        auto glide = [&](float& level, float& hold, int& age, float now) {
            level = std::max(now, level * kRelease);
            if (now >= hold) { hold = now; age = 0; }
            else if (++age > holdTicks) hold = std::max(now, hold * kRelease);
        };
        glide(s.peakL, s.holdL, s.holdAgeL, l);
        glide(s.peakR, s.holdR, s.holdAgeR, r);
        s.maxPeakDb = std::max(s.maxPeakDb, toDb(std::max(l, r)));
        s.hist[size_t(s.histPos)] = std::max(l, r);
        s.histPos = (s.histPos + 1) % Strip::kHist;
        float mx = 0.f;
        for (int k = 0; k < win; ++k) {
            int i = s.histPos - 1 - k;
            i %= Strip::kHist;
            if (i < 0) i += Strip::kHist;
            mx = std::max(mx, s.hist[size_t(i)]);
        }
        s.recentPeak = mx;
        s.lufs = lufs;
    }
    repaint(stripsArea());
}

// ------------------------------------------------------------------ layout

juce::Rectangle<int> ConsoleView::stripsArea() const {
    // Bypass and altered listening are drawn in the header. A bar here would move every strip under the cursor.
    return getLocalBounds().withTrimmedTop(kHeaderH + bannerSpace + (mini ? 0 : kDeviceRowH)).withTrimmedBottom(kFooterH);
}

void ConsoleView::resized() { if (!dragging()) rebuild(); }

// ------------------------------------------------------------------ painting

void ConsoleView::paint(Graphics& g) {
    ++paintSerial;
    paintContent(g);
    a11yDirty = true;
    if (paintSerial % 64 == 0)   // drop the tweens of rectangles that no longer exist (a resize, a drawer that closed)
        for (auto it = tweens.begin(); it != tweens.end();) {
            if (it->second.seen != paintSerial && it->second.cur == it->second.tgt) it = tweens.erase(it); else ++it;
        }
    // Closing the drawer: the picture of the view as it was fades out over the console that replaced it.
    const double since = juce::Time::getMillisecondCounterHiRes() - closeStartMs;
    if (closeShot.isValid() && since < 150.0) {
        const float e = 1.f - std::pow(1.f - float(since / 150.0), 3.f);
        g.setOpacity(1.f - e);
        g.drawImage(closeShot, getLocalBounds().toFloat());
    } else if (closeShot.isValid()) {
        closeShot = {};
    }
}

void ConsoleView::paintContent(Graphics& g) {
    stripEdges.clear();
    faderHandleHit = {};
    drawerTitle = {};
    dbFields.clear();
    footerHit = {};
    dropoutsHit = {};
    drawerReadout = {};
    backToFull = {};
    for (auto& s : strips) s.readout = {};
    if (mini) { paintMini(g); return; }
    g.fillAll(bg);
    paintHeader(g, getLocalBounds().removeFromTop(kHeaderH));
    auto area = stripsArea();
    addInput = {};
    addOutput = {};
    int nIn = 0;
    for (auto& s : strips) if (s.kind == Strip::System || s.kind == Strip::Input) ++nIn;
    const int nOut = int(strips.size()) - nIn;
    const bool compact = open >= 0 && size_t(open) < strips.size();
    // Strips share one width unless a strip's own edge was dragged. Past the design width the window stays empty. When
    // the widths cannot fit, the strips that were not set by hand shrink together down to 64.
    struct Col { int x, w, strip; bool addIn, addOut; };
    std::vector<Col> cols;
    int gap = 20;
    {
        const int width = area.getWidth(), right = 16;
        const int addW = 30;   // the same in both views, so the plus column and the gap do not move when a drawer opens
        gap = 20;
        const int n = std::max(1, nIn + nOut);
        const int avail = width - right - addW - gap - addW;
        const auto& prefs = core.ui();
        const int saved = dragWidth && widthAll ? stripWidth : prefs.stripWidth;
        const int preferred = juce::jlimit(kStripMin, kStripMax, saved > 0 ? saved : kStripDesign);
        stripWs.assign(size_t(n), 0);
        int fixedSum = 0, freeCount = 0;
        for (int i = 0; i < nIn + nOut && size_t(i) < strips.size(); ++i) {
            int own = 0;
            if (dragWidth && !widthAll && i == widthStrip) own = stripWidth;
            else if (auto it = prefs.stripWidths.find(strips[size_t(i)].name); it != prefs.stripWidths.end()) own = it->second;
            if (own > 0) { stripWs[size_t(i)] = juce::jlimit(kStripMin, kStripMax, own); fixedSum += stripWs[size_t(i)]; }
            else ++freeCount;
        }
        const int availFree = std::max(0, avail - fixedSum);
        const int natural = freeCount > 0 ? availFree / freeCount : preferred;
        int w = std::min(preferred, std::max(kStripMin, natural));
        if (w * freeCount > availFree) w = std::max(64, natural);
        if (w < 1) w = 1;
        for (auto& sw : stripWs) if (sw == 0) sw = w;
        int x = 0;
        for (int i = 0; i < nIn; ++i) { cols.push_back({x, stripWs[size_t(i)], i, false, false}); x += stripWs[size_t(i)]; }
        cols.push_back({x, addW, -1, true, false});
        x += addW + gap;
        for (int i = 0; i < nOut; ++i) { cols.push_back({x, stripWs[size_t(nIn + i)], nIn + i, false, false}); x += stripWs[size_t(nIn + i)]; }
        cols.push_back({x, addW, -1, false, true});
        paintDevices(g, {0, area.getY() - kDeviceRowH, area.getWidth(), kDeviceRowH}, cols[size_t(nIn)].x + addW,
                     cols[size_t(nIn) + 1].x, cols.back().x + addW);
    }
    auto paintAdd = [&](Col c, juce::Rectangle<int> r, bool textPlus) {
        g.setColour(panelLine);
        g.fillRect(c.x, r.getY(), 1, r.getHeight());
        auto hit = juce::Rectangle<int>(c.x, r.getY(), c.w, r.getHeight());
        if (c.addIn) addInput = hit; else addOutput = hit;
        if (const float t = hv(hit); t > 0.f) { g.setColour(control.withAlpha(0.6f * t)); g.fillRect(hit.withTrimmedLeft(1)); }
        if (textPlus) {
            g.setFont(fonts::sans(16.f));
            g.setColour(faint.interpolatedWith(text, hv(hit)));
            g.drawText("+", hit, juce::Justification::centred);
        } else {
            icon(g, icons::plus, hit.withSizeKeepingCentre(14, 14).withY(r.getY() + 14).toFloat(), faint.interpolatedWith(text, hv(hit)), 2.f);
        }
    };
    if (compact) {
        auto row = area.removeFromTop(kCompactH);
        for (auto& c : cols) if (c.strip >= 0) stripEdges.push_back({c.strip, {c.x + c.w - 5, row.getY(), 11, row.getHeight()}});
        for (auto& c : cols) {
            if (c.strip >= 0 && size_t(c.strip) < strips.size()) {
                if (c.strip > 0) { g.setColour(panelLine); g.fillRect(c.x, row.getY(), 1, row.getHeight()); }
                paintCompact(g, strips[size_t(c.strip)], {c.x, row.getY(), c.w, row.getHeight()}, c.strip == open);
            } else if (c.addIn || c.addOut) {
                paintAdd(c, row, false);
            }
        }
        g.setColour(line);
        g.fillRect(area.removeFromTop(1));
        {
            juce::Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(area);
            const int visible = area.getHeight();
            const double sinceOpen = juce::Time::getMillisecondCounterHiRes() - drawerStartMs;
            const float e = sinceOpen >= 200.0 ? 1.f : 1.f - std::pow(1.f - float(sinceOpen / 200.0), 3.f);
            if (e < 1.f) g.beginTransparencyLayer(e);
            paintDrawer(g, strips[size_t(open)], area.withY(area.getY() - drawerScroll + (drawerSlideDir == 0 ? int((1.f - e) * 8.f) : 0))
                                                                     .withX(area.getX() + drawerSlideDir * int((1.f - e) * 28.f)).withHeight(4000));
            if (e < 1.f) g.endTransparencyLayer();
            drawerScroll = juce::jlimit(0, std::max(0, drawerContentH - visible), drawerScroll);
        }
        paintFooter(g, getLocalBounds().removeFromBottom(kFooterH));
        return;
    }
    // No "Inputs" and "Outputs" captions: the strips start at the top, so opening a drawer does not make anything jump.
    // The fader section takes what the window leaves, unless a drag on the line above the meters set it shorter.
    // The window's height splits between the plug-in slots and the fader section. By default there are four slots and the
    // fader takes the rest. A drag on the section's top edge moves the split in whole slots: fewer slots (down to one
    // more than the longest chain, so the add cell shows) give the fader more room; more slots shorten it.
    const int rest = area.getHeight() - (kStripFixedH - kSlots * kSlotH);   // what slots and fader share
    const int fillH = rest - kSlots * kSlotH;
    int longest = 0;
    for (auto& s : strips) longest = std::max(longest, int(s.slots.size()));
    const int minRows = std::max(1, longest + 1);
    faderMaxLive = std::max(0, rest - minRows * kSlotH);
    faderRest = rest;
    faderFill = fillH;
    const int prefH = dragFader ? faderHeight : core.ui().faderHeight;
    if (prefH > 0 && rest > kFaderMin) {
        const int want = juce::jlimit(kFaderMin, std::max(kFaderMin, faderMaxLive), prefH);
        const int rows = std::max(minRows, (rest - want) / kSlotH);
        slotsExtra = rows - kSlots;
        faderLive = rest - rows * kSlotH;
    } else {
        slotsExtra = 0;
        faderLive = std::max(0, fillH);
    }
    const int stripH = area.getHeight();
    for (auto& c : cols) if (c.strip >= 0) stripEdges.push_back({c.strip, {c.x + c.w - 5, area.getY(), 11, stripH}});
    // The section is anchored to the bottom of the window (under it: readout and keys). Its top edge is the handle.
    if (!cols.empty() && faderLive > 0) {
        const int hx = 0, hr = cols.back().x + cols.back().w;
        faderHandleHit = {hx, area.getBottom() - kStripBottomH - faderLive - 4, hr - hx, 9};
    }
    for (auto& c : cols) {
        if (c.strip >= 0 && size_t(c.strip) < strips.size()) {
            if (c.strip > 0) { g.setColour(panelLine); g.fillRect(c.x, area.getY(), 1, stripH); }
            paintStrip(g, strips[size_t(c.strip)], {c.x, area.getY(), c.w, stripH});
        } else if (c.addIn || c.addOut) {
            paintAdd(c, area, false);
        }
    }
    // The two resize handles show themselves while the pointer is on them or dragging.
    if (!faderHandleHit.isEmpty() && (dragFader || hot(faderHandleHit))) {
        g.setColour(line.brighter(0.25f));
        g.fillRect(faderHandleHit.getX(), faderHandleHit.getCentreY(), faderHandleHit.getWidth(), 2);
    }
    for (auto& [idx, r] : stripEdges)
        if ((dragWidth && (widthAll || idx == widthStrip)) || (!dragWidth && hot(r))) {
            g.setColour(line.brighter(0.25f));
            g.fillRect(r.getCentreX() - 1, r.getY(), 2, r.getHeight());
        }
    paintFooter(g, getLocalBounds().removeFromBottom(kFooterH));
}

void ConsoleView::paintHeader(Graphics& g, juce::Rectangle<int> r) {
    g.setColour(bar);
    g.fillRect(r);
    g.setColour(panelLine);
    g.fillRect(r.removeFromBottom(1));
    r = r.withTrimmedLeft(headerInset).withTrimmedRight(16);
    // Settings and Bypass stay on the right. The notice, when there is one, uses the gap and does not grow the header.
    const bool bypassed = core.bypass();
    const String ch = core.monitorChannel(), band = core.monitorBand();
    const bool notice = bypassed || ch.isNotEmpty() || band.isNotEmpty();
    g.setFont(fonts::sans(13.f, 600));
    const int bypassW = bypassed ? textWidth(g.getCurrentFont(), tr("bypassed_4d19")) + 20 : 28;
    const int clusterLeft = r.getRight() - (bypassW + 8 + 28);
    settingsButton = juce::Rectangle<int>(clusterLeft + bypassW + 8, r.getY(), 28, r.getHeight()).withSizeKeepingCentre(28, 28);
    bypassButton = juce::Rectangle<int>(clusterLeft, r.getY(), bypassW, r.getHeight()).withSizeKeepingCentre(bypassW, bypassed ? 24 : 28);
    // The routing matrix opens from the button just left of Bypass.
    matrixButton = juce::Rectangle<int>(clusterLeft - 8 - 28, r.getY(), 28, r.getHeight()).withSizeKeepingCentre(28, 28);
    const int sceneRight = matrixButton.getX();
    // Scene picker sits to the right, before the two buttons. A long scene name gives way while a notice is up.
    const String scene = core.currentScene().isNotEmpty() ? core.currentScene() : tr("no_scene_6b0f");
    g.setFont(fonts::sans(14.f, 600));
    g.setColour(core.currentScene().isNotEmpty() ? text : faint);
    const int sw = textWidth(g.getCurrentFont(), scene);
    int sceneW = 16 + sw + 22;
    if (notice) sceneW = std::min(sceneW, 180);
    const int sceneX = sceneRight - 8 - sceneW;
    scenePicker = {sceneX, r.getY(), sceneW, r.getHeight()};
    { const float t = hv(scenePicker); g.setColour(control.withAlpha(t)); g.fillRoundedRectangle(scenePicker.reduced(0, 6).toFloat(), 4.f); g.setColour((core.currentScene().isNotEmpty() ? text : faint).interpolatedWith(text, t)); }
    g.drawText(scene, sceneX + 8, r.getY(), std::max(0, sceneW - 28), r.getHeight(), juce::Justification::centredRight, true);
    icon(g, icons::chevron, juce::Rectangle<float>(float(sceneX + sceneW - 16), float(r.getCentreY() - 6), 12.f, 12.f), dim, 2.f);
    int left = r.getX() - 16;
    if (const int problems = problemCount(); problems > 0) {
        const String t = u8("✕ ") + String(problems) + " " + (problems == 1 ? tr("problem_2e4a") : tr("problems_9c71"));
        g.setFont(fonts::sans(13.f, 500));
        const int pw = textWidth(g.getCurrentFont(), t);
        if (left + 16 + pw + 12 < sceneX - (notice ? 80 : 0)) {
            g.setColour(danger);
            g.drawText(t, left + 16, r.getY(), pw + 2, r.getHeight(), juce::Justification::centredLeft);
            left += 16 + pw;
        }
    }
    paintStatusNotice(g, {left + 12, r.getY(), std::max(0, sceneX - 12 - (left + 12)), r.getHeight()});
    // Both read as buttons: a hairline outline with a small radius.
    {
        const float t = hv(settingsButton);
        g.setColour(control.withAlpha(t));
        g.fillRoundedRectangle(settingsButton.toFloat(), 4.f);
        g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.2f), t));
        g.drawRoundedRectangle(settingsButton.toFloat().reduced(0.5f), 4.f, 1.f);
        icon(g, icons::sliders, settingsButton.reduced(6).toFloat(), dim.interpolatedWith(text, t), 1.8f);
    }
    {
        const float t = hv(matrixButton);
        g.setColour(control.withAlpha(t));
        g.fillRoundedRectangle(matrixButton.toFloat(), 4.f);
        g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.2f), t));
        g.drawRoundedRectangle(matrixButton.toFloat().reduced(0.5f), 4.f, 1.f);
        icon(g, icons::matrix, matrixButton.reduced(7).toFloat(), dim.interpolatedWith(text, t), 1.6f);
    }
    if (bypassed) {
        g.setColour(bypass.interpolatedWith(bypass.brighter(0.15f), hv(bypassButton)));
        g.fillRoundedRectangle(bypassButton.toFloat(), 12.f);
        g.setFont(fonts::sans(13.f, 600));
        g.setColour(onBypass);
        g.drawText(tr("bypassed_4d19"), bypassButton, juce::Justification::centred);
    } else {
        const float bt = hv(bypassButton);
        g.setColour(control.withAlpha(bt));
        g.fillRoundedRectangle(bypassButton.toFloat(), 4.f);
        g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.2f), bt));
        g.drawRoundedRectangle(bypassButton.toFloat().reduced(0.5f), 4.f, 1.f);
        g.setColour(dim.interpolatedWith(text, bt));
        g.drawRect(bypassButton.withSizeKeepingCentre(8, 8).toFloat(), 1.5f);
    }
}

void ConsoleView::paintStrip(Graphics& g, Strip& s, juce::Rectangle<int> r) {
    const bool bypassed = s.bypassed;
    const auto full = r;
    if (r.getX() == 0) r = r.withTrimmedLeft(4);   // the first strip's extra inset on the artboard
    g.setColour(panelLine);
    g.fillRect(full.getX(), full.getBottom() - 1, full.getWidth(), 1);
    auto col = r;
    auto cell = [&](int h) {
        auto row = col.removeFromTop(h);
        g.setColour(panelLine);
        g.fillRect(full.getX(), row.getBottom() - 1, full.getWidth(), 1);
        return row.reduced(12, 0);
    };
    // 1. Header: lamp, name, device line. Clicking it opens the drawer.
    s.header = full.withHeight(72);
    {
        auto h = cell(72);
        h.removeFromTop(10);   // the same inset as the compact strip above a drawer, so the title does not move between the two
        if (open < 0) {
            const float t = hv(s.header) * (hot(s.lampHit) ? 0.f : 1.f);
            if (t > 0.f) { g.setColour(control.withAlpha(0.5f * t)); g.fillRect(full.getX() + 1, full.getY(), full.getWidth() - 1, 71); }
        }
        auto top = h.removeFromTop(18);
        h.removeFromTop(7);   // name row, gap and second row sit exactly where the compact strip has them
        const auto lampR = juce::Rectangle<float>(float(top.getX()), float(top.getCentreY() - 4), 8.f, 8.f);
        s.lampHit = lampR.toNearestInt().expanded(8);
        const float mt = an(s.name.hashCode64() ^ 0x6d757465, s.muted, 150.f, 110.f);
        if (s.muted || mt > 0.f) lamp(g, lampR, green.interpolatedWith(faint, mt), mt < 0.5f);
        else if (s.altered) lamp(g, lampR, altered, true, true);
        else if (bypassed && !core.bypass()) lamp(g, lampR, bypass, false);
        else lamp(g, lampR, green, true);
        if (const float t = hv(s.lampHit); t > 0.f) {   // the lamp is a mute switch: ring it
            g.setColour(line.brighter(0.4f).withMultipliedAlpha(t));
            g.drawRoundedRectangle(lampR.expanded(4.f), 4.f, 1.f);
        }
        if (auto it = pulseStart.find(s.name); it != pulseStart.end()) {   // a state just began: one ring that spreads and fades
            const float p = float(1.0 - (juce::Time::getMillisecondCounterHiRes() - it->second) / 400.0);
            if (p > 0.f) {
                g.setColour((s.altered ? altered : bypass).withMultipliedAlpha(0.7f * p));
                g.drawRoundedRectangle(lampR.expanded(4.f + (1.f - p) * 8.f), 4.f, 1.5f);
            }
        }
        g.setFont(fonts::sans(14.f, 600));
        g.setColour(s.muted ? dim : text);
        g.drawFittedText(s.name, top.withTrimmedLeft(16), juce::Justification::centredLeft, 1, 0.9f);
        // Always two lines: the audio interface, then the input or output on it.
        g.setFont(fonts::sans(12.f));
        g.setColour(faint);
        g.drawFittedText(s.line1, h.withHeight(16), juce::Justification::centredLeft, 1, 1.f);
        g.setColour(s.altered ? altered : faint);
        g.drawFittedText(s.line2, h.withTrimmedTop(16).withHeight(16), juce::Justification::centredLeft, 1, 1.f);
    }
    // 2. Route: a faint "From"/"To", then the value with a solid underline and a chevron.
    {
        auto row = cell(30);
        s.routeHit = row;
        g.setFont(fonts::sans(12.f, 500));
        g.setColour(faint);
        const String lab = s.routeLabel + " ";
        const int lw = textWidth(g.getCurrentFont(), lab);
        g.drawText(lab, row.getX(), row.getY(), lw + 2, row.getHeight(), juce::Justification::centredLeft);
        g.setFont(fonts::sans(12.f));
        g.setColour(dim.interpolatedWith(text, hv(row)));
        const String val = s.routeValue + u8(" ▾");
        const int vw = std::min(row.getWidth() - lw, textWidth(g.getCurrentFont(), val));
        g.drawText(val, row.getX() + lw, row.getY(), vw + 2, row.getHeight(), juce::Justification::centredLeft, true);
        g.setColour(line);
        g.fillRect(row.getX() + lw, row.getCentreY() + 7, vw, 1);
    }
    // 3. Chain picker.
    {
        auto row = cell(30);
        s.chainHit = row;
        const bool noChain = s.slots.empty();
        const bool measuring = matchingStrip(s);
        g.setFont(fonts::sans(13.f, noChain || measuring ? 500 : 600));
        g.setColour((noChain || measuring ? faint : text).interpolatedWith(strong, hv(row)));
        const String t = measuring ? matchReadout() : s.chain + u8(" ▾");
        g.drawFittedText(t, row, juce::Justification::centredLeft, 1, 0.9f);
    }
    // 4. Four plug-in slots. The add mark sits at the left of the first empty one.
    s.checks.clear();
    s.names.clear();
    s.add = {};
    bool addShown = false;
    const double slotRate = core.deviceInfo().sampleRate > 0 ? core.deviceInfo().sampleRate : 48000.0;
    for (int i = 0; i < kSlots + slotsExtra; ++i) {
        auto rowFull = col.removeFromTop(kSlotH);
        const bool has = size_t(i) < s.slots.size();
        const bool rowHot = has && (hoveredSlot == s.slots[size_t(i)].id
                                 || (preview && hoveredSlot == 0 && s.slots[size_t(i)].name == "Pro-L 2"));
        if (rowHot) {
            g.setColour(control);
            g.fillRect(rowFull.withTrimmedBottom(1));
        }
        g.setColour(panelLine);
        g.fillRect(full.getX(), rowFull.getBottom() - 1, full.getWidth(), 1);
        auto row = rowFull.reduced(12, 0);
        if (has) {
            const auto& v = s.slots[size_t(i)];
            auto mark = row.removeFromLeft(14);
            row.removeFromLeft(7);
            if (v.failed) icon(g, kReload, mark.withSizeKeepingCentre(13, 13).toFloat(), danger, 2.f);
            else if (v.active && !bypassed) icon(g, kCheck, mark.withSizeKeepingCentre(12, 12).toFloat(), accent, 2.4f);
            s.checks.push_back({v.id, juce::Rectangle<int>(rowFull.getX(), rowFull.getY(), 30, kSlotH)});   // at least 24 px wide
            if (!v.failed) s.names.push_back({v.id, juce::Rectangle<int>(rowFull.getX() + 30, rowFull.getY(), rowFull.getWidth() - 30, kSlotH)});
            if (rowHot) {
                const double ms = 1000.0 * v.latency / slotRate;
                const String lt = num(ms, ms < 10.0 ? 2 : 1);
                g.setFont(fonts::mono(11.f));
                const int lw = textWidth(g.getCurrentFont(), lt);
                g.setColour(dim);
                g.drawText(lt, row.getRight() - lw, row.getY(), lw + 2, row.getHeight(), juce::Justification::centredRight);
                row.setWidth(std::max(0, row.getWidth() - lw - 6));
            }
            const bool measuring = measuringSlot(v.id);
            const String name = measuring ? matchReadout() : u8(v.name);
            g.setFont(fonts::sans(13.f, 500));
            const auto ink = (v.failed && !measuring) ? danger : ((measuring || !v.active || bypassed) ? faint : text);
            g.setColour(ink);
            g.drawFittedText(name, row, juce::Justification::centredLeft, 1, 0.9f);
            if (!v.active && !v.failed) {
                const int w = std::min(row.getWidth(), textWidth(g.getCurrentFont(), name));
                g.setColour(faint);
                g.fillRect(row.getX(), row.getCentreY(), w, 1);
            }
        } else if (!addShown) {
            s.add = row.withHeight(kSlotH);
            icon(g, icons::plus, row.withSizeKeepingCentre(14, 14).withX(row.getX()).toFloat(), accent.interpolatedWith(accentSoft, hv(s.add)), 2.f + 0.6f * hv(s.add));
            addShown = true;
        }
    }
    // 5. Latency, including System. Dotted underline, then "ms".
    {
        auto row = cell(36);
        const String n = num(s.latencyMs, s.latencyMs < 10 ? 2 : 1);
        g.setFont(fonts::mono(20.f, 300));
        g.setColour(s.bypassed ? bypass : s.muted ? dim : text);
        const int w = textWidth(g.getCurrentFont(), n);
        g.drawText(n, row.getX(), row.getY(), w + 2, row.getHeight(), juce::Justification::centredLeft);
        dots(g, row.getX(), row.getBottom() - 6, w, faint);
        s.latency = row.withWidth(w + 28);
        g.setFont(fonts::sans(12.f, 500));
        g.setColour(faint);
        g.drawText("ms", row.getX() + w + 4, row.getY() + 2, 28, row.getHeight(), juce::Justification::centredLeft);
    }
    // 8. Keys, 7. readout, 6. meter and fader in what is left.
    auto keys = col.removeFromBottom(42).reduced(12, 0).withTrimmedTop(8).withHeight(24);
    auto readout = col.removeFromBottom(49);
    g.setColour(panelLine);
    g.fillRect(r.getX(), readout.getY(), r.getWidth(), 1);
    if (faderLive > 0 && col.getHeight() > faderLive) col.removeFromTop(col.getHeight() - faderLive);   // a shorter section leaves empty room above it
    {
        auto inn = readout.reduced(12, 0);
        g.setFont(fonts::mono(12.f));
        g.setColour(dim);
        const int rw = std::min(56, std::max(28, inn.getWidth() / 2));
        s.readout = {inn.getX(), inn.getY(), rw, inn.getHeight()};
        // The peak and loudness pair shares its centre line with the volume number.
        const int cy = inn.getCentreY();
        g.drawText(dbText(s.maxPeakDb), inn.getX(), s.showLufs ? cy - 15 : cy - 7, rw, 14, juce::Justification::centredLeft);
        if (s.showLufs)
            g.drawText(s.lufs > -100.f ? num(s.lufs, 1) : u8("—"), inn.getX(), cy + 1, rw, 14, juce::Justification::centredLeft);
        const int peakW = std::max(textWidth(g.getCurrentFont(), dbText(s.maxPeakDb)), s.showLufs ? textWidth(g.getCurrentFont(), s.lufs > -100.f ? num(s.lufs, 1) : u8("—")) : 0);
        const auto vol = drawVolume(g, s, inn, 24.f, 12.f, false, inn.getX() + peakW + 8);
        if (s.hasFader) volumeField(s, vol.expanded(4, 0).withTrimmedTop(8).withTrimmedBottom(8), 20.f);
    }
    {
        auto mf = col.withTrimmedLeft(14).withTrimmedRight(16).withTrimmedTop(14).withTrimmedBottom(8);
        auto faderCol = mf.removeFromRight(20);
        mf.removeFromRight(12);
        const int nCh = std::max(1, s.meters);
        const int mw = nCh * 5 + (nCh - 1) * 3;
        auto meters = mf.withTrimmedLeft(std::max(0, mf.getWidth() - mw));
        meterMarks(g, meters, meters.getX() - 9, mf.getX());
        const juce::Colour ink = s.muted ? dim : text;
        for (int ch = 0; ch < nCh; ++ch) {
            auto m = meters.removeFromLeft(5);
            if (ch + 1 < nCh) meters.removeFromLeft(3);
            g.setColour(panelLine);
            g.fillRect(m);
            const float lin = ch == 0 ? s.peakL : s.peakR;
            const int fh = int(float(m.getHeight()) * meterPos(s.muted ? 0.f : lin));
            g.setColour(lin >= 1.f && !s.muted ? danger : ink);
            if (fh > 0) g.fillRect(m.getX(), m.getBottom() - fh, m.getWidth(), fh);
            const float hold = ch == 0 ? s.holdL : s.holdR;
            if (hold > 1e-4f && !s.muted) {
                const int ty = m.getBottom() - int(float(m.getHeight()) * meterPos(hold));
                g.setColour(text);
                g.fillRect(m.getX() - 1, ty, m.getWidth() + 2, 1);
            }
        }
        auto track = faderCol.withTrimmedLeft(9).withWidth(1);
        g.setColour(line);
        g.fillRect(track);
        if (!s.ownLevel) vFaderMarks(g, track, faderCol.getRight() + 3);
        const float pos = faderPos(s);
        const int y = track.getBottom() - int(float(track.getHeight()) * pos);
        g.setColour(s.muted ? dim : text);
        g.fillRect(track.getX() - 1, y, 3, std::max(0, track.getBottom() - y));
        g.fillRect(faderCol.getX() + 1, y - 1, 18, 2);
        s.fader = s.hasFader ? faderCol : juce::Rectangle<int>();
    }
    auto key = [&](juce::Rectangle<int> k, const char* t, bool lit, juce::Colour on, juce::Colour onText) {
        const float h = hv(k), m = an(tweenKey('k', k), lit, 150.f, 110.f);   // hover, and the on/off state fading
        g.setColour(control.withAlpha(h * (1.f - m)));
        g.fillRoundedRectangle(k.toFloat(), 4.f);
        g.setColour(on.withAlpha(m));
        g.fillRoundedRectangle(k.toFloat(), 4.f);
        g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.25f), h).interpolatedWith(on, m));
        g.drawRoundedRectangle(k.toFloat().reduced(0.5f), 4.f, 1.f);
        g.setFont(fonts::mono(11.f, 500));
        const auto ink = dim.interpolatedWith(text, h).interpolatedWith(onText, m);
        g.setColour(ink);
        if (t) g.drawText(t, k, juce::Justification::centred);
        else keyboardGlyph(g, k.toFloat(), ink);
    };
    const int kw = 26;
    s.keyM = keys.removeFromLeft(kw);
    key(s.keyM, "M", s.muted, text, bg);
    keys.removeFromLeft(4);
    s.keyB = keys.removeFromLeft(kw);
    key(s.keyB, "B", bypassed, bypass, onBypass);
    s.keyK = {};
    if (takesVolumeKeys(s)) {
        keys.removeFromLeft(4);
        s.keyK = keys.removeFromLeft(kw);
        key(s.keyK, nullptr, s.volumeKeys, accent, onAccent);
    }
}

void ConsoleView::paintFooter(Graphics& g, juce::Rectangle<int> r) {
    g.setColour(panelLine);
    g.fillRect(r.removeFromTop(1));
    r.removeFromBottom(11);   // the readouts sit in the upper part, with room under them
    const auto info = core.deviceInfo();
    const uint64_t dropouts = preview ? 0 : core.engine().health().late.load();
    // The rate and the buffer open the buffer sizes; the dropout count resets itself. Both are dotted like the latencies.
    const String rate = fmtRate(info.sampleRate > 0 ? info.sampleRate : 48000.0);
    const String buf = String(int(info.bufferFrames)) + " smp";
    const String drop = String(int64_t(dropouts)) + " " + tr("dropouts_5e8c");
    const String sep = u8(" · ");
    g.setFont(fonts::mono(11.f));
    g.setColour(faint);
    auto textR = r.reduced(16, 0);
    int x = textR.getX();
    auto put = [&](const String& t, bool dotted) {
        const int w = textWidth(g.getCurrentFont(), t);
        const juce::Rectangle<int> hit(x, r.getY(), w + 2, r.getHeight());
        const float over = dotted ? std::max(hv(hit), (t == rate || t == buf) ? hv(footerHit) : 0.f) : 0.f;
        g.setColour(faint.interpolatedWith(text, over));
        g.drawText(t, x, r.getY(), w + 2, r.getHeight(), juce::Justification::centredLeft);
        if (dotted) dots(g, x, r.getCentreY() + 8, w, faint.interpolatedWith(text, over));
        x += w;
        return hit;
    };
    const auto rateR = put(rate, true);
    put(sep, false);
    const auto bufR = put(buf, true);
    footerHit = rateR.getUnion(bufR);
    put(sep, false);
    dropoutsHit = put(drop, true);
    footerRateBuffer = rate + sep + buf;
    footerDropouts = drop;
}

int ConsoleView::problemCount() const {
    int n = 0;
    for (auto& s : strips)
        for (auto& v : s.slots) n += v.failed ? 1 : 0;
    for (auto& in : core.inputPaths()) n += in.live ? 0 : 1;   // a mic that is not there: calls hear silence
    return n;
}

void ConsoleView::paintCompact(Graphics& g, Strip& s, juce::Rectangle<int> r, bool selected) {
    if (selected) { g.setColour(navOn); g.fillRect(r); }
    else if (const float t = hv(r) * (hot(s.lampHit) ? 0.f : 1.f); t > 0.f) {
        g.setColour(control.withAlpha(0.5f * t));
        g.fillRect(r.withTrimmedLeft(r.getX() > 0 ? 1 : 0));
    }
    auto c = r.reduced(12, 10);
    if (r.getX() == 0) c.removeFromLeft(4);   // the first strip's extra inset, as in the console strip
    auto top = c.removeFromTop(18);
    s.header = r;   // the whole compact strip: a click opens its drawer, or closes it when it is the open one
    const auto lampR = juce::Rectangle<float>(float(top.getX()), float(top.getCentreY() - 4), 8.f, 8.f);
    s.lampHit = lampR.toNearestInt().expanded(8);
    if (s.muted) lamp(g, lampR, faint, false);
    else if (s.altered) lamp(g, lampR, altered, true, true);
    else if (s.bypassed && !core.bypass()) lamp(g, lampR, bypass, false);
    else lamp(g, lampR, green, true);
    g.setFont(fonts::sans(14.f, 600));
    g.setColour(s.muted ? dim : text);
    g.drawFittedText(s.name, top.withTrimmedLeft(16), juce::Justification::centredLeft, 1, 0.9f);
    // The same two lines as the console strip: the interface, then the input or output on it (or the match readout).
    c.removeFromTop(7);
    const auto sub = selected ? dim : faint;   // on the selected fill `faint` is under 4.5:1
    g.setFont(fonts::sans(12.f));
    g.setColour(sub);
    g.drawFittedText(s.line1, c.removeFromTop(16), juce::Justification::centredLeft, 1, 1.f);
    auto l2 = c.removeFromTop(16);
    if (matchingStrip(s)) {
        g.setColour(sub);
        g.drawText(matchReadout(), l2, juce::Justification::centredLeft, true);
    } else {
        g.setColour(s.altered ? altered : sub);
        g.drawFittedText(s.line2, l2, juce::Justification::centredLeft, 1, 1.f);
    }
    c.removeFromTop(7);
    auto meter = c.removeFromTop(3);
    g.setColour(selected ? line : panelLine);
    g.fillRect(meter);
    if (!s.muted) {
        g.setColour(text);
        const float lin = s.meters == 1 ? s.peakL : std::max(s.peakL, s.peakR);
        g.fillRect(meter.withWidth(int(float(meter.getWidth()) * meterPos(lin))));
    }
    c.removeFromTop(7);
    auto keys = c.removeFromTop(24);   // 24 px: the smallest comfortable target
    auto key = [&](juce::Rectangle<int> k, const char* t, bool lit, juce::Colour on, juce::Colour onText) {
        const float h = hv(k), m = an(tweenKey('k', k), lit, 150.f, 110.f);
        g.setColour(control.withAlpha(h * (1.f - m)));
        g.fillRoundedRectangle(k.toFloat(), 4.f);
        g.setColour(on.withAlpha(m));
        g.fillRoundedRectangle(k.toFloat(), 4.f);
        g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.25f), h).interpolatedWith(on, m));
        g.drawRoundedRectangle(k.toFloat().reduced(0.5f), 4.f, 1.f);
        g.setFont(fonts::mono(10.f, 500));
        const auto ink = dim.interpolatedWith(text, h).interpolatedWith(onText, m);
        g.setColour(ink);
        if (t) g.drawText(t, k, juce::Justification::centred);
        else keyboardGlyph(g, k.toFloat(), ink);
    };
    const int kw = 24;
    s.keyM = keys.removeFromLeft(kw); key(s.keyM, "M", s.muted, text, bg);
    keys.removeFromLeft(4);
    s.keyB = keys.removeFromLeft(kw); key(s.keyB, "B", s.bypassed, bypass, onBypass);
    s.keyK = {};
    if (takesVolumeKeys(s)) {
        keys.removeFromLeft(4);
        s.keyK = keys.removeFromLeft(kw);
        key(s.keyK, nullptr, s.volumeKeys, accent, onAccent);
    }
    s.fader = {};
    s.checks.clear();
    s.names.clear();
    s.add = {};
    s.routeHit = {};
    s.chainHit = {};
}

int ConsoleView::section(Graphics& g, juce::Rectangle<int>& area, const String& label, int height, int labelDrop) {
    auto r = area.removeFromTop(height);
    g.setColour(line);
    g.fillRect(r.getX(), r.getY(), r.getWidth(), 1);
    g.setFont(fonts::label());
    g.setColour(faint);
    g.drawText(label, r.getX(), r.getY() + 16 + labelDrop, kLabelW, 16, juce::Justification::centredLeft);
    return r.getX() + kLabelW + 20;
}

void ConsoleView::paintDrawer(Graphics& g, Strip& s, juce::Rectangle<int> area) {
    const bool bypassed = s.bypassed;
    const int top = area.getY();
    area = area.withTrimmedLeft(40).withTrimmedRight(40).withTrimmedTop(18);
    drawerChecks.clear();
    drawerNames.clear();
    drawerMore.clear();
    listenHits.clear();
    sourceHit = {};
    routeFaders.clear();
    routeConnects.clear();
    routeLabels.clear();
    toMicRow = toMixRow = {};
    auto head = area.removeFromTop(64);
    // The close control occupies the corner. The latency block stops short of it, with the artboard's gap.
    auto latCol = head.removeFromRight(240).withTrimmedRight(36).withTrimmedBottom(14);
    auto title = head.withTrimmedRight(28).withTrimmedBottom(14);
    g.setFont(fonts::label());
    g.setColour(faint);
    const String lab = s.drawerLabel;
    g.drawText(lab, title.getX(), title.getY(), title.getWidth(), 16, juce::Justification::centredLeft);
    drawerTitle = {title.getX(), title.getY() + 20, title.getWidth(), 32};
    const bool editing = renaming && renameIndex == open;
    if (editing && nameEdit.getBounds() != drawerTitle) nameEdit.setBounds(drawerTitle);
    else if (!editing && nameEdit.isVisible() && wantRename < 0) nameEdit.setVisible(false);
    if (!editing) {
        g.setFont(fonts::sans(28.f, 700));
        g.setColour(text);
        const String titleText = s.kind == Strip::System ? tr("system_sound_c8e2") : s.name;
        g.drawFittedText(titleText, drawerTitle, juce::Justification::centredLeft, 1, 0.9f);
    }
    if (wantRename == open && !renaming && renamable(s)) {
        const int strip = wantRename;
        wantRename = -2;
        juce::Component::SafePointer<ConsoleView> safe(this);
        juce::MessageManager::callAsync([safe, strip] { if (safe) safe->armRename(strip); });
    }
    {
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("latency_1b5e"), latCol.getX(), latCol.getY(), latCol.getWidth(), 16, juce::Justification::centredRight);
        const String n = num(s.latencyMs, s.latencyMs < 10 ? 2 : 1);
        g.setFont(fonts::mono(32.f, 300));
        const int nw = textWidth(g.getCurrentFont(), n);
        g.setFont(fonts::sans(13.f));
        const int mw = textWidth(g.getCurrentFont(), "ms");
        const int gap = 6;
        const int block = nw + gap + mw;
        const int bx = latCol.getRight() - block;
        const int by = latCol.getY() + 20;
        g.setFont(fonts::mono(32.f, 300));
        g.setColour(text);
        g.drawText(n, bx, by, nw + 2, 30, juce::Justification::centredLeft);
        g.setFont(fonts::sans(13.f));
        g.setColour(dim);
        g.drawText("ms", bx + nw + gap, by + 11, mw + 2, 16, juce::Justification::centredLeft);
        dots(g, bx, by + 30, block, dim);
        drawerLatency = {bx, by, block, 32};
    }
    // Mute and Bypass, outlined.
    {
        auto row = area.removeFromTop(44).withHeight(28);
        auto button = [&](juce::Rectangle<int> b, const String& t, bool lit, juce::Colour on, juce::Colour onText, bool square, bool glyph = false) {
            const float h = hv(b), m = an(tweenKey('d', b), lit, 150.f, 110.f);
            g.setColour(control.withAlpha(h * (1.f - m)));
            g.fillRoundedRectangle(b.toFloat(), 4.f);
            g.setColour(on.interpolatedWith(on.brighter(0.12f), h).withAlpha(m));
            g.fillRoundedRectangle(b.toFloat(), 4.f);
            g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.25f), h).interpolatedWith(on, m));
            g.drawRoundedRectangle(b.toFloat().reduced(0.5f), 4.f, 1.f);
            auto inn = b;
            if (square) {
                auto sq = inn.removeFromLeft(26).withTrimmedLeft(10).withSizeKeepingCentre(8, 8);
                g.setColour(lit ? onText : dim);
                g.drawRect(sq.toFloat(), 1.5f);
                inn = inn.withTrimmedRight(4);
            }
            if (glyph) {
                keyboardGlyph(g, inn.removeFromLeft(30).withTrimmedLeft(8).toFloat(), lit ? onText : dim);
                inn = inn.withTrimmedRight(6);
            }
            g.setFont(fonts::sans(13.f, 500));
            g.setColour(lit ? onText : text);
            g.drawText(t, inn, juce::Justification::centred);
        };
        g.setFont(fonts::sans(13.f, 500));
        const String mt = tr("mute_3d6a");
        const String bt = bypassed ? tr("bypassed_4d19") : tr("bypass_0a5c");
        drawerMute = row.removeFromLeft(textWidth(g.getCurrentFont(), mt) + 20);
        button(drawerMute, mt, s.muted, text, bg, false);
        row.removeFromLeft(8);
        drawerBypass = row.removeFromLeft(textWidth(g.getCurrentFont(), bt) + 20);
        button(drawerBypass, bt, bypassed, bypass, onBypass, false);
        drawerKeys = {};
        if (takesVolumeKeys(s)) {
            const String kt = tr("volume_keys_9b2d");
            row.removeFromLeft(8);
            drawerKeys = row.removeFromLeft(textWidth(g.getCurrentFont(), kt) + 20 + 24);
            button(drawerKeys, kt, s.volumeKeys, accent, onAccent, false, true);
        }
        drawerRemove = {};
        if (removable(s)) {
            row.removeFromLeft(16);
            const String rt = s.kind == Strip::Output ? tr("remove_output_4c8e") : tr("remove_input_2b5d");
            g.setFont(fonts::sans(13.f));
            drawerRemove = row.removeFromLeft(textWidth(g.getCurrentFont(), rt) + 20);
            const float rt2 = hv(drawerRemove);
            g.setColour(control.withAlpha(rt2));
            g.fillRoundedRectangle(drawerRemove.toFloat(), 4.f);
            g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.25f), rt2));
            g.drawRoundedRectangle(drawerRemove.toFloat().reduced(0.5f), 4.f, 1.f);
            g.setColour(dim.interpolatedWith(text, rt2));
            g.drawText(rt, drawerRemove, juce::Justification::centred);
        }
    }
    // Sections by endpoint kind.
    auto rowLine = [&](int x, int y, int w) { g.setColour(panelLine); g.fillRect(x, y, w, 1); };
    appChevrons.clear();
    appAdds.clear();
    appFaders.clear();
    appMutes.clear();
    appPins.clear();
    pinAppHit = {};
    // A routed send: live square, name, fader and a readout. Unrouted: a hollow square and Connect.
    auto sendRow = [&](juce::Rectangle<int> row, const String& name, bool on, float db, const String& dragName,
                       const String& connectKey, bool unitDb, const String& note) {
        auto sq = juce::Rectangle<float>(float(row.getX()), float(row.getCentreY() - 4), 8.f, 8.f);
        if (on) lamp(g, sq, green, true);
        else { g.setColour(line); g.drawRect(sq, 1.5f); }
        if (connectKey.isNotEmpty()) {
            const auto hit = sq.toNearestInt().expanded(10, 10);
            routeConnects.push_back({connectKey, hit});   // the square switches the route
            if (const float t = hv(hit); t > 0.f) { g.setColour((on ? line.brighter(0.4f) : accent).withMultipliedAlpha(t)); g.drawRoundedRectangle(sq.expanded(4.f), 3.f, 1.f); }
        }
        g.setFont(fonts::sans(14.f, on ? 500 : 400));
        g.setColour(on ? text : faint);
        g.drawFittedText(name, row.getX() + 20, row.getY(), 100, row.getHeight(), juce::Justification::centredLeft, 1, 0.9f);
        if (!on) return;
        // The fader takes the row; a note keeps its room after the number only when the fader still gets 160 px.
        g.setFont(fonts::label());
        const int noteW = note.isNotEmpty() ? textWidth(g.getCurrentFont(), note) + 16 : 0;
        const bool showNote = noteW > 0 && row.getWidth() - 132 - 72 - noteW >= 160;
        auto fader = juce::Rectangle<int>(row.getX() + 132, row.getCentreY() - 7, std::max(60, row.getWidth() - 132 - 72 - (showNote ? noteW : 0)), 14);
        hFader(g, fader, kSendLaw.pos(db), text, kSendLaw, true);
        if (dragName.isNotEmpty()) { routeFaders.push_back({dragName, fader.expanded(0, 8)}); routeLabels[dragName] = name; }
        g.setFont(fonts::mono(13.f));
        g.setColour(text);
        g.drawText(dbText(db) + (unitDb ? " dB" : String()), fader.getRight() + 8, row.getY(), 64, row.getHeight(), juce::Justification::centredRight);
        if (dragName.isNotEmpty()) routeField(dragName, {fader.getRight() + 8, row.getY(), 64, row.getHeight()});
        if (showNote) {
            g.setFont(fonts::label());
            g.setColour(faint);
            g.drawText(note, fader.getRight() + 80, row.getY(), std::max(0, row.getRight() - fader.getRight() - 80), row.getHeight(), juce::Justification::centredLeft);
        }
    };
    // Sends in two columns, filled top to bottom, as in the System drawer's To. Returns the section height it needs.
    struct Send { String name; bool on; float db; String dragName, connectKey, note; };
    auto sendGridHeight = [](size_t n) { return kScaleRoom + 16 + int((n + 1) / 2) * 36 + 8; };
    auto sendGrid = [&](const std::vector<Send>& sends, int x, int y0) {
        const int rowsN = std::max(1, int((sends.size() + 1) / 2));
        const int colW = std::max(200, (area.getRight() - x - 40) / 2);
        for (size_t i = 0; i < sends.size(); ++i) {
            const int col = int(i) / rowsN, row = int(i) % rowsN;
            const auto& sd = sends[i];
            sendRow({x + col * (colW + 40), y0 + row * 36, colW, 28}, sd.name, sd.on, sd.db, sd.dragName, sd.connectKey, true, sd.note);
        }
    };
    auto dbScale = [&](juce::Rectangle<int> r) {
        g.setFont(fonts::mono(10.f));
        g.setColour(faint);
        int floorDb = 0, topDb = 0;
        meterScale(floorDb, topDb);
        const int span = std::max(1, topDb - floorDb);
        const int step = span <= 36 ? 6 : (span <= 72 ? 12 : 18);
        auto label = [](int db) -> String {
            if (db > 0) return "+" + String(db);
            if (db < 0) return String(u8("−")) + String(-db);
            return "0";
        };
        const int edge = 22;
        auto drawInside = [&](int db) {
            const int at = r.getX() + int(float(r.getWidth()) * float(db - floorDb) / float(span));
            if (at - r.getX() < edge || r.getRight() - at < edge) return;
            g.drawText(label(db), at - 14, r.getY(), 28, r.getHeight(), juce::Justification::centred);
        };
        g.drawText(label(floorDb), r.getX(), r.getY(), 28, r.getHeight(), juce::Justification::centredLeft);
        g.drawText(label(topDb), r.getRight() - 28, r.getY(), 28, r.getHeight(), juce::Justification::centredRight);
        int db = (floorDb / step) * step;
        if (db <= floorDb) db += step;
        for (; db < topDb; db += step) drawInside(db);
        if (floorDb < 0 && 0 < topDb) drawInside(0);
    };
    if (s.kind == Strip::System) {
        const auto rows = core.appRows();
        const auto info = core.deviceInfo();
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        constexpr int kAppH = 56 + kScaleRoom;
        int h = 12 + 44;   // the rows, then "+ Pin app"
        for (auto& a : rows) {
            h += kAppH;
            if (openApps.count(a.key)) {
                h += int(core.appSlots(a.key).size()) * kRowH + 36;
            }
        }
        const int x = section(g, area, tr("apps_b71c"), h, kScaleRoom);
        const int right = area.getRight();
        int y = area.getY() - h + 8;
        for (auto& a : rows) {
            const auto slots = core.appSlots(a.key);
            const int ry = y + 12 + kScaleRoom;   // the top of a row holds the fader's dB numbers, clear of the hairline above
            const bool isOpen = openApps.count(a.key) > 0;
            {
                juce::Graphics::ScopedSaveState dimRow(g);
                if (!a.playing) g.setOpacity(0.55f);
                // The row is taller than before: the fader line on top, the stereo meter right under it, same width.
                // Everything else sits on the fader's line.
                const auto line1 = juce::Rectangle<int>(x, ry + 6, 28, 22);   // centre y + 17
                auto chev = juce::Rectangle<int>(x, y, 28, kAppH);
                appChevrons.push_back({a.key, chev});
                {
                    juce::Graphics::ScopedSaveState st(g);
                    const auto c = line1.withSizeKeepingCentre(12, 12).toFloat();
                    if (!isOpen) g.addTransform(juce::AffineTransform::rotation(-juce::MathConstants<float>::halfPi, c.getCentreX(), c.getCentreY()));
                    icon(g, icons::chevron, c, isOpen ? accent : faint, 2.f);
                }
                drawAppIcon(g, a.bundleID, a.name, juce::Rectangle<float>(float(x + 28), float(ry + 7), 20.f, 20.f));
                const int nameX = x + 60;
                g.setFont(fonts::sans(14.f));
                g.setColour(text);
                const int nw = textWidth(g.getCurrentFont(), a.name);
                g.drawText(a.name, nameX, ry + 6, nw + 2, 22, juce::Justification::centredLeft);
                int nameEnd = nameX + nw;
                // chevron 16, icon 20, name 120, then the fader up to the dB, M and pin on the right.
                const int faderX = std::max(nameEnd + 16, x + 192);
                const int tail = 12 + 56 + 12 + 24 + 6 + 24;
                const auto fader = juce::Rectangle<int>(faderX, ry + 10, std::max(120, right - tail - faderX), 14);
                appFaders.push_back({a.key, fader});
                const float pos = kAppLaw.pos(a.muted ? app::Core::kAppMinDb : a.gainDb);
                hFader(g, fader, pos, text, kAppLaw, true);
                g.setFont(fonts::mono(13.f));
                g.setColour(text);
                g.drawText(dbText(a.muted ? -100.f : a.gainDb), fader.getRight() + 12, ry + 6, 56, 22, juce::Justification::centredRight);
                appField(a.key, {fader.getRight() + 12, ry + 6, 56, 22}, 13.f);
                const auto mute = juce::Rectangle<int>(fader.getRight() + 12 + 56 + 12, ry + 6, 24, 22);
                appMutes.push_back({a.key, mute});
                auto key = [&](juce::Rectangle<int> b, const char* t, bool lit) {
                    if (lit) { g.setColour(text); g.fillRoundedRectangle(b.toFloat(), 4.f); }
                    g.setColour(lit ? text : line);
                    g.drawRoundedRectangle(b.toFloat().reduced(0.5f), 4.f, 1.f);
                    g.setFont(fonts::mono(10.f, 500));
                    g.setColour(lit ? bg : dim);
                    g.drawText(t, b, juce::Justification::centred);
                };
                key(mute, "M", a.muted);
                // Pinned: a filled pin in accent; otherwise an outline, brighter on hover.
                const auto pinR = juce::Rectangle<int>(mute.getRight() + 6, ry + 6, 24, 22);
                appPins.push_back({a.key, a.name, a.bundleID, a.pinned, pinR});
                {
                    const auto ic = pinR.withSizeKeepingCentre(16, 16).toFloat();
                    if (a.pinned) icon(g, icons::pin, ic, accent, 1.6f, true);
                    icon(g, icons::pin, ic, a.pinned ? accent : faint.interpolatedWith(text, hv(pinR)), 1.6f);
                }
                if (core.ui().appLevel) {
                    app::AppPeak lv;
                    if (auto it = appLevels.find(a.key); it != appLevels.end()) lv = it->second;
                    stereoBars(g, juce::Rectangle<int>(fader.getX(), ry + 28, fader.getWidth(), 8), a.muted ? 0.f : lv.l, a.muted ? 0.f : lv.r);
                }
                if (!slots.empty()) {
                    int lat = 0;
                    for (auto& v : slots) lat += v.active ? v.latency : 0;
                    const double ms = 1000.0 * lat / rate;
                    g.setFont(fonts::sans(12.f));
                    g.setColour(dim);
                    // Under the name, so the fader keeps the row's width.
                    g.drawFittedText(String(int(slots.size())) + " " + (slots.size() == 1 ? tr("plug_in_lc_3f2e") : tr("plug_ins_4a10"))
                                     + u8(" · ") + num(ms, ms < 10.0 ? 2 : 1) + " ms",
                                     {nameX, ry + 26, std::max(0, faderX - 12 - nameX), 16}, juce::Justification::centredLeft, 1, 0.85f);
                }
            }
            y += kAppH;
            rowLine(x, y, right - x);
            if (!isOpen) continue;
            // The plug-ins read like the drawer's chain table: check mark, name and maker, then ms and smp on the right.
            const int plugX = x + 88;
            constexpr int kMoreW = 120, kSmpW = 56, kMsW = 80;
            const int moreX = right - kMoreW, smpX = moreX - kSmpW, msX = smpX - kMsW;
            bool firstRow = true;
            for (auto& v : slots) {
                g.setColour(firstRow ? line : panelLine);
                g.fillRect(x + 60, y, right - x - 60, 1);
                firstRow = false;
                const bool rowHot = hoveredSlot == v.id;
                if (rowHot) {
                    g.setColour(control);
                    g.fillRoundedRectangle(juce::Rectangle<float>(float(x + 52), float(y + 1), float(right - x - 44), float(kRowH - 2)), 4.f);
                }
                auto mark = juce::Rectangle<int>(x + 60, y, 24, kRowH);
                if (v.failed) {
                    g.setColour(dangerBg);
                    g.fillRect(x + 60, y + 1, right - x - 60, kRowH - 1);
                    icon(g, kReload, mark.withSizeKeepingCentre(14, 14).toFloat(), danger, 2.f);
                } else if (v.active) icon(g, kCheck, mark.withSizeKeepingCentre(16, 16).toFloat(), accent, 2.4f);
                drawerChecks.push_back({v.id, mark});
                g.setFont(fonts::sans(14.f, 500));
                g.setColour(v.failed ? danger : v.active ? text : faint);
                const String nm = u8(v.name);
                const int nw = textWidth(g.getCurrentFont(), nm);
                g.drawText(nm, plugX, y, nw + 2, kRowH, juce::Justification::centredLeft);
                drawerNames.push_back({v.id, {plugX, y, nw, kRowH}});
                g.setFont(fonts::sans(12.f));
                g.setColour(rowHot ? dim : faint);   // `faint` is 4.3:1 on the hover fill
                String fmt = u8(v.format);
                if (fmt == "AudioUnit") fmt = "AU";
                String sub = u8(v.maker) + u8(" · ") + fmt;
                if (!v.pluginName.empty() && u8(v.pluginName) != nm) sub = u8(v.pluginName) + u8(" · ") + sub;
                if (measuringSlot(v.id)) sub = matchReadout();
                g.drawText(v.failed ? tr("plug_in_error_6f31") : sub, plugX + nw + 8, y, std::max(0, msX - plugX - nw - 16), kRowH, juce::Justification::centredLeft);
                const double ms = 1000.0 * v.latency / rate;
                g.setFont(fonts::mono(13.f, rowHot ? 600 : 400));
                g.setColour(text);
                g.drawText(num(ms, ms < 10.0 ? 2 : 1), msX, y, kMsW, kRowH, juce::Justification::centredRight);
                g.setFont(fonts::mono(12.f));
                g.setColour(rowHot ? dim : faint);
                g.drawText(String(v.latency), smpX, y, kSmpW, kRowH, juce::Justification::centredRight);
                if (v.failed) icon(g, kTrash, juce::Rectangle<float>(float(right - 22), float(y + 13), 14.f, 14.f), danger, 1.8f);
                else if (rowHot) {
                    g.setFont(fonts::sans(16.f));
                    g.setColour(dim);
                    g.drawText(u8("⋯"), moreX, y, kMoreW - 8, kRowH, juce::Justification::centredRight);
                }
                drawerMore.push_back({v.id, {moreX + kMoreW - 32, y, 28, kRowH}});
                y += kRowH;
            }
            if (!slots.empty()) rowLine(x + 60, y, right - x - 60);
            g.setFont(fonts::sans(13.f, 600));
            g.setColour(accent);
            const String addT = "+ " + tr("add_plug_in_a669");
            auto add = juce::Rectangle<int>(plugX, y, textWidth(g.getCurrentFont(), addT) + 8, 36);
            g.setColour(accent.interpolatedWith(accentSoft, hv(add)));
            g.drawText(addT, add, juce::Justification::centredLeft);
            appAdds.push_back({a.key, add});
            y += 36;
            rowLine(x, y, right - x);
        }
        {
            g.setFont(fonts::sans(13.f, 600));
            const String pinT = "+ " + tr("pin_app_50fe");
            pinAppHit = {x, y + 4, textWidth(g.getCurrentFont(), pinT) + 8, 36};
            g.setColour(accent.interpolatedWith(accentSoft, hv(pinAppHit)));
            g.drawText(pinT, pinAppHit, juce::Justification::centredLeft);
        }
        // Apps playing outside Zero Hijack, named, with the way to route them.
        juce::StringArray outside;
        for (auto& a : core.outsideApps()) outside.add(u8(a.name));
        outsideNames = outside.joinIntoString(", ");
        routeHelp = {};
        if (!outside.isEmpty()) {
            auto note = area.removeFromTop(28);
            g.setFont(fonts::sans(12.f));
            g.setColour(faint);
            const String t = outsideNames + " " + (outside.size() == 1 ? tr("plays_outside_zero_hijack_5e2a") : tr("play_outside_zero_hijack_8c1b"));
            const int tw = textWidth(g.getCurrentFont(), t);
            g.drawText(t, x, note.getY() + 8, tw + 4, 20, juce::Justification::centredLeft);
            g.setColour(accent);
            g.setFont(fonts::sans(12.f, 500));
            const String how = tr("how_to_route_them");
            routeHelp = {x + tw + 12, note.getY() + 8, textWidth(g.getCurrentFont(), how) + 4, 20};
            g.drawText(how, routeHelp, juce::Justification::centredLeft);
        }
    } else if (s.kind == Strip::Input) {
        const int h = 124;
        const int x = section(g, area, tr("source_8e57"), h);
        int y = area.getY() - h + 14;
        // One dropdown: every mono input and stereo pair the interface offers lives in its menu.
        const String cur = (tr("in_short_7a2d") + " ") + String(s.channel + 1) + (s.mono ? String() : "+" + String(s.channel + 2));
        g.setFont(fonts::sans(13.f, 500));
        const int bw = std::max(120, textWidth(g.getCurrentFont(), cur) + 44);
        sourceHit = {x, y, bw, 28};
        { const float t = hv(sourceHit); g.setColour(control.withAlpha(t)); g.fillRoundedRectangle(sourceHit.toFloat(), 4.f); g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.25f), t)); }
        g.drawRoundedRectangle(sourceHit.toFloat().reduced(0.5f), 4.f, 1.f);
        g.setColour(text);
        g.drawText(cur, sourceHit.withTrimmedLeft(12), juce::Justification::centredLeft);
        icon(g, icons::chevron, juce::Rectangle<float>(float(sourceHit.getRight() - 22), float(sourceHit.getCentreY() - 6), 12.f, 12.f), dim, 2.f);
        y += 40;
        // The same width and columns as the Out meters of an output drawer.
        const int mx = x + 26, mw = std::max(80, area.getRight() - x - 26 - 10 - 50 - 10 - 84);
        dbScale({mx, y, mw, 12});
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("peak_2a70"), mx + mw + 10, y, 50, 12, juce::Justification::centredRight);
        y += 18;
        auto meter = juce::Rectangle<int>(mx, y, mw, 10);
        g.setColour(panelLine);
        g.fillRect(meter);
        const float lin = s.peakL;
        g.setColour(lin >= 1.f ? danger : text);
        g.fillRect(meter.withWidth(int(float(meter.getWidth()) * meterPos(lin))));
        if (s.holdL > 1e-4f) {
            const int tx = meter.getX() + int(float(meter.getWidth()) * meterPos(s.holdL));
            g.setColour(text);
            g.fillRect(tx, meter.getY() - 3, 1, meter.getHeight() + 6);
        }
        g.setFont(fonts::mono(13.f));
        g.setColour(text);
        g.drawText(dbText(toDb(s.holdL)), meter.getRight() + 10, y - 2, 50, 14, juce::Justification::centredRight);
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("gain_is_set_on_the_interface_7d4b"), mx, y + 20, area.getRight() - mx, 16, juce::Justification::centredLeft);
    } else {
        int nIn = 0;
        for (auto& in : core.inputPaths()) ++nIn;
        const bool micOut = s.key == "zh-mic";
        const String dest = micOut ? String("zh-mic") : s.kind == Strip::Main ? String("main") : s.name;
        std::vector<Send> sends;
        if (!micOut) sends.push_back({tr("system_5f1a"), true, core.systemSendDb(dest), "sys:" + dest, {}, {}});
        for (auto& in : core.inputPaths()) {
            const bool on = core.routeOn(in.name, dest);
            const String key = routeKey(in.name, dest);
            sends.push_back({in.name, on, core.routeDb(in.name, dest), on ? key : String(), key, {}});
        }
        (void) nIn;
        const int h = sendGridHeight(sends.size());
        const int x = section(g, area, tr("from_5a3c"), h, kScaleRoom);
        sendGrid(sends, x, area.getY() - h + kScaleRoom + 12);
    }
    {
        const int h = std::max(64, 54 + int(s.slots.size()) * kRowH);
        auto chainArea = area.withHeight(h);
        const int x = section(g, area, tr("chain_7d22"), h);
        const auto info = core.deviceInfo();
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        g.setFont(fonts::sans(14.f, 600));
        g.setColour(text);
        s.chainHit = {chainArea.getX(), chainArea.getY() + 34, kLabelW - 4, 20};
        g.drawFittedText(s.chain + u8(" ▾"), s.chainHit, juce::Justification::centredLeft, 1, 0.9f);
        int y = chainArea.getY() + 4;
        const int right = chainArea.getRight();
        constexpr int kMoreW = 120, kSmpW = 56, kMsW = 80;
        const int moreX = right - kMoreW, smpX = moreX - kSmpW, msX = smpX - kMsW;
        if (bypassed) g.setOpacity(0.5f);
        bool firstRow = true;
        for (auto& v : s.slots) {
            if (!firstRow) { g.setColour(panelLine); g.fillRect(x, y, right - x, 1); }
            firstRow = false;
            const bool rowHot = hoveredSlot == v.id || (preview && hoveredSlot == 0 && v.name == "Pro-L 2");
            if (rowHot) {
                g.setColour(control);
                g.fillRoundedRectangle(juce::Rectangle<float>(float(x - 8), float(y + 1), float(right - x + 16), float(kRowH - 2)), 4.f);
            }
            auto mark = juce::Rectangle<int>(x, y, 24, kRowH);
            if (v.failed) {
                g.setColour(dangerBg);
                g.fillRect(x, y + 1, right - x, kRowH - 1);
                icon(g, kReload, mark.withSizeKeepingCentre(14, 14).toFloat(), danger, 2.f);
            } else if (v.active) {
                icon(g, kCheck, mark.withSizeKeepingCentre(16, 16).toFloat(), accent, 2.4f);
            }
            drawerChecks.push_back({v.id, mark});
            g.setFont(fonts::sans(14.f, 500));
            g.setColour(v.failed ? danger : v.active ? text : faint);
            const String nm = u8(v.name);
            const int nw = textWidth(g.getCurrentFont(), nm);
            g.drawText(nm, x + 28, y, nw + 2, kRowH, juce::Justification::centredLeft);
            drawerNames.push_back({v.id, {x + 28, y, nw, kRowH}});
            g.setFont(fonts::sans(12.f));
            g.setColour(rowHot ? dim : faint);
            String fmt = u8(v.format);
            if (fmt == "AudioUnit") fmt = "AU";
            String sub = u8(v.maker) + u8(" · ") + fmt;
            if (!v.pluginName.empty() && u8(v.pluginName) != nm) sub = u8(v.pluginName) + u8(" · ") + sub;
            if (measuringSlot(v.id)) sub = matchReadout();
            g.drawText(v.failed ? tr("plug_in_error_6f31") : sub, x + 36 + nw, y, std::max(0, msX - x - 44 - nw), kRowH, juce::Justification::centredLeft);
            const double ms = 1000.0 * v.latency / rate;
            g.setFont(fonts::mono(13.f, rowHot ? 600 : 400));
            g.setColour(text);
            g.drawText(num(ms, ms < 10.0 ? 2 : 1), msX, y, kMsW, kRowH, juce::Justification::centredRight);
            g.setFont(fonts::mono(12.f));
            g.setColour(rowHot ? dim : faint);
            g.drawText(String(v.latency), smpX, y, kSmpW, kRowH, juce::Justification::centredRight);
            if (v.failed) icon(g, kTrash, juce::Rectangle<float>(float(right - 22), float(y + 13), 14.f, 14.f), danger, 1.8f);
            else if (rowHot) {
                g.setFont(fonts::sans(16.f));
                g.setColour(dim);
                g.drawText(u8("⋯"), moreX, y, kMoreW - 8, kRowH, juce::Justification::centredRight);
            }
            drawerMore.push_back({v.id, {moreX + kMoreW - 32, y, 28, kRowH}});
            y += kRowH;
        }
        g.setOpacity(1.f);
        if (!s.slots.empty()) rowLine(x, y, chainArea.getRight() - x);
        g.setFont(fonts::sans(13.f, 600));
        g.setColour(accent);
        const String addT = "+ " + tr("add_plug_in_a669");
        drawerAdd = {x + 22, y, textWidth(g.getCurrentFont(), addT) + 8, 36};
        g.setColour(accent.interpolatedWith(accentSoft, hv(drawerAdd)));
        g.drawText(addT, drawerAdd, juce::Justification::centredLeft);
    }
    // To. System fans out to the hardware outputs. An input reaches ZH Mic and, when connected, every output.
    if (s.kind == Strip::System) {
        std::vector<const Strip*> outs;
        for (auto& o : strips)
            if ((o.kind == Strip::Main || o.kind == Strip::Output) && o.key != "zh-mic") outs.push_back(&o);
        const int rowsN = std::max(1, (int(outs.size()) + 1) / 2);
        const int h = kScaleRoom + 16 + rowsN * 36 + 8;
        const int x = section(g, area, tr("to_8f3a"), h, kScaleRoom);
        const int colW = std::max(200, (area.getRight() - x - 40) / 2);
        const int y0 = area.getY() - h + kScaleRoom + 12;
        for (size_t i = 0; i < outs.size(); ++i) {
            const int col = int(i) / rowsN, row = int(i) % rowsN;
            auto cell = juce::Rectangle<int>(x + col * (colW + 40), y0 + row * 36, colW, 28);
            const String dest = outs[i]->kind == Strip::Main ? String("main") : outs[i]->name;
            const float db = core.systemSendDb(dest);
            const bool quiet = outs[i]->muted;
            auto sq = juce::Rectangle<float>(float(cell.getX()), float(cell.getCentreY() - 4), 8.f, 8.f);
            if (quiet) { g.setColour(faint); g.drawRect(sq, 1.5f); }
            else lamp(g, sq, green, true);
            g.setFont(fonts::sans(14.f));
            g.setColour(quiet ? faint : text);
            g.drawFittedText(outs[i]->name, cell.getX() + 20, cell.getY(), 100, cell.getHeight(), juce::Justification::centredLeft, 1, 0.9f);
            auto fader = juce::Rectangle<int>(cell.getX() + 132, cell.getCentreY() - 7, std::max(40, cell.getWidth() - 132 - 58), 14);
            routeFaders.push_back({"sys:" + dest, fader.expanded(0, 8)});
            routeLabels["sys:" + dest] = outs[i]->name;
            if (quiet) g.setOpacity(0.45f);
            hFader(g, fader, kSendLaw.pos(db), quiet ? dim : text, kSendLaw, true);
            g.setOpacity(1.f);
            g.setFont(fonts::mono(13.f));
            g.setColour(quiet ? faint : text);
            g.drawText(dbText(db), cell.getRight() - 54, cell.getY(), 54, cell.getHeight(), juce::Justification::centredRight);
            routeField("sys:" + dest, {cell.getRight() - 54, cell.getY(), 54, cell.getHeight()});
        }
    } else if (s.kind == Strip::Input) {
        const bool toMic = core.routeOn(s.name, "zh-mic");
        const float micDb = core.routeDb(s.name, "zh-mic");
        const String micKey = routeKey(s.name, "zh-mic");
        const String note = tr("mic_in_apps_5d2e");   // the name other apps list as a microphone
        std::vector<const Strip*> outs;
        for (auto& o : strips)
            if ((o.kind == Strip::Main || o.kind == Strip::Output) && o.key != "zh-mic") outs.push_back(&o);
        std::vector<Send> sends;
        sends.push_back({"ZH Mic", toMic, micDb, toMic ? micKey : String(), micKey, toMic ? note : String()});
        for (auto& o : outs) {
            const String dest = o->kind == Strip::Main ? String("main") : o->name;
            const bool on = core.routeOn(s.name, dest);
            const String key = routeKey(s.name, dest);
            sends.push_back({o->name, on, core.routeDb(s.name, dest), on ? key : String(), key, {}});
        }
        const int h = sendGridHeight(sends.size());
        const int x = section(g, area, tr("to_8f3a"), h, kScaleRoom);
        sendGrid(sends, x, area.getY() - h + kScaleRoom + 12);
    }
    // Out: the meters across the section, then the volume under them on the same width, its number with a small unit.
    drawerFader = {};
    if (s.kind == Strip::Main || s.kind == Strip::Output) {
        const int h = 180;
        const int x = section(g, area, tr("out_4b19"), h);
        auto block = juce::Rectangle<int>(x, area.getY() - h + 16, area.getRight() - x, h - 28);
        int y = block.getY();
        const int meterW = std::max(80, block.getWidth() - 26 - 10 - 50 - 10 - 84);
        dbScale({block.getX() + 26, y, meterW, 12});
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("peak_2a70"), block.getX() + 26 + meterW + 10, y, 50, 12, juce::Justification::centredRight);
        g.drawText("LUFS", block.getX() + 26 + meterW + 70, y, 84, 12, juce::Justification::centredRight);
        y += 18;
        float ref = 0.f;
        for (auto& o : strips) if (o.kind == Strip::System) { ref = o.recentPeak; break; }
        const bool havePeak = s.recentPeak > 1e-6f && ref > 1e-6f;
        const float dPeak = havePeak ? 20.f * std::log10(s.recentPeak / ref) : 0.f;
        const bool haveLufs = s.lufs > -100.f && inLufs > -100.f;
        const float dLufs = haveLufs ? s.lufs - inLufs : 0.f;
        juce::Rectangle<int> nums;
        auto noteNum = [&](juce::Rectangle<int> n) { nums = nums.isEmpty() ? n : nums.getUnion(n); };
        auto meterRow = [&](const char* lab, float lin, float hold, bool lufsCell) {
            g.setFont(fonts::label());
            g.setColour(faint);
            g.drawText(lab, block.getX(), y - 2, 16, 14, juce::Justification::centredLeft);
            auto m = juce::Rectangle<int>(block.getX() + 26, y, meterW, 10);
            g.setColour(panelLine);
            g.fillRect(m);
            if (!s.muted && lin > 1e-4f) {
                g.setColour(lin >= 1.f ? danger : text);
                g.fillRect(m.withWidth(std::max(0, int(float(m.getWidth()) * meterPos(lin)))));
            }
            if (!s.muted && hold > 1e-4f) {
                const int tx = m.getX() + int(float(m.getWidth()) * meterPos(hold));
                g.setColour(text);
                g.fillRect(tx, m.getY() - 3, 1, m.getHeight() + 6);
            }
            g.setFont(fonts::mono(13.f));
            g.setColour(text);
            noteNum({m.getRight() + 10, y - 2, 50, 14});
            g.drawText(dbText(toDb(hold)), m.getRight() + 10, y - 2, 50, 14, juce::Justification::centredRight);
            if (lufsCell) {
                g.setFont(fonts::mono(22.f, 300));
                noteNum({m.getRight() + 70, y - 2, 84, 32});
                g.drawText(s.lufs > -100.f ? num(s.lufs, 1) : u8("—"), m.getRight() + 70, y - 2, 84, 32, juce::Justification::centredRight);
            }
            y += 20;
        };
        meterRow("L", s.peakL, s.holdL, true);
        meterRow("R", s.meters == 1 ? 0.f : s.peakR, s.meters == 1 ? 0.f : s.holdR, false);
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(u8("Δ"), block.getX(), y, 16, 12, juce::Justification::centredLeft);
        auto bars = juce::Rectangle<int>(block.getX() + 26, y + 1, meterW, 11);
        auto one = [&](juce::Rectangle<int> bar, float delta) {
            g.setColour(control);
            g.fillRect(bar);
            const int cx = bar.getCentreX();
            const int dw = int(float(bar.getWidth() / 2) * juce::jlimit(-1.f, 1.f, delta / 12.f));
            g.setColour(text);
            if (dw > 0) g.fillRect(cx, bar.getY(), dw, bar.getHeight());
            else if (dw < 0) g.fillRect(cx + dw, bar.getY(), -dw, bar.getHeight());
            g.setColour(dim);
            g.fillRect(cx, bar.getY() - 2, 1, bar.getHeight() + 4);
        };
        one(bars.withHeight(4), havePeak ? dPeak : 0.f);
        one(bars.withTrimmedTop(7).withHeight(4), haveLufs ? dLufs : 0.f);
        g.setFont(fonts::mono(13.f));
        g.setColour(text);
        noteNum({block.getX() + 26 + meterW + 10, y - 2, 50, 14});
        noteNum({block.getX() + 26 + meterW + 70, y - 2, 84, 14});
        g.drawText(havePeak ? dbText(dPeak) : String(u8("—")), block.getX() + 26 + meterW + 10, y - 2, 50, 14, juce::Justification::centredRight);
        g.drawText(haveLufs ? dbText(dLufs) : String(u8("—")), block.getX() + 26 + meterW + 70, y - 2, 84, 14, juce::Justification::centredRight);
        drawerReadout = nums.expanded(4, 4);
        // Volume: the word over the gutter, the fader on the meters' width, the number in the readout column.
        y += 64;   // past the Δ bars: the word, then room for the fader's dB numbers
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("volume_7e5a"), block.getX(), y - 44, 120, 16, juce::Justification::centredLeft);
        drawerFader = {block.getX() + 26, y, meterW, 14};
        hFader(g, drawerFader, faderPos(s), text, kSendLaw, !s.ownLevel);
        const auto volNum = juce::Rectangle<int>(drawerFader.getRight() + 10, y - 9, 144, 32);
        volumeField(s, drawVolume(g, s, volNum, 24.f, 12.f, false).expanded(4, 0), 20.f);
    }
    // Listen: two groups. The selected segment is filled; a non-default choice is pink.
    if (s.listenKey) {
        const int h = 52;
        const int x = section(g, area, tr("listen_3e88"), h);
        const int y = area.getY() - h + 12;
        auto group = [&](int sx, std::initializer_list<std::pair<const char*, String>> items, const String& current, bool channel) {
            g.setFont(fonts::sans(13.f, 500));
            std::vector<int> ws;
            int total = 4;
            for (auto& [name, label] : items) {
                ws.push_back(textWidth(g.getCurrentFont(), label) + 20);
                total += ws.back() + 2;
            }
            total -= 2;
            g.setColour(line);
            g.drawRoundedRectangle(juce::Rectangle<float>(float(sx), float(y), float(total), 28.f).reduced(0.5f), 4.f, 1.f);
            int ax = sx + 2;
            size_t i = 0;
            for (auto& [name, label] : items) {
                const bool def = String(name).isEmpty();
                const bool on = def ? current.isEmpty() : current == name;
                auto b = juce::Rectangle<int>(ax, y + 2, ws[i], 24);
                if (on) {
                    g.setColour(def ? control : altered);
                    g.fillRoundedRectangle(b.toFloat(), 3.f);
                    g.setFont(fonts::sans(13.f, 600));
                    g.setColour(def ? text : onAltered);
                } else {
                    g.setFont(fonts::sans(13.f));
                    g.setColour(dim);
                }
                g.drawText(label, b, juce::Justification::centred);
                listenHits.push_back({def ? String(channel ? "stereo" : "full") : String(name), label, b, on});
                ax += ws[i] + 2;
                ++i;
            }
            return sx + total;
        };
        const int sx = group(x, {{"", tr("stereo_19a2")}, {"mono", tr("mono_2c8b")}, {"side", tr("side_5b07")}, {"left", tr("left_8d1f")}, {"right", tr("right_0e4c")}}, core.monitorChannel(), true);
        group(sx + 24, {{"", tr("full_4f63")}, {"lows", tr("lows_7a30")}, {"lowmids", tr("low_mids_2d95")}, {"mids", tr("mids_6c48")}, {"highs", tr("highs_9b12")}}, core.monitorBand(), false);
    }
    drawerContentH = area.getY() - top + 48;
}

void ConsoleView::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    if (open < 0 || mini) { Component::mouseWheelMove(e, w); return; }
    drawerScroll = std::max(0, drawerScroll - int(w.deltaY * 240.f));
    repaint();
}

// Bypass and altered listening, as one line in the header. The strips underneath do not move.

void ConsoleView::paintStatusNotice(Graphics& g, juce::Rectangle<int> area) {
    backToFull = {};
    if (area.getWidth() < 24) return;
    const bool bypassed = core.bypass();
    const String ch = core.monitorChannel(), band = core.monitorBand();
    const bool alteredOn = ch.isNotEmpty() || band.isNotEmpty();
    if (!bypassed && !alteredOn) return;
    auto textR = area;
    if (alteredOn) {
        g.setFont(fonts::sans(12.f, 600));
        const String back = tr("back_to_stereo_full_2a8e");
        const int bw = textWidth(g.getCurrentFont(), back);
        if (bw + 8 < area.getWidth()) {
            backToFull = textR.removeFromRight(bw).withTrimmedTop(2).withTrimmedBottom(2);
            textR.removeFromRight(10);
            g.setColour(altered);
            g.drawText(back, backToFull, juce::Justification::centredRight);
        }
    }
}

// ------------------------------------------------------------------ mini console (menu bar)

void ConsoleView::paintMini(Graphics& g) {
    g.fillAll(bar);
    auto r = getLocalBounds();
    // Header: Bypass all and the scene picker, both on the right.
    {
        auto h = r.removeFromTop(kHeaderH).reduced(kMiniMargin, 0);
        const bool bypassed = core.bypass();
        settingsButton = {};
        matrixButton = {};
        if (bypassed) {
            g.setFont(fonts::sans(13.f, 600));
            const int w = textWidth(g.getCurrentFont(), tr("bypassed_4d19")) + 20;
            bypassButton = h.removeFromRight(w).withSizeKeepingCentre(w, 24);
            g.setColour(bypass);
            g.fillRoundedRectangle(bypassButton.toFloat(), 12.f);
            g.setColour(onBypass);
            g.drawText(tr("bypassed_4d19"), bypassButton, juce::Justification::centred);
        } else {
            bypassButton = h.removeFromRight(28).withSizeKeepingCentre(28, 28);
            const float bt = hv(bypassButton);
            g.setColour(control.withAlpha(bt));
            g.fillRoundedRectangle(bypassButton.toFloat(), 4.f);
            g.setColour(ctlEdge.interpolatedWith(ctlEdge.brighter(0.2f), bt));
            g.drawRoundedRectangle(bypassButton.toFloat().reduced(0.5f), 4.f, 1.f);
            g.setColour(dim.interpolatedWith(text, bt));
            g.drawRect(bypassButton.withSizeKeepingCentre(8, 8).toFloat(), 1.5f);
        }
        h.removeFromRight(8);
        const String scene = core.currentScene().isNotEmpty() ? core.currentScene() : tr("no_scene_6b0f");
        g.setFont(fonts::sans(15.f, 600));
        g.setColour(core.currentScene().isNotEmpty() ? text : faint);
        const int sw = std::min(textWidth(g.getCurrentFont(), scene), std::max(0, h.getWidth() - 40));
        scenePicker = h.removeFromRight(8 + sw + 22);
        { const float t = hv(scenePicker); g.setColour(control.withAlpha(t)); g.fillRoundedRectangle(scenePicker.reduced(0, 6).toFloat(), 4.f); g.setColour((core.currentScene().isNotEmpty() ? text : faint).interpolatedWith(text, t)); }
        g.drawText(scene, scenePicker.getX() + 8, scenePicker.getY(), sw + 2, scenePicker.getHeight(), juce::Justification::centredLeft, true);
        icon(g, icons::chevron, juce::Rectangle<float>(float(scenePicker.getX() + 12 + sw), float(scenePicker.getCentreY() - 6), 12.f, 12.f), dim, 2.f);
        // On the left: where sound goes (a name that opens the output menu), and a red word when something is wrong.
        mainOutputHit = {};
        const bool away = core.mainOutputAway();
        const String shown = away ? core.preferredDevice() + u8(" · ") + tr("absent_77e0") : core.mainDevice(app::Core::Dir::Output).name;
        g.setFont(fonts::sans(13.f, 500));
        const int nw = std::min(textWidth(g.getCurrentFont(), shown), std::max(0, h.getWidth() - 30));
        if (nw > 20) {
            mainOutputHit = h.removeFromLeft(8 + nw + 22);
            const float t = hv(mainOutputHit);
            g.setColour(control.withAlpha(t));
            g.fillRoundedRectangle(mainOutputHit.reduced(0, 6).toFloat(), 4.f);
            g.setColour((away ? faint : dim).interpolatedWith(text, t));
            g.drawText(shown, mainOutputHit.getX() + 8, mainOutputHit.getY(), nw + 2, mainOutputHit.getHeight(), juce::Justification::centredLeft, true);
            icon(g, icons::chevron, juce::Rectangle<float>(float(mainOutputHit.getX() + 12 + nw), float(mainOutputHit.getCentreY() - 6), 12.f, 12.f), dim, 2.f);
        }
        if (const int problems = problemCount(); problems > 0 || !core.running()) {
            const String t = u8("✕ ") + (problems > 0 ? String(problems) : tr("stopped_c2df"));
            const int pw = textWidth(g.getCurrentFont(), t);
            if (h.getWidth() > pw + 8) { g.setColour(danger); g.drawText(t, h.getX() + 4, h.getY(), pw + 2, h.getHeight(), juce::Justification::centredLeft); }
        }
    }
    g.setColour(panelLine);
    g.fillRect(r.removeFromTop(1));
    // Apps: what plays through System, one horizontal fader each with its stereo meter right under it.
    appFaders.clear();
    appMutes.clear();
    {
        const auto rows = core.appRows();
        const int shown = int(std::min<size_t>(rows.size(), size_t(kMiniMaxApps)));
        if (shown > 0) {
            auto label = r.removeFromTop(kMiniAppsLabel);
            g.setFont(fonts::label());
            g.setColour(faint);
            g.drawText(tr("apps_b71c"), label.getX() + kMiniMargin, label.getY() + 8, 120, 16, juce::Justification::centredLeft);
            for (int i = 0; i < shown; ++i) {
                const auto& a = rows[size_t(i)];
                auto row = r.removeFromTop(kMiniAppH);
                juce::Graphics::ScopedSaveState st(g);
                if (!a.playing) g.setOpacity(0.55f);
                const int x0 = row.getX() + kMiniMargin, right = row.getRight() - kMiniMargin;
                drawAppIcon(g, a.bundleID, a.name, juce::Rectangle<float>(float(x0), float(row.getY() + 4), 18.f, 18.f));
                String nm = a.name;
                if (nm.endsWith(" Browser")) nm = nm.dropLastCharacters(8);
                g.setFont(fonts::sans(12.f, 500));
                g.setColour(text);
                g.drawText(nm, x0 + 26, row.getY() + 2, 82, 22, juce::Justification::centredLeft, true);
                const auto fader = juce::Rectangle<int>(x0 + 116, row.getY() + 6, std::max(40, right - 48 - 8 - (x0 + 116)), 14);
                appFaders.push_back({a.key, fader});
                const float pos = kAppLaw.pos(a.muted ? app::Core::kAppMinDb : a.gainDb);
                hFader(g, fader, pos, text, kAppLaw);
                g.setFont(fonts::mono(11.f));
                g.setColour(text);
                g.drawText(dbText(a.muted ? -100.f : a.gainDb), right - 48, row.getY() + 2, 48, 22, juce::Justification::centredRight);
                appField(a.key, {right - 48, row.getY() + 2, 48, 22}, 11.f);
                if (core.ui().appLevel) {
                    app::AppPeak lv;
                    if (auto it = appLevels.find(a.key); it != appLevels.end()) lv = it->second;
                    stereoBars(g, juce::Rectangle<int>(fader.getX(), row.getY() + 24, fader.getWidth(), 8), a.muted ? 0.f : lv.l, a.muted ? 0.f : lv.r);
                }
            }
            g.setColour(panelLine);
            g.fillRect(r.removeFromTop(1));
        }
    }
    const bool selected = open >= 0 && size_t(open) < strips.size();
    auto stripsR = (selected ? r.removeFromTop(196) : r).reduced(8, 0);
    // Group labels over the strips, then the strips with a divider between inputs and outputs.
    int inputs = 0;
    for (auto& s : strips) inputs += (s.kind == Strip::System || s.kind == Strip::Input) ? 1 : 0;
    const int n = int(strips.size());
    const int w = n > 0 ? (stripsR.getWidth() - 1) / n : 0;
    auto labels = stripsR.removeFromTop(24);
    g.setFont(fonts::label());
    g.setColour(faint);
    g.drawText(tr("inputs_5c71"), labels.getX() + 12, labels.getY() + 6, inputs * w, 16, juce::Justification::centredLeft);
    g.drawText(tr("outputs_3a9e"), labels.getX() + inputs * w + 13, labels.getY() + 6, (n - inputs) * w, 16, juce::Justification::centredLeft);
    int x = stripsR.getX();
    for (int i = 0; i < n; ++i) {
        if (i == inputs) { g.setColour(line); g.fillRect(x, stripsR.getY(), 1, stripsR.getHeight()); x += 1; }
        paintMiniStrip(g, strips[size_t(i)], {x, stripsR.getY(), w, stripsR.getHeight()}, i == open);
        x += w;
    }
    drawerChecks.clear();
    drawerNames.clear();
    drawerMore.clear();
    drawerAdd = drawerClose = {};
    if (!selected) return;
    // The selected strip's chain.
    auto& s = strips[size_t(open)];
    g.setColour(line);
    g.fillRect(r.removeFromTop(1));
    auto c = r.reduced(kMiniMargin, 10);
    auto head = c.removeFromTop(28);
    drawerClose = head.removeFromRight(24).withSizeKeepingCentre(24, 24);
    icon(g, icons::close, drawerClose.reduced(5).toFloat(), dim.interpolatedWith(text, hv(drawerClose)), 2.f);
    g.setFont(fonts::label());
    g.setColour(faint);
    const String lbl = tr("chain_7d22") + u8(" · ") + s.name;
    const int lw = std::min(textWidth(g.getCurrentFont(), lbl) + 4, head.getWidth() * 45 / 100);
    g.drawText(lbl, head.removeFromLeft(lw), juce::Justification::centredLeft, true);
    g.setFont(fonts::sans(13.f, 500));
    g.setColour(matchingStrip(s) || s.slots.empty() ? faint : text);
    g.drawText(matchingStrip(s) ? matchReadout() : s.chain, head.withTrimmedLeft(12), juce::Justification::centredLeft, true);
    const auto info = core.deviceInfo();
    const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
    for (auto& v : s.slots) {
        auto row = c.removeFromTop(32);
        g.setColour(panelLine);
        g.fillRect(row.getX(), row.getY(), row.getWidth(), 1);
        auto mark = row.removeFromLeft(22);
        if (v.failed) icon(g, kReload, mark.withSizeKeepingCentre(13, 13).toFloat(), danger, 2.f);
        else if (v.active) icon(g, kCheck, mark.withSizeKeepingCentre(14, 14).toFloat(), accent, 2.4f);
        drawerChecks.push_back({v.id, mark});
        auto more = row.removeFromRight(18);
        icon(g, icons::more, more.withSizeKeepingCentre(14, 14).toFloat(), faint, 2.f);
        drawerMore.push_back({v.id, more});
        g.setFont(fonts::mono(12.f));
        g.setColour(dim);
        g.drawText(num(1000.0 * v.latency / rate, 2), row.removeFromRight(56), juce::Justification::centredRight);
        g.setFont(fonts::sans(13.f, 500));
        g.setColour(v.failed ? danger : v.active ? text : faint);
        const bool measuring = measuringSlot(v.id);
        const String nm = measuring ? matchReadout() : u8(v.name);
        if (measuring) g.setColour(faint);
        const int nw = std::min(row.getWidth(), textWidth(g.getCurrentFont(), nm));
        g.drawFittedText(nm, row, juce::Justification::centredLeft, 1, 0.9f);
        drawerNames.push_back({v.id, row.withWidth(nw)});
    }
    if (s.kind != Strip::System) {
        auto row = c.removeFromTop(32);
        g.setColour(panelLine);
        g.fillRect(row.getX(), row.getY(), row.getWidth(), 1);
        g.setFont(fonts::sans(13.f, 500));
        g.setColour(accent);
        const String addT = "+ " + tr("add_plug_in_a669");
        drawerAdd = row.withWidth(textWidth(g.getCurrentFont(), addT) + 8);
        g.setColour(accent.interpolatedWith(accentSoft, hv(drawerAdd)));
        g.drawText(addT, drawerAdd, juce::Justification::centredLeft);
    }
}

int ConsoleView::miniHeight() const {
    const int n = int(std::min<size_t>(core.appRows().size(), size_t(kMiniMaxApps)));
    return kMiniHeight + (n > 0 ? kMiniAppsLabel + n * kMiniAppH + 1 : 0);
}

void ConsoleView::stereoBars(Graphics& g, juce::Rectangle<int> a, float left, float right) const {
    const float v[2] = {left, right};
    for (int ch = 0; ch < 2; ++ch) {
        const auto bar = juce::Rectangle<int>(a.getX(), a.getY() + ch * 5, a.getWidth(), 3);
        g.setColour(panelLine);
        g.fillRect(bar);
        if (v[ch] > 1e-4f) {
            g.setColour(v[ch] >= 1.f ? danger : text);
            g.fillRect(bar.withWidth(std::max(0, int(float(bar.getWidth()) * meterPos(v[ch])))));
        }
    }
}

void ConsoleView::paintMiniStrip(Graphics& g, Strip& s, juce::Rectangle<int> r, bool selected) {
    if (selected) { g.setColour(navOn); g.fillRect(r); }
    auto c = r.reduced(8, 4);
    // Name (click selects), latency.
    s.header = r.withHeight(44);
    g.setFont(fonts::sans(12.f, 600));
    g.setColour(s.muted ? faint : text);
    g.drawFittedText(s.name, c.removeFromTop(18), juce::Justification::centredLeft, 1, 0.8f);
    g.setFont(fonts::mono(11.f));
    g.setColour(s.bypassed ? bypass : faint);
    g.drawText(s.kind == Strip::System ? String() : num(s.latencyMs, s.latencyMs < 10 ? 2 : 1), c.removeFromTop(16), juce::Justification::centredLeft);
    // M key at the bottom, the volume number above it.
    s.keyM = c.removeFromBottom(24).withSizeKeepingCentre(28, 24);
    g.setColour(s.muted ? text : control);
    g.fillRoundedRectangle(s.keyM.toFloat(), 4.f);
    g.setFont(fonts::sans(11.f, 600));
    g.setColour(s.muted ? bg : dim);
    g.drawText("M", s.keyM, juce::Justification::centred);
    s.keyB = s.keyK = {};
    const auto volR = c.removeFromBottom(22);
    if (s.hasFader) volumeField(s, drawVolume(g, s, volR, 14.f, 10.f, true).expanded(3, 0), 13.f);
    // Meter (two thin bars) and fader.
    auto mf = c.reduced(0, 6);
    auto meters = mf.removeFromLeft(12);
    meterMarks(g, meters, meters.getX() + 13);
    for (int ch = 0; ch < 2; ++ch) {
        auto m = meters.removeFromLeft(5);
        meters.removeFromLeft(2);
        g.setColour(control);
        g.fillRect(m);
        const int fh = int(float(m.getHeight()) * meterPos(ch == 0 ? s.peakL : s.peakR));
        g.setColour(s.muted ? fainter : text);
        g.fillRect(m.withTrimmedTop(m.getHeight() - fh));
    }
    s.fader = {};
    if (s.hasFader) {
        s.fader = mf.withTrimmedLeft(4).withWidth(std::min(24, mf.getWidth() - 4));
        auto track = s.fader.withSizeKeepingCentre(2, s.fader.getHeight());
        g.setColour(line);
        g.fillRect(track);
        if (!s.ownLevel) vFaderMarks(g, track, s.fader.getRight() + 1);
        const int y = track.getBottom() - int(float(track.getHeight()) * faderPos(s));
        g.setColour(text);
        g.fillRect(s.fader.getX() + 2, y - 1, s.fader.getWidth() - 4, 2);
    }
    s.checks.clear();
    s.names.clear();
    s.add = {};
}

void ConsoleView::openDrawer(int strip) {
    if (renaming && renameIndex != strip) commitRename();
    if (wantRename >= 0 && wantRename != strip) wantRename = -1;
    if (strip < 0) {
        if (renaming || nameEdit.isVisible()) cancelRename();
        else wantRename = -1;
        if (open >= 0 && !reduceMotion && !preview && isShowing()) {   // keep a picture of the drawer view to fade it out
            closeShot = createComponentSnapshot(getLocalBounds(), false, 1.0f);   // 1x is plenty for a 150 ms fade-out
            closeStartMs = juce::Time::getMillisecondCounterHiRes();
            kickMotion();
        }
    }
    if (strip >= 0 && strip != open && !reduceMotion && !preview) {   // the new drawer's content slides in and fades
        drawerSlideDir = open >= 0 ? (strip > open ? 1 : -1) : 0;   // from a drawer to its right: comes in from the right; none open: from above
        drawerStartMs = juce::Time::getMillisecondCounterHiRes();
        kickMotion();
    }
    open = strip;
    drawerScroll = 0;
    rebuild();
}

bool ConsoleView::keyPressed(const juce::KeyPress& k) {
    if (k == juce::KeyPress::escapeKey && renaming) { cancelRename(); return true; }
    if (k == juce::KeyPress::escapeKey && open >= 0) { openDrawer(-1); return true; }
    return false;
}

// ------------------------------------------------------------------ interaction

void ConsoleView::showFooterMenu() {
    juce::PopupMenu m;
    const auto buffers = core.bufferSizes();
    const uint32_t chosen = core.engineConfig().bufferFrames;
    const int actual = int(core.deviceInfo().bufferFrames);
    m.addSectionHeader(tr("buffer_size_7b3e"));
    if (!buffers.empty()) {
        for (size_t i = 0; i < buffers.size(); ++i)
            m.addItem(int(i) + 1, String(int(buffers[i])) + tr("samples_fce1"), true, buffers[i] == chosen);
        m.addItem(1000, tr("buffer_default_4d1a"), true, chosen == 0);
    } else if (core.bufferSetByDevice()) {
        m.addItem(-1, String(actual) + tr("samples_fce1") + u8(" · ") + tr("buffer_set_by_device_5b21"), false, false);
    } else if (actual > 0) {
        m.addItem(-1, String(actual) + tr("samples_fce1"), false, false);
    }
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(footerHit)),
                    [this, buffers](int r) {
                        if (r == 1000) core.setBuffer(0);
                        else if (r > 0 && r <= int(buffers.size())) core.setBuffer(buffers[size_t(r - 1)]);
                    });
}

void ConsoleView::resetMeasurements(Strip& s) {
    s.maxPeakDb = -100.f;
    s.holdL = 0.f;
    s.holdR = 0.f;
    s.hist.fill(0.f);
    s.histPos = 0;
    s.holdAgeL = s.holdAgeR = 0;
    s.recentPeak = 0.f;
    // System's numbers are the input. The main strip's loudness is the output. Other strips keep their own peaks.
    if (s.kind == Strip::System) {
        inLufs = -200.f;
        s.lufs = -200.f;
        core.resetLoudness(true, false);
    } else if (s.kind == Strip::Main) {
        s.lufs = -200.f;
        core.resetLoudness(false, true);
    }
    repaint();
}

void ConsoleView::mouseDown(const juce::MouseEvent& e) {
    const auto p = e.getPosition();
    dragStrip = -1;
    dragDrawerFader = false;
    dragApp = {};
    dragRoute = {};
    dragWidth = false;
    dragFader = false;
    if (renaming && !nameEdit.getBounds().contains(p)) commitRename();
    if (!e.mods.isPopupMenu())
        for (auto& f : dbFields)
            if (f.r.contains(p)) { dbEntry.begin(f); return; }
    if (e.mods.isPopupMenu()) {
        for (auto& s : strips)   // a plug-in row, in the console or in the drawer: move, match, remove
            for (auto* list : {&s.checks, &s.names})
                for (auto& [id, r] : *list)
                    if (r.contains(p)) { showSlotMenu(id, r); return; }
        for (auto* list : {&drawerChecks, &drawerNames})
            for (auto& [id, r] : *list)
                if (r.contains(p)) { showSlotMenu(id, r); return; }
        for (size_t i = 0; i < strips.size(); ++i) {
            auto& s = strips[i];
            const bool onTitle = open == int(i) && p.y >= stripsArea().getY() + kCompactH && drawerTitle.contains(p);
            const bool onStrip = p.x >= s.header.getX() && p.x < s.header.getRight() && p.y >= s.header.getY()
                                 && (open < 0 || p.y < stripsArea().getY() + kCompactH);
            if (!onStrip && !onTitle) continue;
            juce::PopupMenu m;
            m.addItem(3, tr("bypass_0a5c"), true, core.bypass() || core.endpointBypassed(s.key));
            if (s.kind != Strip::System) m.addItem(4, tr("mute_3d6a"), true, s.muted);
            if (renamable(s)) m.addItem(2, tr("rename_4e18"));
            if (removable(s)) {
                m.addSeparator();
                m.addItem(1, s.kind == Strip::Output ? tr("remove_output_4c8e") : tr("remove_input_2b5d"));
            }
            const auto kind = s.kind;
            const String name = s.name;
            const String key = s.key;
            const auto area = onTitle ? drawerTitle : s.header.withHeight(28);
            m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(area)),
                            [this, kind, name, key](int r) {
                                if (r == 2) {
                                    for (size_t n = 0; n < strips.size(); ++n)
                                        if (strips[n].kind == kind && strips[n].name == name) { beginRename(int(n)); break; }
                                } else if (r == 3) {
                                    core.setEndpointBypassed(key, !core.endpointBypassed(key));
                                    rebuild();
                                } else if (r == 4) {
                                    for (auto& st : strips)
                                        if (st.kind == kind && st.name == name) { toggleMute(st); break; }
                                } else if (r == 1) {
                                    if (kind == Strip::Output) core.removeOutputPath(name);
                                    else core.removeInputPath(name);
                                    openDrawer(-1);
                                }
                            });
            return;
        }
        return;
    }
    if (bypassButton.contains(p)) { core.setBypass(!core.bypass()); rebuild(); return; }
    if (backToFull.contains(p)) { core.toggleMonitor("off"); rebuild(); return; }
    if (settingsButton.contains(p)) { if (onSettings) onSettings(); return; }
    if (matrixButton.contains(p)) { if (onMatrix) onMatrix(); return; }
    if (scenePicker.contains(p)) { showSceneMenu(); return; }
    if (const int at = latencyAt(p); at >= 0) {
        if (onLatency) onLatency(localAreaToGlobal(open >= 0 ? drawerLatency : strips[size_t(at)].latency), strips[size_t(at)].slots, strips[size_t(at)].latencyParts, true);
        return;
    }
    if (!mini && mainInputHit.contains(p)) { showMainDeviceMenu(false); return; }
    if (mainOutputHit.contains(p)) { showMainDeviceMenu(true); return; }
    if (!mini && addSecondaryHit.contains(p)) { showAddSecondaryMenu(); return; }
    if (!mini)
        for (auto& [uid, r] : secondaryHits)
            if (r.contains(p)) { showSecondaryMenu(uid, r); return; }
    if (!mini && addOutput.contains(p)) { showAddOutputMenu(); return; }
    if (!mini && addInput.contains(p)) { showAddInputMenu(); return; }
    if (!mini && faderHandleHit.contains(p)) {
        if (e.getNumberOfClicks() == 2) {   // back to filling the window
            auto prefs = core.uiPrefs();
            prefs.faderHeight = 0;
            core.setUiPrefs(prefs);
            repaint();
            return;
        }
        faderDragOrigin = faderLive;
        faderHeight = faderLive;
        dragFader = true;
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        return;
    }
    if (const int edge = mini ? -1 : edgeAt(p); edge >= 0) {
        auto prefs = core.uiPrefs();
        if (e.getNumberOfClicks() == 2) {   // back to the design width: this strip, or all of them with Option
            if (e.mods.isAltDown()) { prefs.stripWidths.clear(); prefs.stripWidth = 0; }
            else prefs.stripWidths.erase(strips[size_t(edge)].name);
            core.setUiPrefs(prefs);
            repaint();
            return;
        }
        widthStrip = edge;
        widthAll = e.mods.isAltDown();   // Option: every strip together
        widthDragOrigin = size_t(edge) < stripWs.size() ? stripWs[size_t(edge)] : kStripDesign;
        stripWidth = widthDragOrigin;
        dragWidth = true;
        setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        return;
    }
    if (p.y < kHeaderH) { if (onDragWindow) onDragWindow(e.getNumberOfClicks() == 2); return; }
    if (mini)
        for (auto& [key, r] : appFaders)
            if (r.expanded(0, 6).contains(p)) {
                if (e.getNumberOfClicks() == 2) { core.setAppGain(key, 0.f); rebuild(); return; }
                dragApp = key;
                mouseDrag(e);
                return;
            }
    if (open >= 0 && size_t(open) < strips.size()) {
        auto& s = strips[size_t(open)];
        if (p.y >= stripsArea().getY() + kCompactH && drawerTitle.contains(p)) { beginRename(open); return; }
        if (!mini && drawerKeys.contains(p)) { toggleVolumeKeys(s); return; }
        if (drawerRemove.contains(p)) {
            if (s.kind == Strip::Output) core.removeOutputPath(s.name);
            else if (s.kind == Strip::Input) core.removeInputPath(s.name);
            openDrawer(-1);
            return;
        }
        if (!mini && drawerMute.contains(p)) { toggleMute(s); return; }
        if (!mini && drawerBypass.contains(p)) { core.setEndpointBypassed(s.key, !core.endpointBypassed(s.key)); rebuild(); return; }
        if (sourceHit.contains(p)) { showSourceMenu(s.name); return; }
        for (auto& [key, r] : routeConnects)
            if (r.contains(p)) {
                String input, dest;
                if (splitRoute(key, input, dest)) {
                    core.setRouteOn(input, dest, !core.routeOn(input, dest));
                    core.broadcast();
                    rebuild();
                }
                return;
            }
        for (auto& [name, r] : routeFaders)
            if (r.contains(p)) {
                if (e.getNumberOfClicks() == 2) {
                    if (name.startsWith("sys:")) core.setSystemSendDb(name.fromFirstOccurrenceOf(":", false, false), 0.f);
                    else {
                        String input, dest;
                        if (splitRoute(name, input, dest)) core.setRouteDb(input, dest, 0.f);
                    }
                    core.broadcast();
                    rebuild();
                    return;
                }
                dragRoute = name;
                mouseDrag(e);
                return;
            }
        if (s.chainHit.contains(p)) { showChainMenu(open, s.chainHit); return; }
        if (drawerAdd.contains(p)) { if (onAddPlugin) onAddPlugin(s.key); return; }
        if (routeHelp.contains(p)) { if (onRoutingHelp) onRoutingHelp(outsideNames); return; }
        if (drawerReadout.contains(p)) { resetMeasurements(s); return; }
        if (!mini && drawerFader.contains(p)) {
            if (e.getNumberOfClicks() == 2) { zeroStrip(s); return; }
            dragStrip = open;
            dragDrawerFader = true;
            mouseDrag(e);
            return;
        }
        for (auto& [id, r] : drawerChecks)
            if (r.contains(p)) {
                bool failed = false;
                for (auto& v : s.slots) failed = failed || (v.id == id && v.failed);
                if (failed) core.retrySlot(id); else core.toggleActive(id);
                rebuild();
                return;
            }
        for (auto& [id, r] : drawerMore)
            if (r.contains(p)) {
                bool failed = false;
                for (auto& v : s.slots) failed = failed || (v.id == id && v.failed);
                if (failed) { core.removeSlot(id); rebuild(); } else showSlotMenu(id, r);   // a failed row's trash removes it at once
                return;
            }
        for (auto& [id, r] : drawerNames)
            if (r.contains(p)) { core.openEditor(id); return; }
        for (auto& [key, r] : appMutes)
            if (r.contains(p)) { for (auto& a : core.appRows()) if (a.key == key) core.setAppMuted(key, !a.muted); repaint(); return; }
        for (auto& pin : appPins)
            if (pin.r.contains(p)) { core.setAppPinned(pin.key, pin.name, pin.bundleID, !pin.pinned); rebuild(); return; }
        if (pinAppHit.contains(p)) { showPinMenu(); return; }
        for (auto& [key, r] : appFaders)
            if (r.expanded(0, 6).contains(p)) {
                if (e.getNumberOfClicks() == 2) { core.setAppGain(key, 0.f); rebuild(); return; }
                dragApp = key;
                mouseDrag(e);
                return;
            }
        for (auto& [key, r] : appChevrons)
            if (r.contains(p)) { if (!openApps.erase(key)) openApps.insert(key); repaint(); return; }
        for (auto& [key, r] : appAdds)
            if (r.contains(p)) { if (onAddPlugin) onAddPlugin(key); return; }
        for (auto& [name, label, r, on] : listenHits)
            if (r.contains(p)) {
                const bool channel = name == "stereo" || name == "mono" || name == "side" || name == "left" || name == "right";
                const String cur = channel ? core.monitorChannel() : core.monitorBand();
                // Stereo and Full clear the group. Pressing the active segment again does the same: mono returns to stereo,
                // a band returns to full, and the other group stays as it is.
                if (name == "stereo" || name == "full") { if (cur.isNotEmpty()) core.toggleMonitor(cur); }
                else core.toggleMonitor(name);
                rebuild();
                return;
            }
    }
    if (!mini && footerHit.contains(p)) { showFooterMenu(); return; }
    if (!mini && dropoutsHit.contains(p)) { core.resetCounters(); repaint(); return; }
    for (size_t i = 0; i < strips.size(); ++i) {
        auto& s = strips[i];
        for (auto& [id, r] : s.checks)
            if (r.contains(p)) {
                bool failed = false;
                for (auto& v : s.slots) failed = failed || (v.id == id && v.failed);
                if (failed) core.retrySlot(id); else core.toggleActive(id);
                rebuild();
                return;
            }
        for (auto& [id, r] : s.names)
            if (r.contains(p)) { core.openEditor(id); return; }
        if (s.add.contains(p)) { if (onAddPlugin) onAddPlugin(s.key); return; }
        if (open < 0 && !mini && s.routeHit.contains(p)) { showRouteMenu(int(i), s.routeHit); return; }
        if (open < 0 && !mini && s.chainHit.contains(p)) { showChainMenu(int(i), s.chainHit); return; }
        if (s.keyM.contains(p)) { toggleMute(s); return; }
        if (s.keyB.contains(p)) { core.setEndpointBypassed(s.key, !core.endpointBypassed(s.key)); rebuild(); return; }
        if (s.keyK.contains(p)) { toggleVolumeKeys(s); return; }
        if (open < 0 && !mini && s.readout.contains(p)) { resetMeasurements(s); return; }
        if (s.lampHit.contains(p)) { toggleMute(s); return; }
        if (s.header.contains(p)) { openDrawer(open == int(i) ? -1 : int(i)); if (onOpen) onOpen(int(i)); return; }
        if (s.fader.contains(p) && s.hasFader) {
            if (e.getNumberOfClicks() == 2) { zeroStrip(s); return; }
            dragStrip = int(i);
            mouseDrag(e);
            return;
        }
    }
    // A click on the strip row that lands on no strip (the gap, the empty end) goes back to the console.
    if (!mini && open >= 0 && stripsArea().withHeight(kCompactH).contains(p)) openDrawer(-1);
}

void ConsoleView::mouseDrag(const juce::MouseEvent& e) {
    if (dragFader) {
        faderHeight = juce::jlimit(kFaderMin, std::max(kFaderMin, faderMaxLive), faderDragOrigin - e.getDistanceFromDragStartY());   // up makes it longer
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        repaint();
        return;
    }
    if (dragWidth) {
        stripWidth = juce::jlimit(kStripMin, kStripMax, widthDragOrigin + e.getDistanceFromDragStartX() / (widthAll ? std::max(1, int(strips.size())) : 1));
        int total = 0;
        for (size_t i = 0; i < stripWs.size(); ++i) total += (widthAll || int(i) == widthStrip) ? stripWidth : stripWs[i];
        growWindowFor(total);
        setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        repaint();
        return;
    }
    if (dragRoute.isNotEmpty()) {
        for (auto& [name, r] : routeFaders)
            if (name == dragRoute) {
                const float pos = juce::jlimit(0.f, 1.f, float(e.getPosition().x - r.getX()) / float(std::max(1, r.getWidth())));
                const float db = snapUnity(kSendLaw.db(pos), e.mods);
                if (name.startsWith("sys:")) core.setSystemSendDb(name.fromFirstOccurrenceOf(":", false, false), db);
                else {
                    String input, dest;
                    if (splitRoute(name, input, dest)) core.setRouteDb(input, dest, db);
                }
                repaint();
            }
        return;
    }
    if (dragApp.isNotEmpty()) {
        for (auto& [key, r] : appFaders)
            if (key == dragApp) {
                const float pos = juce::jlimit(0.f, 1.f, float(e.getPosition().x - r.getX()) / float(std::max(1, r.getWidth() - 2)));
                const float db = snapUnity(kAppLaw.db(pos), e.mods);
                for (auto& a : core.appRows()) if (a.key == key && a.muted) core.setAppMuted(key, false);
                core.setAppGainLive(key, db);
                repaint();
            }
        return;
    }
    if (dragStrip < 0 || size_t(dragStrip) >= strips.size()) return;
    auto& s = strips[size_t(dragStrip)];
    const float pos = dragDrawerFader ? float(e.getPosition().x - drawerFader.getX()) / float(std::max(1, drawerFader.getWidth()))
                                      : 1.f - float(e.getPosition().y - s.fader.getY()) / float(std::max(1, s.fader.getHeight()));
    if (s.ownLevel) { applyLevel(s, pos); return; }
    applyVolume(s, snapUnity(kSendLaw.db(juce::jlimit(0.f, 1.f, pos)), e.mods));
}

void ConsoleView::mouseUp(const juce::MouseEvent& e) {
    if (dragFader) {
        if (e.getDistanceFromDragStartY() != 0) {
            auto prefs = core.uiPrefs();
            prefs.faderHeight = slotsExtra == 0 ? 0 : faderHeight;   // back at four slots is the default
            core.setUiPrefs(prefs);
        }
        dragFader = false;
    }
    if (dragWidth) {
        if (e.getDistanceFromDragStartX() != 0) {
            auto prefs = core.uiPrefs();
            const int w = juce::jlimit(kStripMin, kStripMax, stripWidth);
            if (widthAll) { prefs.stripWidth = w; prefs.stripWidths.clear(); }
            else if (widthStrip >= 0 && size_t(widthStrip) < strips.size()) prefs.stripWidths[strips[size_t(widthStrip)].name] = w;
            core.setUiPrefs(prefs);
        }
        dragWidth = false;
        widthStrip = -1;
    }
    const bool was = dragStrip >= 0 || dragApp.isNotEmpty() || dragRoute.isNotEmpty();
    dragStrip = -1;
    dragDrawerFader = false;
    dragApp = {};
    dragRoute = {};
    atUnity = false;
    if (was) core.broadcast();
}

void ConsoleView::zeroStrip(Strip& s) {
    if (s.ownLevel) return;   // the device's own volume has no unity: a reset would mean full volume
    if (s.kind == Strip::Main) core.setMainGainDb(0.f);
    else if (s.kind == Strip::Output && s.key != "zh-mic") core.setOutputGainDb(s.name, 0.f);
    else if (s.kind == Strip::Input) core.setInputGainDb(s.name, 0.f);
    else return;
    core.broadcast();
    rebuild();
}

bool ConsoleView::removable(const Strip& s) const {
    if (s.kind == Strip::Input) return true;
    if (s.kind == Strip::Output && s.key != "zh-mic") return core.outputRemovable(s.name);
    return false;
}

bool ConsoleView::renamable(const Strip& s) const {
    if (s.kind == Strip::System) return false;
    if (s.kind == Strip::Output && s.key == "zh-mic") return false;
    return s.kind == Strip::Input || s.kind == Strip::Main || s.kind == Strip::Output;
}

bool ConsoleView::takesVolumeKeys(const Strip& s) { return s.kind == Strip::Main || (s.kind == Strip::Output && s.key != "zh-mic"); }

void ConsoleView::toggleVolumeKeys(const Strip& s) {
    core.setVolumeKeysTarget(s.volumeKeys ? String() : s.kind == Strip::Main ? String("main") : s.name);
    rebuild();
}

void ConsoleView::beginRename(int strip) {
    if (strip < 0 || size_t(strip) >= strips.size() || !renamable(strips[size_t(strip)])) return;
    if (renaming && renameIndex == strip) {
        nameEdit.grabKeyboardFocus();
        nameEdit.selectAll();
        return;
    }
    wantRename = strip;
    if (open != strip) openDrawer(strip);
    else repaint();
}

void ConsoleView::armRename(int strip) {
    if (wantRename != -2 || strip != open || size_t(strip) >= strips.size() || !renamable(strips[size_t(strip)]) || drawerTitle.isEmpty()) {
        if (wantRename == -2 && strip != open) wantRename = -1;
        return;
    }
    nameEdit.setFont(fonts::sans(28.f, 700));
    nameEdit.setText(strips[size_t(strip)].name, false);
    nameEdit.setBounds(drawerTitle);
    nameEdit.setVisible(true);
    nameEdit.grabKeyboardFocus();
    nameEdit.selectAll();
    renaming = true;
    renameIndex = strip;
    wantRename = -1;
}

void ConsoleView::commitRename() {
    if (!renaming) return;
    const int pending = wantRename;
    renaming = false;
    const int idx = renameIndex;
    renameIndex = -1;
    const String typed = nameEdit.getText().trim();
    nameEdit.setVisible(false);
    wantRename = pending >= 0 && pending != idx ? pending : -1;
    if (idx >= 0 && size_t(idx) < strips.size()) {
        auto& s = strips[size_t(idx)];
        if (typed.isNotEmpty() && typed != s.name) {   // a strip's saved width follows it to its new name
            auto prefs = core.uiPrefs();
            if (auto it = prefs.stripWidths.find(s.name); it != prefs.stripWidths.end()) {
                prefs.stripWidths[typed] = it->second;
                prefs.stripWidths.erase(s.name);
                core.setUiPrefs(prefs);
            }
        }
        if (s.kind == Strip::Main) {
            if (typed != s.name) core.setMainName(typed);
        } else if (s.kind == Strip::Output) {
            if (typed.isNotEmpty() && typed != s.name) core.renameOutput(s.name, typed);
        } else if (s.kind == Strip::Input) {
            if (typed.isNotEmpty() && typed != s.name) core.renameInput(s.name, typed);
        }
    }
    rebuild();
}

void ConsoleView::cancelRename() {
    renaming = false;
    renameIndex = -1;
    wantRename = -1;
    nameEdit.setVisible(false);
    repaint();
}

int ConsoleView::latencyAt(juce::Point<int> p) const {
    if (open >= 0 && !mini && drawerLatency.contains(p)) return open;
    if (open >= 0 || mini) return -2;
    for (size_t i = 0; i < strips.size(); ++i)
        if (strips[i].latency.contains(p)) return int(i);
    return -2;
}

// Wider strips than the window holds: the window grows to fit them (up to the screen), since the console does not scroll.
int ConsoleView::edgeAt(juce::Point<int> p) const {
    for (auto& [idx, r] : stripEdges)
        if (r.contains(p)) return idx;
    return -1;
}

void ConsoleView::growWindowFor(int stripsTotal) {
    auto* top = getTopLevelComponent();
    if (top == nullptr || top == this) return;
    const int fixed = 16 + 2 * 30 + 20;
    const int missing = stripsTotal + fixed - getWidth();
    if (missing <= 0) return;
    const int screenW = juce::Desktop::getInstance().getDisplays().getDisplayForRect(top->getScreenBounds())->userArea.getWidth();
    const int target = std::min(screenW, top->getWidth() + missing);
    if (target > top->getWidth()) top->setSize(target, top->getHeight());
}

// Everything a click does, so the pointer says so before the click.
bool ConsoleView::clickableAt(juce::Point<int> p) const {
    for (auto* r : {&bypassButton, &settingsButton, &matrixButton, &scenePicker, &addInput, &addOutput, &drawerMute, &drawerBypass, &drawerKeys, &drawerRemove,
                    &drawerAdd, &drawerClose, &sourceHit, &backToFull, &mainInputHit, &mainOutputHit, &addSecondaryHit})
        if (r->contains(p)) return true;
    for (auto& [k, r] : secondaryHits) if (r.contains(p)) return true;
    for (auto& [k, r] : routeConnects) if (r.contains(p)) return true;
    for (auto& [k, r] : appMutes) if (r.contains(p)) return true;
    for (auto& pin : appPins) if (pin.r.contains(p)) return true;
    if (pinAppHit.contains(p)) return true;
    for (auto& [k, r] : appChevrons) if (r.contains(p)) return true;
    for (auto& [k, r] : appAdds) if (r.contains(p)) return true;
    for (auto& [id, r] : drawerChecks) if (r.contains(p)) return true;
    for (auto& [id, r] : drawerMore) if (r.contains(p)) return true;
    for (auto& s : strips) {
        for (auto* r : {&s.keyM, &s.keyB, &s.keyK, &s.latency, &s.add})
            if (r->contains(p)) return true;
        if (!mini && open < 0 && (s.routeHit.contains(p) || s.chainHit.contains(p))) return true;
        if (!mini && open >= 0 && s.chainHit.contains(p)) return true;
        for (auto& [id, r] : s.checks) if (r.contains(p)) return true;
        for (auto& [id, r] : s.names) if (r.contains(p)) return true;
        if (s.lampHit.contains(p) || (!mini && s.header.contains(p))) return true;
    }
    return false;
}

void ConsoleView::mouseMove(const juce::MouseEvent& e) {
    const auto p = e.getPosition();
    bool onMeasure = footerHit.contains(p) || dropoutsHit.contains(p) || backToFull.contains(p) || drawerReadout.contains(p);
    if (!onMeasure)
        for (auto& s : strips)
            if (s.readout.contains(p)) { onMeasure = true; break; }
    if (dragFader || (!mini && faderHandleHit.contains(p)))
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    else if (dragWidth || (!mini && edgeAt(p) >= 0))
        setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    else if (!mini && open >= 0 && size_t(open) < strips.size() && p.y >= stripsArea().getY() + kCompactH
             && drawerTitle.contains(p) && renamable(strips[size_t(open)]))
        setMouseCursor(juce::MouseCursor::IBeamCursor);
    else if (std::any_of(dbFields.begin(), dbFields.end(), [p](const DbEntry::Field& f) { return f.r.contains(p); }))
        setMouseCursor(juce::MouseCursor::IBeamCursor);
    else if (onMeasure || clickableAt(p))
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    else
        setMouseCursor(juce::MouseCursor::NormalCursor);
    if (p != hoverPos) { hoverPos = p; repaint(); }
    int slot = 0;
    if (open >= 0) {
        for (auto& [id, r] : drawerChecks)
            if (p.y >= r.getY() && p.y < r.getBottom() && p.x >= r.getX() - 8) slot = id;
    } else {
        for (auto& s : strips)
            for (auto& [id, r] : s.checks)
                if (p.x >= s.header.getX() && p.x < s.header.getRight() && p.y >= r.getY() && p.y < r.getBottom()) slot = id;
    }
    if (slot != hoveredSlot) { hoveredSlot = slot; repaint(); }
    const int at = latencyAt(p);
    if (at == hoveredLatency) return;
    hoveredLatency = at;
    if (at < 0) { if (onLatencyLeave) onLatencyLeave(); return; }
    const auto area = open >= 0 ? drawerLatency : strips[size_t(at)].latency;
    if (onLatency) onLatency(localAreaToGlobal(area), strips[size_t(at)].slots, strips[size_t(at)].latencyParts, false);
}

void ConsoleView::mouseExit(const juce::MouseEvent&) {
    if (!dragWidth && !dragFader) setMouseCursor(juce::MouseCursor::NormalCursor);
    if (hoverPos.x >= 0) { hoverPos = {-1, -1}; repaint(); }
    if (hoveredLatency >= 0 && onLatencyLeave) onLatencyLeave();
    hoveredLatency = -2;
    if (hoveredSlot != 0) { hoveredSlot = 0; repaint(); }
}

void ConsoleView::toggleMute(Strip& s) {
    if (s.kind == Strip::Main) core.setMainOwnMuted(!s.muted);
    else if (s.kind == Strip::Output) {
        for (auto& o : core.outputPaths())
            if (o.name == s.name) core.setOutputPath(o.name, o.pair, o.gainDb, !o.muted);
    } else if (s.kind == Strip::Input) {
        for (auto& in : core.inputPaths())
            if (in.name == s.name) core.setInputPath(in.name, in.gainDb, !in.muted, in.toMix, in.toMic);
    }
    rebuild();
}

// Pairs of the main interface; the ones in use are greyed out.
// Like the inputs: every output device is a submenu, and its stereo pairs are what can be picked. A pair already in use is greyed.
void ConsoleView::showAddOutputMenu() {
    struct Pick { String uid, deviceName; int pair; bool here; int channels; };
    auto picks = std::make_shared<std::vector<Pick>>();
    auto devices = core.secondaryDevices(app::Core::Dir::Output);
    devices.insert(devices.begin(), core.mainDevice(app::Core::Dir::Output));
    juce::PopupMenu m;
    for (size_t di = 0; di < devices.size(); ++di) {
        const auto& d = devices[di];
        if (!d.present || d.channels < 2) continue;
        const auto used = core.usedPairs(d.uid);
        juce::PopupMenu sub;
        for (int pair = 0; pair + 1 < int(d.channels); pair += 2) {
            picks->push_back({d.uid, d.name, pair, di == 0, int(d.channels)});
            sub.addItem(int(picks->size()), tr("out_short_7a1c") + " " + String(pair + 1) + "/" + String(pair + 2), !used.count(pair));
        }
        if (devices.size() == 1) m = sub;   // one device: its pairs straight away
        else m.addSubMenu(d.name, sub);
    }
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(addOutput.withHeight(40))),
                    [this, picks](int r) {
                        if (r <= 0 || size_t(r) > picks->size()) return;
                        const auto& p = (*picks)[size_t(r - 1)];
                        const String pairLabel = String(p.pair + 1) + "/" + String(p.pair + 2);
                        // The interface the app plays through keeps the plain "Output 3/4"; another device is named after itself.
                        const String base = p.here ? tr("output_2f6b") + " " + pairLabel : (p.channels > 2 ? p.deviceName + " " + pairLabel : p.deviceName);
                        if (!core.addOutputPath(base, p.pair, p.uid)) {
                            for (int n = 2; n <= 8; ++n)
                                if (core.addOutputPath(base + " " + String(n), p.pair, p.uid)) break;
                        }
                        rebuild();
                    });
}

// Each input device with its channels: one at a time (mono, to both sides) and the stereo pairs.
void ConsoleView::showAddInputMenu() {
    struct Pick { String uid, name; int channel; String label; bool mono; };
    auto picks = std::make_shared<std::vector<Pick>>();
    juce::PopupMenu m;
    auto devices = core.secondaryDevices(app::Core::Dir::Input);
    if (const auto main = core.mainDevice(app::Core::Dir::Input); main.uid.isNotEmpty()) devices.insert(devices.begin(), main);
    if (devices.empty()) { showMainDeviceMenu(false); return; }   // no main input yet: choosing one comes first
    for (auto& d : devices) {
        if (!d.present) continue;
        juce::PopupMenu sub;
        for (int c = 0; c < int(d.channels); ++c) {
            picks->push_back({d.uid, d.name, c, (tr("in_short_7a2d") + " ") + String(c + 1), true});
            sub.addItem(int(picks->size()), picks->back().label);
        }
        if (d.channels > 1) sub.addSeparator();
        for (int c = 0; c + 1 < int(d.channels); c += 2) {
            picks->push_back({d.uid, d.name, c, (tr("in_short_7a2d") + " ") + String(c + 1) + "+" + String(c + 2), false});
            sub.addItem(int(picks->size()), picks->back().label);
        }
        if (devices.size() == 1) m = sub;
        else m.addSubMenu(d.name, sub);
    }
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(addInput.withHeight(40))),
                    [this, picks](int r) {
                        if (r <= 0 || size_t(r) > picks->size()) return;
                        const auto& p = (*picks)[size_t(r - 1)];
                        String name = p.name + " " + p.label;
                        const auto existing = core.inputPaths();
                        auto taken = [&](const String& n) { return std::any_of(existing.begin(), existing.end(), [&](auto& i) { return i.name == n; }); };
                        for (int n = 2; taken(name); ++n) name = p.name + " " + p.label + " " + String(n);
                        core.addInputPath(name, p.uid, p.channel, p.mono);
                        rebuild();
                    });
}

void ConsoleView::showSourceMenu(const String& inputName) {
    String uid;
    int cur = 0;
    for (auto& in : core.inputPaths())
        if (in.name == inputName) { uid = in.deviceUID; cur = in.channel | (in.mono ? 0 : 0x100); }
    std::vector<engine::OutputDevice> devices;
    if (preview) devices.push_back({"demo", "USB Audio Interface", 4, 0, false});
    else devices = engine::Engine::inputDevices();
    int channels = 2;
    for (auto& d : devices)
        if (preview || u8(d.uid) == uid) channels = int(d.channels);
    auto codes = std::make_shared<std::vector<int>>();
    juce::PopupMenu m;
    auto add = [&](int code, const String& label) {
        codes->push_back(code);
        m.addItem(int(codes->size()), label, true, code == cur);
    };
    for (int c = 0; c < channels; ++c) add(c, (tr("in_short_7a2d") + " ") + String(c + 1));
    if (channels > 1) m.addSeparator();
    for (int c = 0; c + 1 < channels; c += 2) add(c | 0x100, (tr("in_short_7a2d") + " ") + String(c + 1) + "+" + String(c + 2));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(sourceHit)),
                    [this, inputName, codes](int r) {
                        if (r <= 0 || size_t(r) > codes->size()) return;
                        const int code = (*codes)[size_t(r - 1)];
                        core.setInputChannel(inputName, code & 0xff, (code & 0x100) == 0);
                        rebuild();
                    });
}

// Above each group, the devices its strips can use. A name opens its menu; the main one carries a chevron.
void ConsoleView::paintDevices(Graphics& g, juce::Rectangle<int> row, int inputsEnd, int outputsX, int outputsEnd) {
    using Dir = app::Core::Dir;
    mainInputHit = mainOutputHit = addSecondaryHit = {};
    secondaryHits.clear();
    g.setColour(panelLine);
    g.fillRect(row.getX(), row.getBottom() - 1, row.getWidth(), 1);
    auto pill = [&](juce::Rectangle<int> hit) {
        const float t = hv(hit);
        if (t > 0.f) { g.setColour(control.withAlpha(t)); g.fillRoundedRectangle(hit.reduced(0, 4).toFloat(), 4.f); }
        return t;
    };
    // A name that ends at `limit`: the main device's is bold with a chevron. Returns where the next one may start.
    auto name = [&](const String& label, bool main, bool present, int x, int limit, juce::Rectangle<int>& hit) {
        g.setFont(fonts::sans(13.f, main ? 600 : 400));
        const String shown = present ? label : label + u8(" · ") + tr("absent_77e0");
        const int want = textWidth(g.getCurrentFont(), shown) + 16 + (main ? 18 : 0);
        const int w = std::max(0, std::min(want, limit - x));
        hit = {x, row.getY(), w, row.getHeight() - 1};
        if (w < 24) { hit = {}; return x; }
        const float t = pill(hit);
        const auto base = !present ? faint : (main ? text : dim);
        g.setColour(base.interpolatedWith(text, t));
        g.drawText(shown, x + 8, row.getY(), w - 16 - (main ? 18 : 0), row.getHeight() - 1, juce::Justification::centredLeft, true);
        if (main) icon(g, icons::chevron, juce::Rectangle<float>(float(x + w - 22), float(row.getCentreY() - 6), 12.f, 12.f), dim, 2.f);
        return x + w;
    };
    const auto in = core.mainDevice(Dir::Input);
    name(in.uid.isEmpty() ? tr("no_input_3e71") : in.name, true, in.uid.isEmpty() || in.present, row.getX() + 4, inputsEnd - 4, mainInputHit);
    const auto out = core.mainDevice(Dir::Output);
    int x;
    if (core.mainOutputAway()) {   // the chosen one is gone: say so, then who plays instead
        x = name(core.preferredDevice(), true, false, outputsX, outputsEnd - 34, mainOutputHit);
        juce::Rectangle<int> playing;
        x = name(out.name, false, true, x + 2, outputsEnd - 34, playing);
    } else {
        x = name(out.name, true, true, outputsX, outputsEnd - 34, mainOutputHit);
    }
    for (auto& d : core.secondaryDevices(Dir::Output)) {
        juce::Rectangle<int> hit;
        const int next = name(d.name, false, d.present, x + 2, outputsEnd - 34, hit);
        if (hit.isEmpty()) break;
        g.setColour(panelLine);
        g.fillRect(x + 1, row.getY() + 9, 1, row.getHeight() - 19);
        secondaryHits.push_back({d.uid, hit});
        x = next;
    }
    addSecondaryHit = {x + 2, row.getY(), 28, row.getHeight() - 1};
    pill(addSecondaryHit);
    icon(g, icons::plus, addSecondaryHit.withSizeKeepingCentre(12, 12).toFloat(), faint.interpolatedWith(text, hv(addSecondaryHit)), 2.f);
}

// Main output: what the menu bar's device menu offers (Bluetooth headphones not connected yet too). Main input: every input device.
void ConsoleView::showMainDeviceMenu(bool output) {
    using Dir = app::Core::Dir;
    juce::PopupMenu m;
    auto target = juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(output ? mainOutputHit : mainInputHit));
    if (output) {
        const auto names = core.outputDevices();
        const String active = core.activeDevice();
        for (size_t i = 0; i < names.size(); ++i)
            m.addItem(int(i) + 1, names[i], true, names[i] == active || (active.isNotEmpty() && names[i].startsWith(active)));
        m.showMenuAsync(target, [this, names](int r) {
            if (r > 0 && size_t(r) <= names.size()) core.setOutputDevice(names[size_t(r - 1)]);
            rebuild();
        });
        return;
    }
    const auto devices = core.availableDevices(Dir::Input);
    const String current = core.mainDevice(Dir::Input).uid;
    for (size_t i = 0; i < devices.size(); ++i) m.addItem(int(i) + 1, devices[i].name, true, devices[i].uid == current);
    if (current.isNotEmpty()) { m.addSeparator(); m.addItem(-2, tr("no_input_3e71")); }
    else if (devices.empty()) m.addItem(-1, tr("no_input_3e71"), false);
    m.showMenuAsync(target, [this, devices](int r) {
        if (r > 0 && size_t(r) <= devices.size()) core.setMainInput(devices[size_t(r - 1)].uid);
        if (r == -2) core.setMainInput({});
        rebuild();
    });
}

void ConsoleView::showAddSecondaryMenu() {
    using Dir = app::Core::Dir;
    std::set<String> taken{core.mainDevice(Dir::Output).uid};
    for (auto& d : core.secondaryDevices(Dir::Output)) taken.insert(d.uid);
    auto choices = std::make_shared<std::vector<app::Core::DeviceView>>();
    juce::PopupMenu m;
    for (auto& d : core.availableDevices(Dir::Output))
        if (!taken.count(d.uid)) { choices->push_back(d); m.addItem(int(choices->size()), d.name); }
    for (auto& d : core.absentOutputs())
        if (!taken.count(d.uid)) { choices->push_back(d); m.addItem(int(choices->size()), d.name + u8(" · ") + tr("absent_77e0")); }
    if (choices->empty()) m.addItem(-1, tr("no_output_available_95f2"), false);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(addSecondaryHit)),
                    [this, choices](int r) {
                        if (r > 0 && size_t(r) <= choices->size()) core.setSecondary(Dir::Output, (*choices)[size_t(r - 1)].uid, true);
                        rebuild();
                    });
}

void ConsoleView::showSecondaryMenu(const String& uid, juce::Rectangle<int> at) {
    juce::PopupMenu m;
    const auto here = core.availableDevices(app::Core::Dir::Output);
    const bool present = std::any_of(here.begin(), here.end(), [&](auto& d) { return d.uid == uid; });
    m.addItem(2, tr("make_main_device_3f9b"), present);
    const int hidden = core.outputStripCount(uid);
    m.addItem(1, hidden > 0 ? tr("stop_using_hides_7d1e").replace("{n}", String(hidden)) : tr("stop_using_device_6a2c"));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)), [this, uid](int r) {
        if (r == 1) core.setSecondary(app::Core::Dir::Output, uid, false);
        if (r == 2) core.setMainOutput(uid);
        rebuild();
    });
}

juce::String ConsoleView::matchReadout() const {
    return tr("match_measuring") + String(int(std::ceil(5.f * (1.f - matchProgress)))) + " s";
}

bool ConsoleView::matchingStrip(const Strip& s) const {
    if (!matchOn || !matchChain) return false;
    if (matchMain) return s.kind == Strip::Main;
    for (auto& v : s.slots)
        if (v.id == matchSlot || v.id == matchLast) return true;
    return false;
}

bool ConsoleView::slotCanMatch(int id) const {
    if (!core.running() || core.isPreview() || matchOn) return false;
    auto usable = [](const app::SlotView& v) { return v.active && !v.failed; };
    for (auto& s : strips)
        for (auto& v : s.slots)
            if (v.id == id) return usable(v);
    for (auto& a : core.appRows())
        for (auto& v : core.appSlots(a.key))
            if (v.id == id) return usable(v);
    return false;
}

void ConsoleView::startPluginMatch(int id) {
    if (!slotCanMatch(id)) return;
    matchOn = true;
    matchChain = false;
    matchMain = false;
    matchSlot = id;
    matchLast = -1;
    matchTicks = 0;
    matchProgress = 0.f;
    core.startSlotMatch(id);
    repaint();
}

void ConsoleView::startChainMatch(bool main, std::vector<int> slotIds) {
    if (matchOn || !core.running() || core.isPreview() || slotIds.empty()) return;
    matchOn = true;
    matchChain = true;
    matchTicks = 0;
    matchProgress = 0.f;
    if (main) {
        matchMain = true;
        matchSlot = matchLast = -1;
        core.startChainMatch();
    } else {
        // The engine's chain match hears only the monitor chain. An input or output chain is the first slot's input
        // against the last slot's output, measured on the same pass.
        matchMain = false;
        matchSlot = slotIds.front();
        matchLast = slotIds.back();
        core.startSlotMatch(matchSlot);
        if (matchLast != matchSlot) core.startSlotMatch(matchLast);
    }
    repaint();
}

void ConsoleView::stopMatch() {
    if (matchMain) core.stopChainMatch();
    if (matchSlot >= 0) core.stopSlotMatch(matchSlot);
    if (matchLast >= 0 && matchLast != matchSlot) core.stopSlotMatch(matchLast);
    matchOn = matchChain = matchMain = false;
    matchSlot = matchLast = -1;
    matchTicks = 0;
    matchProgress = 0.f;
}

void ConsoleView::pollMatch() {
    if (!matchOn) return;
    app::Core::SlotMatch m;
    if (matchMain) {
        m = core.chainMatch();
    } else if (matchLast >= 0 && matchLast != matchSlot) {
        const auto a = core.slotMatch(matchSlot);
        const auto b = core.slotMatch(matchLast);
        m.progress = std::min(a.progress, b.progress);
        m.inLufs = a.inLufs;
        m.outLufs = b.outLufs;
    } else {
        m = core.slotMatch(matchSlot);
    }
    if (m.progress < 1.f && ++matchTicks < 600) {   // 20 s without audio: give up
        matchProgress = m.progress;
        repaint();
        return;
    }
    const bool chain = matchChain;
    const int after = matchMain ? -1 : (matchChain ? matchLast : matchSlot);
    stopMatch();
    repaint();
    if (m.progress < 1.f || !std::isfinite(m.inLufs) || !std::isfinite(m.outLufs)) return;
    if (m.inLufs <= -150.f || m.outLufs <= -150.f) {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("match_no_signal_title"),
                                                chain ? tr("match_no_signal_chain_body") : tr("match_no_signal_body"));
        return;
    }
    const float db = std::round((m.inLufs - m.outLufs) * 2.f) / 2.f;   // the Gain moves in 0.5 dB steps
    if (std::abs(db) < 0.5f) {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("match_even_title"),
                                                chain ? tr("match_even_chain_body") : tr("match_even_body"));
        return;
    }
    core.addGainAfter(after, db);
}

void ConsoleView::showSlotMenu(int id, juce::Rectangle<int> at) {
    juce::PopupMenu m;
    m.addItem(1, tr("move_up_aff4"));
    m.addItem(2, tr("move_down_98ff"));
    m.addItem(4, tr("match_loudness_menu"), slotCanMatch(id));
    m.addSeparator();
    m.addItem(3, tr("remove_from_chain_e896"));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)), [this, id](int r) {
        if (r == 1) core.moveSlot(id, -1);
        else if (r == 2) core.moveSlot(id, 1);
        else if (r == 3) core.removeSlot(id);
        else if (r == 4) startPluginMatch(id);
        rebuild();
    });
}

// Inputs choose where they go (the virtual mic, every output); outputs take System and the inputs routed to every output.
void ConsoleView::showRouteMenu(int strip, juce::Rectangle<int> at) {
    if (size_t(strip) >= strips.size()) return;
    const auto& s = strips[size_t(strip)];
    juce::PopupMenu m;
    if (s.kind == Strip::Input) {
        m.addItem(1, "ZH Mic", true, core.routeOn(s.name, "zh-mic"));
        bool all = core.routeOn(s.name, "main");
        for (auto& o : core.outputPaths()) all = all && core.routeOn(s.name, o.name);
        m.addItem(2, tr("to_all_outputs_9d04"), true, all);
    } else if (s.kind == Strip::Main || s.kind == Strip::Output) {
        m.addItem(-1, tr("system_5f1a"), false, true);
        for (auto& in : core.inputPaths()) m.addItem(-1, in.name, false, in.toMix);
    } else {
        m.addItem(-1, tr("to_all_outputs_9d04"), false, true);
    }
    const String name = s.name;
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)), [this, name](int r) {
        if (r == 1) core.setRouteOn(name, "zh-mic", !core.routeOn(name, "zh-mic"));
        else if (r == 2) {
            bool all = core.routeOn(name, "main");
            for (auto& o : core.outputPaths()) all = all && core.routeOn(name, o.name);
            core.setRouteOn(name, "main", !all);
            for (auto& o : core.outputPaths()) core.setRouteOn(name, o.name, !all);
            for (auto& in : core.inputPaths())
                if (in.name == name) core.setInputPath(in.name, in.gainDb, in.muted, !all, in.toMic);
        }
        if (r > 0) { core.broadcast(); rebuild(); }
    });
}

// The main output switches between saved chains; an added endpoint can clear its chain or be removed.
// A small modal asking for a name. `done` gets the trimmed text (never empty).
static void askName(const String& title, const String& message, const String& initial, std::function<void(const String&)> done) {
    auto* w = new juce::AlertWindow(title, message, juce::MessageBoxIconType::NoIcon);
    w->addTextEditor("v", initial, {});
    if (auto* field = w->getTextEditor("v")) field->setTitle(message);   // VoiceOver reads the prompt as the field's name
    w->addButton(tr("save_ad0f"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton(tr("cancel_463a"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([w, done = std::move(done)](int res) {
        if (res != 1) return;
        const auto n = w->getTextEditorContents("v").trim();
        if (n.isNotEmpty()) done(n);
    }), true);
    if (auto* field = w->getTextEditor("v")) field->grabKeyboardFocus();   // the name can be typed at once
}

// Pin an app that is not playing: one open in the Dock, or any app bundle chosen from disk.
void ConsoleView::showPinMenu() {
    juce::PopupMenu m;
    std::set<String> listed;
    for (auto& r : core.appRows()) if (r.pinned) listed.insert(r.key);
    std::vector<platform::NamedApp> items;
    for (auto& a : platform::regularApps()) {
        if (listed.count(u8(a.bundleID)) || u8(a.bundleID) == "com.zerohijack.app") continue;
        items.push_back(a);
        auto img = appIcon(u8(a.bundleID), u8(a.name));
        m.addItem(juce::PopupMenu::Item(u8(a.name)).setID(int(items.size())).setImage(img.isValid() ? std::make_unique<juce::DrawableImage>(img) : nullptr));
    }
    if (items.empty()) m.addItem(-1, tr("no_other_open_apps_d143"), false);
    m.addSeparator();
    m.addItem(10000, tr("other_app_f6fa"));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(pinAppHit)),
                    [this, items, safe = juce::Component::SafePointer<ConsoleView>(this)](int r) {
        if (!safe) return;
        if (r > 0 && r <= int(items.size())) {
            const auto& a = items[size_t(r - 1)];
            core.setAppPinned(u8(a.bundleID), u8(a.name), u8(a.bundleID), true);
            rebuild();
        }
        if (r != 10000) return;
        appChooser = std::make_unique<juce::FileChooser>(tr("choose_an_app_to_pin_8507"), juce::File("/Applications"), "*.app");
        appChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                [this, safe](const juce::FileChooser& fc) {
            if (!safe) return;
            const auto f = fc.getResult();
            if (f == juce::File()) return;
            const auto a = platform::appAt(f.getFullPathName().toStdString());
            if (a.bundleID.empty()) return;
            core.setAppPinned(u8(a.bundleID), u8(a.name), u8(a.bundleID), true);
            rebuild();
        });
    });
}

void ConsoleView::showChainMenu(int strip, juce::Rectangle<int> at) {
    if (size_t(strip) >= strips.size()) return;
    const auto& s = strips[size_t(strip)];
    juce::PopupMenu m;
    const auto chains = core.chainInfos();
    const bool endpoint = s.kind == Strip::Main || s.kind == Strip::Output || s.kind == Strip::Input || s.kind == Strip::System;
    const bool canMatch = endpoint && core.running() && !core.isPreview() && !matchOn && !s.slots.empty();
    std::vector<int> ids;
    for (auto& v : s.slots) ids.push_back(v.id);
    if (s.kind == Strip::Main) {
        for (int i = 0; i < int(chains.size()); ++i) m.addItem(i + 1, chains[size_t(i)].name, true, chains[size_t(i)].name == core.currentChain());
        if (chains.empty()) m.addItem(-1, tr("no_saved_chains_yet_2234"), false);
        if (!chains.empty()) m.addSeparator();
        // An empty chain, saving what is loaded, or saving it under a new name.
        m.addItem(3000, tr("no_chain_41c2"), !s.slots.empty() || core.currentChain().isNotEmpty(), s.slots.empty() && core.currentChain().isEmpty());
        m.addItem(3001, tr("save_ad0f"), core.currentChain().isNotEmpty() && core.chainModified());
        m.addItem(3002, tr("save_as_new_chain_4b9a"), !s.slots.empty());
        m.addSeparator();
        m.addItem(2001, tr("match_chain_menu"), canMatch);
    } else if (s.kind == Strip::Output || s.kind == Strip::Input || s.kind == Strip::System) {
        // The saved chains (the same ones the listening pair uses), then an empty chain, and saving what is on the strip.
        const String current = core.endpointChain(s.key);
        for (int i = 0; i < int(chains.size()); ++i) m.addItem(i + 1, chains[size_t(i)].name, true, chains[size_t(i)].name == current);
        if (chains.empty()) m.addItem(-1, tr("no_saved_chains_yet_2234"), false);
        m.addSeparator();
        m.addItem(1001, tr("no_chain_41c2"), !s.slots.empty(), s.slots.empty());
        m.addItem(3001, tr("save_ad0f"), current.isNotEmpty() && core.endpointChainModified(s.key));
        m.addItem(3002, tr("save_as_new_chain_4b9a"), !s.slots.empty());
        m.addSeparator();
        m.addItem(2001, tr("match_chain_menu"), canMatch);
        if (removable(s)) {
            m.addSeparator();
            m.addItem(1002, s.kind == Strip::Output ? tr("remove_output_4c8e") : tr("remove_input_2b5d"));
        }
    } else {
        return;
    }
    const auto kind = s.kind;
    const String name = s.name;
    const auto slots = s.slots;
    const bool mainChain = s.kind == Strip::Main;
    const String owner = s.key;
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)),
                    [this, kind, name, slots, chains, mainChain, ids, owner](int r) {
                        if (r == 2001) startChainMatch(mainChain, ids);
                        else if (r == 3000) core.newChain();
                        else if (r == 3001) { if (mainChain) core.saveChain(core.currentChain()); else core.saveEndpointChain(owner, core.endpointChain(owner)); }
                        else if (r == 3002) {
                            juce::Component::SafePointer<ConsoleView> safe(this);
                            askName(tr("new_chain_5e1c"), tr("name_for_the_chain_7a03"), {}, [safe, mainChain, owner](const String& n) {
                                if (!safe) return;
                                if (mainChain) safe->core.saveChain(n); else safe->core.saveEndpointChain(owner, n);
                                safe->rebuild();
                            });
                        }
                        else if (r > 0 && r <= int(chains.size())) {
                            if (mainChain) core.loadChain(chains[size_t(r - 1)].name);
                            else core.loadEndpointChain(owner, chains[size_t(r - 1)].name);
                        }
                        else if (r == 1001) for (auto& v : slots) core.removeSlot(v.id);
                        else if (r == 1002) {
                            if (kind == Strip::Output) core.removeOutputPath(name);
                            else core.removeInputPath(name);
                        }
                        rebuild();
                    });
}

// The scene menu: the saved scenes to load, then what can be done with the current one, and saving a new one.
void ConsoleView::showSceneMenu() {
    juce::PopupMenu m;
    const auto names = core.sceneNames();
    const String current = core.currentScene();
    const bool hasCurrent = current.isNotEmpty() && names.contains(current);
    for (int i = 0; i < names.size(); ++i) m.addItem(i + 1, names[i], true, names[i] == current);
    if (names.isEmpty()) m.addItem(-1, tr("scene_none_yet"), false);
    m.addSeparator();
    m.addItem(1000, tr("save_ad0f"), hasCurrent);                        // overwrite the current scene
    m.addItem(1001, tr("scene_save_as_new"));                            // always possible, also with nothing saved yet
    m.addItem(1002, tr("scene_rename_menu"), hasCurrent);
    m.addItem(1003, tr("scene_delete_menu"), hasCurrent);
    juce::Component::SafePointer<ConsoleView> safe(this);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(scenePicker)),
                    [this, safe, names, current](int r) {
                        if (r > 0 && r <= names.size()) core.recallScene(names[r - 1]);
                        else if (r == 1000) core.saveScene(current);
                        else if (r == 1001) {
                            const String suggestion = tr("scene_default_1a7e") + (names.contains(tr("scene_default_1a7e")) ? " " + String(names.size() + 1) : String());
                            askName(tr("scene_new_title"), tr("scene_name_prompt"), suggestion, [safe](const String& n) {
                                if (!safe) return;
                                if (safe->core.sceneNames().contains(juce::File::createLegalFileName(n))) {
                                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon, tr("scene_new_title"), tr("scene_exists"));
                                    return;
                                }
                                safe->core.saveScene(n);
                                safe->rebuild();
                            });
                        } else if (r == 1002) {
                            askName(tr("scene_rename_title"), tr("scene_name_prompt"), current, [safe, current](const String& n) {
                                if (!safe) return;
                                if (!safe->core.renameScene(current, n))
                                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon, tr("scene_rename_title"), tr("scene_exists"));
                                safe->rebuild();
                            });
                        } else if (r == 1003) {
                            auto* w = new juce::AlertWindow(tr("scene_delete_title"), current, juce::MessageBoxIconType::NoIcon);
                            w->addButton(tr("delete_btn"), 1, juce::KeyPress(juce::KeyPress::returnKey));
                            w->addButton(tr("cancel_463a"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
                            w->enterModalState(true, juce::ModalCallbackFunction::create([w, safe, current](int res) {
                                if (res == 1 && safe) { safe->core.deleteScene(current); safe->rebuild(); }
                            }), true);
                        }
                        rebuild();
                    });
}

}  // namespace zh::ui
