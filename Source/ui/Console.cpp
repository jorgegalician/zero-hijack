// The main window's console (docs/DESIGN.md §4.1, §4.2, §4.4): a header with the scene and the global bypass, one channel
// strip per endpoint (inputs, then outputs) and a footer with the running format. Everything is painted here; the strip's
// hit areas are kept from the last paint so clicks land on what was drawn.
#include "Panels.h"
#include "Views.h"

#include <cmath>

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {

constexpr int kHeaderH = 44, kFooterH = 26, kStripW = 176, kAddW = 44, kSlotH = 28, kSlots = 4;
constexpr const char* kCheck = "M5 12.5l4.5 4.5L19 7.5";
constexpr const char* kReload = "M20 11a8 8 0 1 0-2.3 5.7M20 4v7h-7";
constexpr const char* kGear = "M12 9a3 3 0 1 0 0 6a3 3 0 1 0 0-6M19.4 15a1.7 1.7 0 0 0 .3 1.8l.1.1a2 2 0 1 1-2.8 2.8l-.1-.1a1.7 1.7 0 0 0-1.8-.3 1.7 1.7 0 0 0-1 1.5V21a2 2 0 1 1-4 0v-.1a1.7 1.7 0 0 0-1.1-1.5 1.7 1.7 0 0 0-1.8.3l-.1.1a2 2 0 1 1-2.8-2.8l.1-.1a1.7 1.7 0 0 0 .3-1.8 1.7 1.7 0 0 0-1.5-1H3a2 2 0 1 1 0-4h.1a1.7 1.7 0 0 0 1.5-1.1 1.7 1.7 0 0 0-.3-1.8l-.1-.1a2 2 0 1 1 2.8-2.8l.1.1a1.7 1.7 0 0 0 1.8.3H9a1.7 1.7 0 0 0 1-1.5V3a2 2 0 1 1 4 0v.1a1.7 1.7 0 0 0 1 1.5 1.7 1.7 0 0 0 1.8-.3l.1-.1a2 2 0 1 1 2.8 2.8l-.1.1a1.7 1.7 0 0 0-.3 1.8V9a1.7 1.7 0 0 0 1.5 1H21a2 2 0 1 1 0 4h-.1a1.7 1.7 0 0 0-1.5 1z";

float toDb(float lin) { return lin > 1e-6f ? 20.f * std::log10(lin) : -100.f; }
// Meter position 0..1 over -60..0 dBFS.
float meterPos(float lin) { return juce::jlimit(0.f, 1.f, (toDb(lin) + 60.f) / 60.f); }
// Fader position 0..1 over -60..+6 dB.
float faderPos(float db) { return juce::jlimit(0.f, 1.f, (db + 60.f) / 66.f); }
float faderDb(float pos) { return pos <= 0.001f ? -100.f : -60.f + 66.f * pos; }

String dbText(float db) {
    if (db <= -99.f) return u8("−∞");
    String s = num(std::abs(db), 1);
    return db < -0.04f ? u8("−") + s : (db > 0.04f ? "+" + s : s);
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

struct ConsoleView::Strip {
    enum Kind { System, Input, Main, Output } kind = Main;
    String name, device, route, chain, key;   // key: the chain owner ("" main, "in:…", "out:…"); System uses the main chain's owner too
    std::vector<app::SlotView> slots;
    double latencyMs = 0;
    float peakL = 0, peakR = 0, volumeDb = 0;
    float maxPeakDb = -100.f, lufs = -200.f;
    bool muted = false, altered = false, hasFader = true, showLufs = true, listenKey = false;
    // Hit areas from the last paint.
    juce::Rectangle<int> header, fader, keyM, keyB, keyL;
    std::vector<std::pair<int, juce::Rectangle<int>>> checks;   // slot id → its check mark
    juce::Rectangle<int> add;
};

ConsoleView::ConsoleView(app::Core& c) : core(c) {
    setOpaque(true);
    startTimerHz(30);
}

ConsoleView::~ConsoleView() = default;

void ConsoleView::rebuild() {
    const auto info = core.deviceInfo();
    const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
    auto ms = [&](int samples) { return 1000.0 * double(samples) / rate; };
    const int base = int(info.bufferFrames) + int(info.safetyOffset) + int(info.latency);
    std::vector<Strip> next;

    // System: every app playing through Zero Hijack. Its chain is the per-app chains; the strip shows the app count.
    {
        Strip s;
        s.kind = Strip::System;
        s.name = tr("system_5f1a");
        int apps = 0;
        for (auto& r : core.appRows()) apps += r.viaDriver ? 1 : 0;
        s.device = String(apps) + " " + (apps == 1 ? tr("app_3c1e") : tr("apps_8a2b"));
        s.route = tr("to_all_outputs_9d04");
        s.chain = tr("no_chain_41c2");
        s.hasFader = false;
        s.key = "system";
        next.push_back(std::move(s));
    }
    for (auto& in : core.inputPaths()) {
        Strip s;
        s.kind = Strip::Input;
        s.name = in.name;
        s.device = String("In ") + String(in.channel + 1) + (in.live ? String() : u8(" · ") + tr("absent_77e0"));
        s.route = in.toMic ? tr("to_zh_mic_2b7d") : in.toMix ? tr("to_all_outputs_9d04") : tr("not_routed_0c93");
        s.key = app::Core::inputOwner(in.name);
        s.slots = core.inputSlots(in.name);
        s.chain = s.slots.empty() ? tr("no_chain_41c2") : in.name;
        s.latencyMs = ms(in.latency);
        s.volumeDb = in.gainDb;
        s.muted = in.muted;
        s.showLufs = false;
        next.push_back(std::move(s));
    }
    {
        Strip s;
        s.kind = Strip::Main;
        s.name = core.preferredDevice().isNotEmpty() ? core.preferredDevice() : u8(info.name);
        s.device = u8(info.name) + u8(" · ") + String(core.engineConfig().mainOut + 1) + "/" + String(core.engineConfig().mainOut + 2)
                 + u8(" · ") + tr("vol_keys_6e21");
        s.route = tr("from_system_1f08");
        s.key = {};
        s.slots = core.slots();
        s.chain = core.currentChain().isNotEmpty() ? core.currentChain() : (s.slots.empty() ? tr("no_chain_41c2") : tr("unsaved_chain_5a90"));
        s.latencyMs = ms(base + core.totalLatencySamples());
        s.volumeDb = app::Core::volumeDb(core.masterVolume());
        s.muted = core.masterMuted();
        s.altered = core.monitorChannel().isNotEmpty() || core.monitorBand().isNotEmpty();
        s.listenKey = true;
        next.push_back(std::move(s));
    }
    for (auto& o : core.outputPaths()) {
        Strip s;
        s.kind = Strip::Output;
        s.name = o.name;
        s.device = (o.deviceUID.isEmpty() ? u8(info.name) : tr("other_device_3a55")) + u8(" · ") + String(o.pair + 1) + "/" + String(o.pair + 2)
                 + (o.live ? String() : u8(" · ") + tr("absent_77e0"));
        s.route = tr("from_system_1f08");
        s.key = app::Core::outputOwner(o.name);
        s.slots = core.outputSlots(o.name);
        s.chain = s.slots.empty() ? tr("no_chain_41c2") : o.name;
        s.latencyMs = ms(base + o.latency);
        s.volumeDb = o.gainDb;
        s.muted = o.muted;
        s.listenKey = true;
        next.push_back(std::move(s));
    }
    // Levels that are not measured per endpoint yet stay at rest; the main output and System have the engine's meters.
    for (size_t i = 0; i < next.size() && i < strips.size(); ++i)
        if (next[i].name == strips[i].name) {
            next[i].peakL = strips[i].peakL;
            next[i].peakR = strips[i].peakR;
            next[i].maxPeakDb = strips[i].maxPeakDb;
            next[i].lufs = strips[i].lufs;
        }
    strips = std::move(next);
    repaint();
}

void ConsoleView::timerCallback() {
    if (++ticks % 8 == 0) rebuild();
    auto& m = core.engine().meters();
    if (!preview) m.askLoudness();
    auto decay = [](float& v, float now) { v = std::max(now, v * 0.86f); };
    for (auto& s : strips) {
        float l = 0, r = 0, lufs = -200.f;
        if (preview) {
            const float t = float(ticks) * 0.21f + float(&s - strips.data());
            l = s.muted ? 0.f : 0.32f + 0.18f * std::sin(t);
            r = s.muted ? 0.f : 0.30f + 0.17f * std::sin(t * 1.3f);
            lufs = -16.4f;
        } else if (s.kind == Strip::System) {
            l = m.inL.exchange(0.f); r = m.inR.exchange(0.f); lufs = m.lufsIn.load();
        } else if (s.kind == Strip::Main) {
            l = m.outL.exchange(0.f); r = m.outR.exchange(0.f); lufs = m.lufsOut.load();
        }
        decay(s.peakL, l);
        decay(s.peakR, r);
        s.maxPeakDb = std::max(s.maxPeakDb, toDb(std::max(l, r)));
        s.lufs = lufs;
    }
    repaint(stripsArea());
}

// ------------------------------------------------------------------ layout

juce::Rectangle<int> ConsoleView::stripsArea() const {
    return getLocalBounds().withTrimmedTop(kHeaderH).withTrimmedBottom(kFooterH);
}

void ConsoleView::resized() { rebuild(); }

// ------------------------------------------------------------------ painting

void ConsoleView::paint(Graphics& g) {
    g.fillAll(bg);
    paintHeader(g, getLocalBounds().removeFromTop(kHeaderH));
    auto area = stripsArea();
    int x = area.getX();
    bool dividerDone = false;
    for (auto& s : strips) {
        if (!dividerDone && (s.kind == Strip::Main || s.kind == Strip::Output)) {
            // "+" column for inputs, then the divider between inputs and outputs.
            addInput = {x, area.getY(), kAddW, area.getHeight()};
            icon(g, icons::plus, addInput.withSizeKeepingCentre(16, 16).withY(area.getY() + 18).toFloat(), accent, 2.f);
            x += kAddW;
            g.setColour(line);
            g.fillRect(x, area.getY(), 1, area.getHeight());
            x += 1;
            dividerDone = true;
        }
        paintStrip(g, s, {x, area.getY(), kStripW, area.getHeight()});
        x += kStripW;
        g.setColour(panelLine);
        g.fillRect(x, area.getY(), 1, area.getHeight());
        x += 1;
    }
    addOutput = {x, area.getY(), kAddW, area.getHeight()};
    icon(g, icons::plus, addOutput.withSizeKeepingCentre(16, 16).withY(area.getY() + 18).toFloat(), accent, 2.f);
    paintFooter(g, getLocalBounds().removeFromBottom(kFooterH));
}

void ConsoleView::paintHeader(Graphics& g, juce::Rectangle<int> r) {
    g.setColour(bar);
    g.fillRect(r);
    g.setColour(panelLine);
    g.fillRect(r.removeFromBottom(1));
    r = r.reduced(16, 0);
    // Scene picker with the state lamp in front.
    const bool bypassed = core.bypass();
    lamp(g, juce::Rectangle<float>(float(r.getX()), float(r.getCentreY() - 4), 8.f, 8.f), bypassed ? bypass : green, !bypassed);
    const String scene = core.currentScene().isNotEmpty() ? core.currentScene() : tr("no_scene_6b0f");
    g.setFont(fonts::sans(15.f, 600));
    g.setColour(core.currentScene().isNotEmpty() ? text : faint);
    const int sw = textWidth(g.getCurrentFont(), scene);
    scenePicker = {r.getX(), r.getY(), 16 + sw + 22, r.getHeight()};
    g.drawText(scene, r.getX() + 16, r.getY(), sw + 2, r.getHeight(), juce::Justification::centredLeft);
    icon(g, icons::chevron, juce::Rectangle<float>(float(r.getX() + 20 + sw), float(r.getCentreY() - 6), 12.f, 12.f), dim, 2.f);
    // Problem count.
    if (const int problems = problemCount(); problems > 0) {
        const String t = u8("✕ ") + String(problems) + " " + (problems == 1 ? tr("problem_2e4a") : tr("problems_9c71"));
        g.setFont(fonts::sans(13.f, 500));
        g.setColour(danger);
        g.drawText(t, scenePicker.getRight() + 16, r.getY(), 200, r.getHeight(), juce::Justification::centredLeft);
    }
    // Settings, then Bypass all (an icon; a yellow pill when on).
    settingsButton = r.removeFromRight(28).withSizeKeepingCentre(28, 28);
    icon(g, kGear, settingsButton.reduced(6).toFloat(), dim, 1.8f);
    r.removeFromRight(8);
    if (bypassed) {
        g.setFont(fonts::sans(13.f, 600));
        const int w = textWidth(g.getCurrentFont(), tr("bypassed_4d19")) + 20;
        bypassButton = r.removeFromRight(w).withSizeKeepingCentre(w, 24);
        g.setColour(bypass);
        g.fillRoundedRectangle(bypassButton.toFloat(), 12.f);
        g.setColour(onBypass);
        g.drawText(tr("bypassed_4d19"), bypassButton, juce::Justification::centred);
    } else {
        bypassButton = r.removeFromRight(28).withSizeKeepingCentre(28, 28);
        g.setColour(dim);
        g.drawRect(bypassButton.withSizeKeepingCentre(12, 12).toFloat(), 1.6f);
    }
}

void ConsoleView::paintStrip(Graphics& g, Strip& s, juce::Rectangle<int> r) {
    const bool bypassed = core.bypass();
    auto col = r.reduced(12, 0);
    // 1. Header: lamp, name, device line. Clicking it opens the drawer.
    s.header = r.withHeight(56);
    auto h = col.removeFromTop(56);
    {
        auto top = h.withTrimmedTop(12).withHeight(20);
        const auto lampR = juce::Rectangle<float>(float(top.getX()), float(top.getCentreY() - 4), 8.f, 8.f);
        if (s.muted) lamp(g, lampR, faint, false);
        else if (s.altered) lamp(g, lampR, altered, true, true);
        else lamp(g, lampR, green, true);
        g.setFont(fonts::sans(14.f, 600));
        g.setColour(s.muted ? faint : text);
        g.drawFittedText(s.name, top.withTrimmedLeft(16), juce::Justification::centredLeft, 1, 0.9f);
        g.setFont(fonts::sans(12.f));
        g.setColour(s.altered ? altered : faint);
        String line2 = s.device;
        if (s.muted) line2 = tr("muted_8b3e") + u8(" · ") + line2;
        if (s.altered) line2 = core.monitorChannel().isNotEmpty() || core.monitorBand().isNotEmpty() ? tr("altered_44f0") : line2;
        g.drawFittedText(line2, h.withTrimmedTop(34).withHeight(16), juce::Justification::centredLeft, 1, 0.9f);
    }
    g.setColour(panelLine);
    g.fillRect(r.getX(), col.getY(), r.getWidth(), 1);
    // 2. Route and 3. chain picker.
    auto rowText = [&](juce::Rectangle<int> row, const String& t, juce::Colour c) {
        g.setFont(fonts::sans(13.f, 500));
        g.setColour(c);
        g.drawFittedText(t, row.withTrimmedRight(16), juce::Justification::centredLeft, 1, 0.9f);
        icon(g, icons::chevron, juce::Rectangle<float>(float(row.getRight() - 12), float(row.getCentreY() - 5), 10.f, 10.f), faint, 2.f);
    };
    rowText(col.removeFromTop(30), s.route, dim);
    const bool noChain = s.slots.empty() && s.kind != Strip::System;
    rowText(col.removeFromTop(30), s.chain, noChain || s.kind == Strip::System ? faint : text);
    // 4. Four plug-in slots.
    s.checks.clear();
    s.add = {};
    bool addShown = false;
    for (int i = 0; i < kSlots; ++i) {
        auto row = col.removeFromTop(kSlotH);
        g.setColour(panelLine);
        g.fillRect(row.getX(), row.getY(), row.getWidth(), 1);
        if (size_t(i) < s.slots.size()) {
            const auto& v = s.slots[size_t(i)];
            auto mark = row.removeFromLeft(20);
            if (v.failed) {
                icon(g, kReload, mark.withSizeKeepingCentre(13, 13).toFloat(), danger, 2.f);
            } else if (v.active) {
                icon(g, kCheck, mark.withSizeKeepingCentre(14, 14).toFloat(), bypassed ? fainter : accent, 2.4f);
            }
            s.checks.push_back({v.id, mark.withHeight(kSlotH)});
            const String name = u8(v.name);
            g.setFont(fonts::sans(13.f, 500));
            g.setColour(v.failed ? danger : (!v.active || bypassed) ? fainter : soft);
            g.drawFittedText(name, row, juce::Justification::centredLeft, 1, 0.9f);
            if (!v.active && !v.failed) {
                const int w = std::min(row.getWidth(), textWidth(g.getCurrentFont(), name));
                g.fillRect(row.getX(), row.getCentreY(), w, 1);
            }
        } else if (!addShown && s.kind != Strip::System) {
            s.add = row;
            icon(g, icons::plus, row.withSizeKeepingCentre(14, 14).toFloat(), accent, 2.f);
            addShown = true;
        }
    }
    g.setColour(panelLine);
    g.fillRect(r.getX(), col.getY(), r.getWidth(), 1);
    // 5. Latency (dotted underline: hover explains it).
    {
        auto row = col.removeFromTop(30);
        if (s.kind != Strip::System) {
            const String n = num(s.latencyMs, s.latencyMs < 10 ? 2 : 1);
            g.setFont(fonts::mono(13.f, 500));
            g.setColour(bypassed ? bypass : text);
            const int w = textWidth(g.getCurrentFont(), n);
            g.drawText(n, row.withWidth(w + 2), juce::Justification::centredLeft);
            for (int dx = 0; dx < w; dx += 3) g.fillRect(row.getX() + dx, row.getCentreY() + 9, 1, 1);
            g.setFont(fonts::sans(12.f));
            g.setColour(faint);
            g.drawText("ms", row.withTrimmedLeft(w + 6), juce::Justification::centredLeft);
        }
    }
    // 8. Keys (bottom), 7. readout above them, 6. meter and fader in what is left.
    auto keys = col.removeFromBottom(40).withSizeKeepingCentre(col.getWidth(), 24);
    auto readout = col.removeFromBottom(52);
    g.setColour(panelLine);
    g.fillRect(r.getX(), readout.getY(), r.getWidth(), 1);
    {
        // Small stack top-left: max peak over LUFS; the volume large on the right.
        g.setFont(fonts::mono(12.f));
        g.setColour(faint);
        g.drawText(dbText(s.maxPeakDb), readout.getX(), readout.getY() + 8, 60, 14, juce::Justification::centredLeft);
        if (s.showLufs)
            g.drawText(s.lufs > -100.f ? num(s.lufs, 1) : u8("—"), readout.getX(), readout.getY() + 24, 60, 14, juce::Justification::centredLeft);
        g.setFont(fonts::mono(24.f, 300));
        g.setColour(s.muted ? faint : text);
        g.drawText(s.hasFader ? dbText(s.volumeDb) : u8("0,0").replace(",", String(decimalSeparator())), readout.withTrimmedTop(4),
                   juce::Justification::centredRight);
    }
    {
        auto mf = col.reduced(0, 12);
        // Meters: one per channel, text-coloured fill, 1 px peak tick.
        auto meters = mf.removeFromLeft(22);
        for (int ch = 0; ch < 2; ++ch) {
            auto m = meters.removeFromLeft(9);
            meters.removeFromLeft(4);
            g.setColour(control);
            g.fillRect(m);
            const float p = meterPos(ch == 0 ? s.peakL : s.peakR);
            const int fh = int(float(m.getHeight()) * p);
            g.setColour((ch == 0 ? s.peakL : s.peakR) >= 1.f ? danger : (s.muted ? fainter : text));
            g.fillRect(m.withTrimmedTop(m.getHeight() - fh));
        }
        // Fader: a track and a 2 px handle.
        mf.removeFromLeft(18);
        s.fader = mf.withWidth(36);
        if (s.hasFader) {
            auto track = s.fader.withSizeKeepingCentre(2, s.fader.getHeight());
            g.setColour(line);
            g.fillRect(track);
            const int y = track.getBottom() - int(float(track.getHeight()) * faderPos(s.volumeDb));
            g.setColour(text);
            g.fillRect(s.fader.getX() + 4, y - 1, s.fader.getWidth() - 8, 2);
            // 0 dB tick.
            g.setColour(faint);
            const int y0 = track.getBottom() - int(float(track.getHeight()) * faderPos(0.f));
            g.fillRect(s.fader.getRight() + 2, y0, 6, 1);
        } else {
            s.fader = {};
        }
    }
    // Keys: M, B, and L on outputs.
    auto key = [&](juce::Rectangle<int> k, const char* t, bool lit, juce::Colour on, juce::Colour onText) {
        g.setColour(lit ? on : control);
        g.fillRoundedRectangle(k.toFloat(), 4.f);
        g.setFont(fonts::sans(12.f, 600));
        g.setColour(lit ? onText : dim);
        g.drawText(t, k, juce::Justification::centred);
    };
    const int kw = 32;
    s.keyM = keys.removeFromLeft(kw);
    key(s.keyM, "M", s.muted, text, bg);
    keys.removeFromLeft(6);
    s.keyB = keys.removeFromLeft(kw);
    key(s.keyB, "B", bypassed, bypass, onBypass);
    keys.removeFromLeft(6);
    s.keyL = {};
    if (s.listenKey) {
        s.keyL = keys.removeFromLeft(kw);
        key(s.keyL, "L", s.altered, altered, onAltered);
    }
}

void ConsoleView::paintFooter(Graphics& g, juce::Rectangle<int> r) {
    g.setColour(panelLine);
    g.fillRect(r.removeFromTop(1));
    const auto info = core.deviceInfo();
    const uint64_t dropouts = preview ? 0 : core.engine().health().late.load();
    const String t = fmtRate(info.sampleRate > 0 ? info.sampleRate : 48000.0) + u8(" · ") + String(int(info.bufferFrames)) + " smp"
                   + u8(" · ") + String(int64_t(dropouts)) + " " + tr("dropouts_5e8c");
    g.setFont(fonts::mono(11.f));
    g.setColour(faint);
    g.drawText(t, r.reduced(16, 0), juce::Justification::centredLeft);
}

int ConsoleView::problemCount() const {
    int n = 0;
    for (auto& s : strips)
        for (auto& v : s.slots) n += v.failed ? 1 : 0;
    return n;
}

// ------------------------------------------------------------------ interaction

void ConsoleView::mouseDown(const juce::MouseEvent& e) {
    const auto p = e.getPosition();
    dragStrip = -1;
    if (bypassButton.contains(p)) { core.setBypass(!core.bypass()); repaint(); return; }
    if (settingsButton.contains(p)) { if (onSettings) onSettings(); return; }
    if (scenePicker.contains(p)) { showSceneMenu(); return; }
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
        if (s.add.contains(p)) { if (onAddPlugin) onAddPlugin(s.key); return; }
        if (s.keyM.contains(p)) { toggleMute(s); return; }
        if (s.keyB.contains(p)) { core.setBypass(!core.bypass()); repaint(); return; }
        if (s.keyL.contains(p)) { if (s.altered) core.toggleMonitor("off"); else if (onOpen) onOpen(int(i)); return; }
        if (s.header.contains(p)) { if (onOpen) onOpen(int(i)); return; }
        if (s.fader.contains(p) && s.hasFader) { dragStrip = int(i); mouseDrag(e); return; }
    }
}

void ConsoleView::mouseDrag(const juce::MouseEvent& e) {
    if (dragStrip < 0 || size_t(dragStrip) >= strips.size()) return;
    auto& s = strips[size_t(dragStrip)];
    const float pos = 1.f - float(e.getPosition().y - s.fader.getY()) / float(std::max(1, s.fader.getHeight()));
    s.volumeDb = faderDb(juce::jlimit(0.f, 1.f, pos));
    if (s.kind == Strip::Main) {
        // The master volume is the driver's 0..1 scalar (it attenuates only).
        const float db = std::min(0.f, s.volumeDb);
        core.setMasterVolume(db <= -64.f ? 0.f : std::pow((db + 64.f) / 64.f, 2.f));
    } else if (s.kind == Strip::Output) {
        for (auto& o : core.outputPaths())
            if (o.name == s.name) core.setOutputPath(o.name, o.pair, s.volumeDb, o.muted);
    } else if (s.kind == Strip::Input) {
        for (auto& in : core.inputPaths())
            if (in.name == s.name) core.setInputPath(in.name, s.volumeDb, in.muted, in.toMix, in.toMic);
    }
    repaint();
}

void ConsoleView::mouseUp(const juce::MouseEvent&) { dragStrip = -1; }

void ConsoleView::toggleMute(Strip& s) {
    if (s.kind == Strip::Main) core.setMasterMuted(!s.muted);
    else if (s.kind == Strip::Output) {
        for (auto& o : core.outputPaths())
            if (o.name == s.name) core.setOutputPath(o.name, o.pair, o.gainDb, !o.muted);
    } else if (s.kind == Strip::Input) {
        for (auto& in : core.inputPaths())
            if (in.name == s.name) core.setInputPath(in.name, in.gainDb, !in.muted, in.toMix, in.toMic);
    }
    rebuild();
}

void ConsoleView::showSceneMenu() {
    juce::PopupMenu m;
    const auto names = core.sceneNames();
    for (int i = 0; i < names.size(); ++i) m.addItem(i + 1, names[i], true, names[i] == core.currentScene());
    if (!names.isEmpty()) m.addSeparator();
    m.addItem(1000, tr("save_scene_7c3d"));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(scenePicker)),
                    [this, names](int r) {
                        if (r > 0 && r <= names.size()) core.recallScene(names[r - 1]);
                        else if (r == 1000) core.saveScene(core.currentScene().isNotEmpty() ? core.currentScene() : tr("scene_default_1a7e"));
                        rebuild();
                    });
}

}  // namespace zh::ui
