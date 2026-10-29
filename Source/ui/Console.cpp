// The main window's console (docs/DESIGN.md §4.1, §4.2, §4.4): a header with the scene and the global bypass, one channel
// strip per endpoint (inputs, then outputs) and a footer with the running format. Everything is painted here; the strip's
// hit areas are kept from the last paint so clicks land on what was drawn.
#include "Panels.h"
#include "Views.h"

#include <cmath>
#include <set>
#include <tuple>

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {

constexpr int kCompactH = 88, kLabelW = 110, kRowH = 40;
constexpr int kHeaderH = 44, kFooterH = 26, kStripW = 176, kAddW = 44, kSlotH = 28, kSlots = 4;
constexpr const char* kCheck = "M5 12.5l4.5 4.5L19 7.5";
constexpr const char* kTrash = "M4 7h16M10 11v6M14 11v6M5 7l1 13h12l1-13M9 7V4h6v3";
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
    bool muted = false, altered = false, hasFader = true, showLufs = true, listenKey = false, bypassed = false;
    // Hit areas from the last paint.
    juce::Rectangle<int> header, fader, keyM, keyB, keyL, latency, routeHit, chainHit;
    std::vector<std::pair<int, juce::Rectangle<int>>> checks;   // slot id → its check mark
    juce::Rectangle<int> add;
};

ConsoleView::ConsoleView(app::Core& c) : core(c) {
    setOpaque(true);
    setWantsKeyboardFocus(true);
    startTimerHz(30);
}

ConsoleView::~ConsoleView() = default;

void ConsoleView::rebuild() {
    const auto info = core.deviceInfo();
    const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
    auto ms = [&](int samples) { return 1000.0 * double(samples) / rate; };
    const int base = int(info.bufferFrames) + int(info.safetyOffset) + int(info.latency) + int(info.streamLatency) + (core.isPreview() ? 72 : int(core.engine().driverAddedFrames()));   // same total as the latency card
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
        s.device = String("In ") + String(in.channel + 1) + (in.mono ? String() : "+" + String(in.channel + 2)) + (in.live ? String() : u8(" · ") + tr("absent_77e0"));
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
    for (auto& s : next) s.bypassed = core.bypass() || core.endpointBypassed(s.key);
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
        } else {
            std::tie(l, r) = core.takePathPeak(s.key);
        }
        if (s.kind == Strip::System) { inPeakDb = toDb(std::max(l, r)) > inPeakDb ? toDb(std::max(l, r)) : inPeakDb - 0.5f; inLufs = lufs; }
        decay(s.peakL, l);
        decay(s.peakR, r);
        s.maxPeakDb = std::max(s.maxPeakDb, toDb(std::max(l, r)));
        s.lufs = lufs;
    }
    repaint(stripsArea());
}

// ------------------------------------------------------------------ layout

juce::Rectangle<int> ConsoleView::stripsArea() const {
    return getLocalBounds().withTrimmedTop(kHeaderH + bannerSpace + stateBanners() * 48).withTrimmedBottom(kFooterH);
}

void ConsoleView::resized() { rebuild(); }

// ------------------------------------------------------------------ painting

void ConsoleView::paint(Graphics& g) {
    if (mini) { paintMini(g); return; }
    g.fillAll(bg);
    paintHeader(g, getLocalBounds().removeFromTop(kHeaderH));
    paintStateBanners(g, getLocalBounds().withTrimmedTop(kHeaderH + bannerSpace).withHeight(stateBanners() * 48));
    auto area = stripsArea();
    if (open >= 0 && size_t(open) < strips.size()) {
        // Compact row of every strip, then the open one's drawer.
        auto row = area.removeFromTop(kCompactH);
        int x = row.getX();
        for (size_t i = 0; i < strips.size(); ++i) {
            paintCompact(g, strips[i], {x, row.getY(), kStripW, row.getHeight()}, int(i) == open);
            x += kStripW;
            g.setColour(panelLine);
            g.fillRect(x, row.getY(), 1, row.getHeight());
            x += 1;
        }
        g.setColour(line);
        g.fillRect(area.removeFromTop(1));
        {
            juce::Graphics::ScopedSaveState clip(g);
            g.reduceClipRegion(area);
            const int visible = area.getHeight();
            paintDrawer(g, strips[size_t(open)], area.withY(area.getY() - drawerScroll).withHeight(4000));
            drawerScroll = juce::jlimit(0, std::max(0, drawerContentH - visible), drawerScroll);
        }
        paintFooter(g, getLocalBounds().removeFromBottom(kFooterH));
        return;
    }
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
    r = r.withTrimmedLeft(headerInset).withTrimmedRight(16);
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
    const bool bypassed = s.bypassed;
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
        g.setColour(s.altered ? altered : (s.bypassed && !core.bypass()) ? bypass : faint);
        String line2 = s.device;
        if (s.muted) line2 = tr("muted_8b3e") + u8(" · ") + line2;
        if (s.bypassed && !core.bypass()) line2 = tr("bypassed_4d19") + u8(" · ") + line2;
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
    s.routeHit = col.removeFromTop(30);
    rowText(s.routeHit, s.route, dim);
    const bool noChain = s.slots.empty() && s.kind != Strip::System;
    s.chainHit = col.removeFromTop(30);
    rowText(s.chainHit, s.chain, noChain || s.kind == Strip::System ? faint : text);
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
            s.latency = row.withWidth(w + 30);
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

void ConsoleView::paintCompact(Graphics& g, Strip& s, juce::Rectangle<int> r, bool selected) {
    if (selected) { g.setColour(navOn); g.fillRect(r); }
    s.header = r.withTrimmedBottom(36);
    auto c = r.reduced(12, 10);
    auto top = c.removeFromTop(18);
    const auto lampR = juce::Rectangle<float>(float(top.getX()), float(top.getCentreY() - 4), 8.f, 8.f);
    if (s.muted) lamp(g, lampR, faint, false); else if (s.altered) lamp(g, lampR, altered, true, true); else lamp(g, lampR, green, true);
    g.setFont(fonts::sans(13.f, 600));
    g.setColour(s.muted ? faint : text);
    g.drawFittedText(s.name, top.withTrimmedLeft(16), juce::Justification::centredLeft, 1, 0.9f);
    auto l2 = c.removeFromTop(18);
    g.setFont(fonts::sans(12.f));
    g.setColour(faint);
    const String chainLine = s.kind == Strip::System ? s.device : s.chain + u8(" · ") + String(int(s.slots.size()));
    const String lat = s.kind == Strip::System ? String() : num(s.latencyMs, s.latencyMs < 10 ? 2 : 1);
    g.drawFittedText(chainLine, l2.withTrimmedRight(44), juce::Justification::centredLeft, 1, 0.9f);
    g.setFont(fonts::mono(12.f));
    g.drawText(lat, l2, juce::Justification::centredRight);
    // Mini meter and keys.
    auto bottom = c.removeFromBottom(24);
    auto keys = bottom.removeFromRight(s.listenKey ? 3 * 26 : 2 * 26);
    auto key = [&](juce::Rectangle<int> k, const char* t, bool lit, juce::Colour on, juce::Colour onText) {
        k = k.withTrimmedLeft(4);
        g.setColour(lit ? on : control);
        g.fillRoundedRectangle(k.toFloat(), 4.f);
        g.setFont(fonts::sans(11.f, 600));
        g.setColour(lit ? onText : dim);
        g.drawText(t, k, juce::Justification::centred);
    };
    s.keyM = keys.removeFromLeft(26); key(s.keyM, "M", s.muted, text, bg);
    s.keyB = keys.removeFromLeft(26); key(s.keyB, "B", s.bypassed, bypass, onBypass);
    s.keyL = {};
    if (s.listenKey) { s.keyL = keys.removeFromLeft(26); key(s.keyL, "L", s.altered, altered, onAltered); }
    auto meter = bottom.withSizeKeepingCentre(bottom.getWidth() - 8, 6).withX(bottom.getX());
    for (int ch = 0; ch < 2; ++ch) {
        auto m = ch == 0 ? meter.removeFromTop(2) : meter.removeFromBottom(2);
        g.setColour(control); g.fillRect(m);
        g.setColour(s.muted ? fainter : text);
        g.fillRect(m.withWidth(int(float(m.getWidth()) * meterPos(ch == 0 ? s.peakL : s.peakR))));
    }
    s.fader = {};
    s.checks.clear();
    s.add = {};
}

int ConsoleView::section(Graphics& g, juce::Rectangle<int>& area, const String& label, int height) {
    auto r = area.removeFromTop(height);
    g.setColour(panelLine);
    g.fillRect(r.getX(), r.getY(), r.getWidth(), 1);
    g.setFont(fonts::label());
    g.setColour(faint);
    g.drawText(label, r.getX(), r.getY() + 14, kLabelW, 16, juce::Justification::centredLeft);
    return r.getX() + kLabelW;
}

void ConsoleView::paintDrawer(Graphics& g, Strip& s, juce::Rectangle<int> area) {
    const bool bypassed = s.bypassed;
    const int top = area.getY();
    area = area.reduced(40, 24);
    drawerChecks.clear();
    drawerNames.clear();
    drawerMore.clear();
    listenHits.clear();
    // Header: label line, title, latency on the right, × in the corner.
    drawerClose = area.withSize(24, 24).withX(area.getRight() - 24);
    icon(g, icons::close, drawerClose.reduced(4).toFloat(), dim, 2.f);
    auto head = area.removeFromTop(84).withTrimmedRight(40);
    const String kind = s.kind == Strip::Input ? tr("input_6c2d") : s.kind == Strip::System ? tr("input_6c2d") : tr("output_2f6b");
    g.setFont(fonts::label());
    g.setColour(faint);
    g.drawText(kind + u8(" · ") + s.device, head.getX(), head.getY(), head.getWidth() - 200, 16, juce::Justification::centredLeft);
    g.setFont(fonts::sans(32.f, 700));
    g.setColour(text);
    g.drawFittedText(s.name, head.getX(), head.getY() + 22, head.getWidth() - 200, 40, juce::Justification::centredLeft, 1, 0.9f);
    if (s.kind != Strip::System) {
        auto lat = head.removeFromRight(180);
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("latency_1b5e"), lat.withHeight(16), juce::Justification::centredRight);
        const String n = num(s.latencyMs, s.latencyMs < 10 ? 2 : 1);
        g.setFont(fonts::mono(36.f, 300));
        g.setColour(bypassed ? bypass : text);
        const int w = textWidth(g.getCurrentFont(), n);
        auto numR = lat.withTrimmedTop(20).withHeight(44).withTrimmedRight(28);
        drawerLatency = numR.withLeft(numR.getRight() - w).withRight(lat.getRight());
        g.drawText(n, numR, juce::Justification::centredRight);
        for (int dx = 0; dx < w; dx += 4) g.fillRect(numR.getRight() - w + dx, numR.getBottom() + 1, 2, 1);
        g.setFont(fonts::sans(13.f));
        g.setColour(faint);
        g.drawText("ms", lat.withTrimmedTop(20).withHeight(44), juce::Justification::centredRight);
    }
    // Mute and Bypass.
    {
        auto row = area.removeFromTop(44).withHeight(28);
        auto button = [&](juce::Rectangle<int> b, const String& t, bool lit, juce::Colour on, juce::Colour onText) {
            g.setColour(lit ? on : control);
            g.fillRoundedRectangle(b.toFloat(), 4.f);
            g.setFont(fonts::sans(13.f, 500));
            g.setColour(lit ? onText : text);
            g.drawText(t, b, juce::Justification::centred);
        };
        drawerMute = row.removeFromLeft(84);
        button(drawerMute, tr("mute_3d6a"), s.muted, text, bg);
        row.removeFromLeft(8);
        drawerBypass = row.removeFromLeft(96);
        button(drawerBypass, bypassed ? tr("bypassed_4d19") : tr("bypass_0a5c"), bypassed, bypass, onBypass);
    }
    // Sections by endpoint kind.
    auto rowLine = [&](int x, int y, int w) { g.setColour(panelLine); g.fillRect(x, y, w, 1); };
    appChevrons.clear();
    appAdds.clear();
    appFaders.clear();
    appMutes.clear();
    appSolos.clear();
    if (s.kind == Strip::System) {
        const auto rows = core.appRows();
        const auto info = core.deviceInfo();
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        int h = 48 + int(rows.size()) * kRowH;
        for (auto& a : rows)
            if (openApps.count(a.key)) h += (int(core.appSlots(a.key).size()) + 1) * 34;
        const int x = section(g, area, tr("apps_b71c"), h);
        int y = area.getY() - h + 6;
        for (auto& a : rows) {
            const auto slots = core.appSlots(a.key);
            const bool isOpen = openApps.count(a.key) > 0;
            auto chev = juce::Rectangle<int>(x - 4, y, 24, kRowH);
            appChevrons.push_back({a.key, chev});
            {
                juce::Graphics::ScopedSaveState st(g);
                const auto c = chev.withSizeKeepingCentre(12, 12).toFloat();
                if (!isOpen) g.addTransform(juce::AffineTransform::rotation(-juce::MathConstants<float>::halfPi, c.getCentreX(), c.getCentreY()));
                icon(g, icons::chevron, c, slots.empty() ? fainter : accent, 2.f);
            }
            drawAppIcon(g, a.bundleID, a.name, juce::Rectangle<float>(float(x + 22), float(y + 8), 22.f, 22.f));
            g.setFont(fonts::sans(14.f, 500));
            g.setColour(a.playing ? text : faint);
            g.drawText(a.name, x + 54, y, 220, kRowH - 2, juce::Justification::centredLeft);
            g.setFont(fonts::mono(13.f));
            g.setColour(dim);
            {   // fader, value, M and S
                const int R = area.getRight();
                const auto solo = juce::Rectangle<int>(R - 24, y + 8, 24, 22), mute = juce::Rectangle<int>(R - 52, y + 8, 24, 22);
                appMutes.push_back({a.key, mute});
                appSolos.push_back({a.key, solo});
                auto key = [&](juce::Rectangle<int> b, const char* t, bool lit) {
                    g.setColour(lit ? text : control);
                    g.fillRoundedRectangle(b.toFloat(), 4.f);
                    g.setFont(fonts::sans(12.f, 600));
                    g.setColour(lit ? bg : dim);
                    g.drawText(t, b, juce::Justification::centred);
                };
                key(mute, "M", a.muted);
                key(solo, "S", a.soloed);
                g.setFont(fonts::mono(13.f));
                g.setColour(dim);
                g.drawText(fmtGain(a.gainDb, a.muted), R - 128, y, 70, kRowH - 2, juce::Justification::centredRight);
                const auto fader = juce::Rectangle<int>(R - 288, y + 8, 150, 22);
                appFaders.push_back({a.key, fader});
                const float pos = juce::jlimit(0.f, 1.f, ((a.muted ? app::Core::kAppMinDb : a.gainDb) - app::Core::kAppMinDb) / (app::Core::kAppMaxDb - app::Core::kAppMinDb));
                g.setColour(a.playing ? line : panelLine);
                g.fillRect(fader.getX(), fader.getCentreY(), fader.getWidth(), 1);
                g.setColour(a.playing ? text : faint);
                g.fillRect(fader.getX() + int(pos * float(fader.getWidth() - 2)), fader.getCentreY() - 6, 2, 12);
            }
            if (!slots.empty()) {
                int lat = 0;
                for (auto& v : slots) lat += v.active ? v.latency : 0;
                g.setFont(fonts::sans(12.f));
                g.setColour(faint);
                g.drawText(String(int(slots.size())) + " " + (slots.size() == 1 ? tr("plug_in_lc_3f2e") : tr("plug_ins_4a10")) + u8(" · ") + num(1000.0 * lat / rate, 2) + " ms",
                           x + 280, y, 220, kRowH - 2, juce::Justification::centredLeft);
            }
            y += kRowH;
            rowLine(x, y, area.getRight() - x);
            if (!isOpen) continue;
            // The app's own plug-ins, in the chain row style, then its add action.
            for (auto& v : slots) {
                auto mark = juce::Rectangle<int>(x + 22, y, 24, 34);
                if (v.failed) icon(g, kReload, mark.withSizeKeepingCentre(13, 13).toFloat(), danger, 2.f);
                else if (v.active) icon(g, kCheck, mark.withSizeKeepingCentre(14, 14).toFloat(), accent, 2.4f);
                drawerChecks.push_back({v.id, mark});
                g.setFont(fonts::sans(13.f, 500));
                g.setColour(v.failed ? danger : v.active ? text : fainter);
                const String nm = u8(v.name);
                const int nw = textWidth(g.getCurrentFont(), nm);
                g.drawText(nm, x + 54, y, nw + 2, 34, juce::Justification::centredLeft);
                drawerNames.push_back({v.id, {x + 54, y, nw, 34}});
                g.setFont(fonts::mono(12.f));
                g.setColour(dim);
                g.drawText(num(1000.0 * v.latency / rate, 2), area.getRight() - 120, y, 120, 34, juce::Justification::centredRight);
                y += 34;
            }
            g.setFont(fonts::sans(13.f, 500));
            g.setColour(accent);
            const String addT = "+ " + tr("add_plug_in_a669");
            auto add = juce::Rectangle<int>(x + 54, y, textWidth(g.getCurrentFont(), addT) + 8, 34);
            g.drawText(addT, add, juce::Justification::centredLeft);
            appAdds.push_back({a.key, add});
            y += 34;
            rowLine(x, y, area.getRight() - x);
        }
        // Apps playing outside Zero Hijack, named, with the way to route them.
        juce::StringArray outside;
        for (auto& a : core.outsideApps()) outside.add(u8(a.name));
        outsideNames = outside.joinIntoString(", ");
        routeHelp = {};
        if (!outside.isEmpty()) {
            auto note = area.removeFromTop(36);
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
    } else {
        const String from = s.kind == Strip::Input ? tr("source_8e57") : tr("from_5a3c");
        const int x = section(g, area, from, 48);
        g.setFont(fonts::sans(14.f, 500));
        g.setColour(text);
        g.drawText(s.kind == Strip::Input ? s.device : tr("system_5f1a"), x, area.getY() - 48, 300, 44, juce::Justification::centredLeft);
        if (s.kind == Strip::Input) {
            // Peak meter of the incoming signal, between the channel and the note.
            auto well = juce::Rectangle<int>(x + 120, area.getY() - 48 + 18, 220, 8);
            g.setColour(control);
            g.fillRect(well);
            const float lin = std::max(s.peakL, s.peakR);
            g.setColour(lin >= 1.f ? danger : text);
            g.fillRect(well.withWidth(int(float(well.getWidth()) * meterPos(lin))));
            g.setFont(fonts::sans(12.f));
            g.setColour(faint);
            g.drawText(tr("gain_is_set_on_the_interface_7d4b"), x + 360, area.getY() - 48, area.getRight() - x - 360, 44, juce::Justification::centredRight);
        }
    }
    // Chain: Plug-in | ms | smp.
    if (s.kind != Strip::System) {
        const int h = 56 + int(s.slots.size()) * kRowH + kRowH;
        auto chainArea = area.withHeight(h);
        const int x = section(g, area, tr("chain_7d22"), h);
        const auto info = core.deviceInfo();
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        g.setFont(fonts::sans(13.f, 500));
        g.setColour(text);
        g.drawText(s.chain, chainArea.getX(), chainArea.getY() + 32, kLabelW - 12, 18, juce::Justification::centredLeft);
        int y = chainArea.getY() + 8;
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("plug_in_1e9c"), x + 28, y, 200, 16, juce::Justification::centredLeft);
        g.drawText("ms", chainArea.getRight() - 150, y, 60, 16, juce::Justification::centredRight);
        g.drawText("smp", chainArea.getRight() - 80, y, 60, 16, juce::Justification::centredRight);
        y += 24;
        if (bypassed) g.setOpacity(0.5f);
        for (auto& v : s.slots) {
            rowLine(x, y, chainArea.getRight() - x);
            auto mark = juce::Rectangle<int>(x, y, 24, kRowH);
            if (v.failed) {
                g.setColour(dangerBg);
                g.fillRect(x, y + 1, chainArea.getRight() - x, kRowH - 1);
                icon(g, kReload, mark.withSizeKeepingCentre(14, 14).toFloat(), danger, 2.f);
            } else if (v.active) {
                icon(g, kCheck, mark.withSizeKeepingCentre(16, 16).toFloat(), accent, 2.4f);
            }
            drawerChecks.push_back({v.id, mark});
            g.setFont(fonts::sans(14.f, 500));
            g.setColour(v.failed ? danger : v.active ? text : fainter);
            const String nm = u8(v.name);
            const int nw = textWidth(g.getCurrentFont(), nm);
            g.drawText(nm, x + 28, y, nw + 2, kRowH, juce::Justification::centredLeft);
            drawerNames.push_back({v.id, {x + 28, y, nw, kRowH}});
            g.setFont(fonts::sans(12.f));
            g.setColour(faint);
            g.drawText(v.failed ? tr("plug_in_error_6f31") : u8(v.maker) + u8(" · ") + u8(v.format), x + 40 + nw, y, 260, kRowH, juce::Justification::centredLeft);
            g.setFont(fonts::mono(13.f));
            g.setColour(dim);
            g.drawText(num(1000.0 * v.latency / rate, 2), chainArea.getRight() - 150, y, 60, kRowH, juce::Justification::centredRight);
            g.drawText(String(v.latency), chainArea.getRight() - 80, y, 60, kRowH, juce::Justification::centredRight);
            icon(g, v.failed ? kTrash : icons::more, juce::Rectangle<float>(float(chainArea.getRight() - 16), float(y + 13), 14.f, 14.f), v.failed ? danger : faint, v.failed ? 1.8f : 2.f);
            drawerMore.push_back({v.id, {chainArea.getRight() - 22, y, 26, kRowH}});
            y += kRowH;
        }
        g.setOpacity(1.f);
        rowLine(x, y, chainArea.getRight() - x);
        g.setFont(fonts::sans(14.f, 500));
        g.setColour(accent);
        const String addT = "+ " + tr("add_plug_in_a669");
        drawerAdd = {x, y, textWidth(g.getCurrentFont(), addT) + 8, kRowH};
        g.drawText(addT, drawerAdd, juce::Justification::centredLeft);
    }
    // System's own chain: empty, it is just the add button.
    if (s.kind == Strip::System) {
        const int x = section(g, area, tr("chain_7d22"), 48);
        g.setFont(fonts::sans(14.f, 500));
        g.setColour(accent);
        const String addT = "+ " + tr("add_plug_in_a669");
        drawerAdd = {x, area.getY() - 48, textWidth(g.getCurrentFont(), addT) + 8, 48};
        g.drawText(addT, drawerAdd, juce::Justification::centredLeft);
    }
    // To (inputs, System): where it goes; "Connect" for the ones it does not reach.
    toMicRow = toMixRow = {};
    if (s.kind == Strip::Input || s.kind == Strip::System) {
        bool toMic = false, toMix = true;
        for (auto& in : core.inputPaths()) if (in.name == s.name) { toMic = in.toMic; toMix = in.toMix; }
        std::vector<std::pair<String, bool>> rows;
        if (s.kind == Strip::Input) rows.push_back({"ZH Mic", toMic});
        for (auto& o : strips)
            if (o.kind == Strip::Main || o.kind == Strip::Output) rows.push_back({o.name, toMix});
        const int h = 24 + int(rows.size()) * 36;
        const int x = section(g, area, tr("to_8f3a"), h);
        int y = area.getY() - h + 6;
        for (size_t k = 0; k < rows.size(); ++k) {
            auto row = juce::Rectangle<int>(x, y, area.getRight() - x, 36);
            g.setFont(fonts::sans(14.f, 500));
            g.setColour(rows[k].second ? text : faint);
            g.drawText(rows[k].first, row, juce::Justification::centredLeft);
            if (s.kind == Strip::Input) {
                auto act = row.removeFromRight(120);
                g.setFont(fonts::sans(13.f, 500));
                g.setColour(rows[k].second ? dim : accent);
                g.drawText(rows[k].second ? tr("disconnect_2e9f") : tr("connect_6b0a"), act, juce::Justification::centredRight);
                if (k == 0) toMicRow = act; else if (k == 1) toMixRow = act;   // every output follows the same switch
                if (k > 1) toMixRow = toMixRow.getUnion(act);
            }
            y += 36;
            rowLine(x, y, area.getRight() - x);
        }
    }
    // Out (outputs): L/R meters with peak and LUFS, the Δ against what reaches the endpoint, volume, volume keys.
    drawerFader = volumeKeys = {};
    if (s.kind == Strip::Main || s.kind == Strip::Output) {
        const int x = section(g, area, tr("out_4b19"), 132);
        auto o = juce::Rectangle<int>(x, area.getY() - 132 + 14, area.getRight() - x, 112);
        auto meters = o.removeFromTop(40);
        auto readout = meters.removeFromRight(170);
        for (int ch = 0; ch < 2; ++ch) {
            auto m = meters.removeFromTop(14).withTrimmedBottom(6);
            g.setFont(fonts::mono(11.f));
            g.setColour(faint);
            g.drawText(ch == 0 ? "L" : "R", m.removeFromLeft(16), juce::Justification::centredLeft);
            m = m.withTrimmedRight(24);
            g.setColour(control);
            g.fillRect(m);
            const float lin = ch == 0 ? s.peakL : s.peakR;
            g.setColour(lin >= 1.f ? danger : text);
            g.fillRect(m.withWidth(int(float(m.getWidth()) * meterPos(lin))));
            // Scale ticks every 12 dB.
            g.setColour(bg);
            for (int db = -48; db < 0; db += 12) g.fillRect(m.getX() + int(float(m.getWidth()) * float(db + 60) / 60.f), m.getY(), 1, m.getHeight());
        }
        g.setFont(fonts::mono(13.f));
        g.setColour(text);
        g.drawText(dbText(s.maxPeakDb) + " dB", readout.removeFromTop(18), juce::Justification::centredRight);
        g.setColour(dim);
        g.drawText((s.lufs > -100.f ? num(s.lufs, 1) : u8("—")) + " LUFS", readout.removeFromTop(18), juce::Justification::centredRight);
        // Δ: two-sided around the centre, peak and LUFS against what reaches the endpoint.
        auto delta = o.removeFromTop(32).withTrimmedTop(6);
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(u8("Δ"), delta.removeFromLeft(16), juce::Justification::centredLeft);
        auto dreadout = delta.removeFromRight(170);
        auto bar = delta.withTrimmedRight(24).withSizeKeepingCentre(delta.getWidth() - 24, 6);
        g.setColour(control);
        g.fillRect(bar);
        const float dPeak = s.maxPeakDb > -99.f && inPeakDb > -99.f ? s.maxPeakDb - inPeakDb : 0.f;
        const float dLufs = s.lufs > -100.f && inLufs > -100.f ? s.lufs - inLufs : 0.f;
        const int cx = bar.getCentreX();
        const int dw = int(float(bar.getWidth() / 2) * juce::jlimit(-1.f, 1.f, dLufs / 12.f));
        g.setColour(text);
        g.fillRect(dw >= 0 ? juce::Rectangle<int>(cx, bar.getY(), dw, bar.getHeight()) : juce::Rectangle<int>(cx + dw, bar.getY(), -dw, bar.getHeight()));
        g.setColour(faint);
        g.fillRect(cx, bar.getY() - 3, 1, bar.getHeight() + 6);
        g.setFont(fonts::mono(12.f));
        g.setColour(dim);
        g.drawText(dbText(dPeak) + " / " + dbText(dLufs) + " LU", dreadout, juce::Justification::centredRight);
        // Volume and the volume-keys toggle.
        auto vol = o.removeFromTop(36).withTrimmedTop(6);
        g.setFont(fonts::label());
        g.setColour(faint);
        const String vl = tr("volume_7e5a");
        g.drawText(vl, vol.removeFromLeft(textWidth(fonts::label(), vl) + 12), juce::Justification::centredLeft);
        auto keys = vol.removeFromRight(340);
        drawerFader = vol.withTrimmedRight(24);
        auto track = drawerFader.withSizeKeepingCentre(drawerFader.getWidth(), 2);
        g.setColour(line);
        g.fillRect(track);
        const int hx = track.getX() + int(float(track.getWidth()) * faderPos(s.volumeDb));
        g.setColour(text);
        g.fillRect(hx - 1, drawerFader.getCentreY() - 8, 2, 16);
        g.setFont(fonts::mono(13.f));
        g.drawText(dbText(s.volumeDb) + " dB", keys.removeFromLeft(80), juce::Justification::centredRight);
        keys.removeFromLeft(24);
        // Toggle: only the main output follows the Mac's volume keys.
        const bool on = s.kind == Strip::Main;
        volumeKeys = keys.removeFromRight(34).withSizeKeepingCentre(30, 16);
        g.setColour(on ? accent : control);
        g.fillRoundedRectangle(volumeKeys.toFloat(), 8.f);
        g.setColour(on ? onAccent : dim);
        g.fillEllipse(juce::Rectangle<float>(float(on ? volumeKeys.getRight() - 14 : volumeKeys.getX() + 2), float(volumeKeys.getY() + 2), 12.f, 12.f));
        g.setFont(fonts::sans(12.f));
        g.setColour(dim);
        g.drawFittedText(tr("mac_volume_keys_control_this_1d6c"), keys.withTrimmedRight(8), juce::Justification::centredRight, 1, 0.85f);
    }
    // Listen (outputs): two segmented controls, always visible.
    if (s.listenKey) {
        const int x = section(g, area, tr("listen_3e88"), 56);
        const int y = area.getY() - 56 + 12;
        auto segs = [&](int sx, std::initializer_list<std::pair<const char*, String>> items, const String& current) {
            g.setFont(fonts::sans(13.f, 500));
            for (auto& [name, label] : items) {
                const int w = textWidth(g.getCurrentFont(), label) + 24;
                juce::Rectangle<int> b(sx, y, w, 28);
                const bool on = current == name;
                g.setColour(on ? (String(name).isEmpty() ? control : altered) : bg);
                g.fillRect(b);
                g.setColour(line);
                g.drawRect(b, 1);
                g.setColour(on && String(name).isNotEmpty() ? onAltered : on ? text : dim);
                g.drawText(label, b, juce::Justification::centred);
                listenHits.push_back({String(name).isEmpty() ? (sx == x ? String("stereo") : String("full")) : String(name), b});
                sx += w - 1;
            }
            return sx;
        };
        int sx = segs(x, {{"", tr("stereo_19a2")}, {"mono", tr("mono_2c8b")}, {"side", tr("side_5b07")}, {"left", tr("left_8d1f")}, {"right", tr("right_0e4c")}}, core.monitorChannel());
        segs(sx + 16, {{"", tr("full_4f63")}, {"lows", tr("lows_7a30")}, {"lowmids", tr("low_mids_2d95")}, {"mids", tr("mids_6c48")}, {"highs", tr("highs_9b12")}}, core.monitorBand());
    }
    drawerContentH = area.getY() - top + 48;
}

void ConsoleView::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    if (open < 0 || mini) { Component::mouseWheelMove(e, w); return; }
    drawerScroll = std::max(0, drawerScroll - int(w.deltaY * 240.f));
    repaint();
}

// ------------------------------------------------------------------ state banners (docs/DESIGN.md §6)

int ConsoleView::stateBanners() const {
    if (mini) return 0;
    const bool altered = core.monitorChannel().isNotEmpty() || core.monitorBand().isNotEmpty();
    return (core.bypass() ? 1 : 0) + (altered ? 1 : 0);
}

void ConsoleView::paintStateBanners(Graphics& g, juce::Rectangle<int> r) {
    backToFull = {};
    auto banner = [&](juce::Colour fill, juce::Colour edge, juce::Colour ink, bool diamond, const String& bold, const String& rest) {
        auto b = r.removeFromTop(48).reduced(16, 4);
        g.setColour(fill);
        g.fillRoundedRectangle(b.toFloat(), 6.f);
        g.setColour(edge.withAlpha(0.5f));
        g.drawRoundedRectangle(b.toFloat().reduced(0.5f), 6.f, 1.f);
        auto in = b.reduced(14, 0);
        lamp(g, juce::Rectangle<float>(float(in.getX()), float(in.getCentreY() - 4), 8.f, 8.f), edge, true, diamond);
        in.removeFromLeft(18);
        g.setFont(fonts::sans(13.f, 600));
        g.setColour(edge);
        const int bw = textWidth(g.getCurrentFont(), bold);
        g.drawText(bold, in.removeFromLeft(bw + 6), juce::Justification::centredLeft);
        g.setFont(fonts::sans(13.f));
        g.setColour(ink);
        return std::make_pair(in, rest);
    };
    if (core.bypass()) {
        auto [in, rest] = banner(bypassBg, bypass, text, false, tr("bypassed_dot_8e21"), tr("every_chain_is_off_3f70"));
        g.drawText(rest, in, juce::Justification::centredLeft);
    }
    const String ch = core.monitorChannel(), band = core.monitorBand();
    if (ch.isNotEmpty() || band.isNotEmpty()) {
        String mode;
        for (auto& k : {ch, band})
            if (k.isNotEmpty()) mode += (mode.isEmpty() ? String() : u8(" · ")) + tr("monitor_badge_" + k.toStdString());
        String where;
        for (auto& s : strips) if (s.kind == Strip::Main) where = s.name;
        auto [in, rest] = banner(alteredBg, altered, text, true, tr("altered_dot_5d02"),
                                 where + " " + tr("plays_9b40") + " " + mode + tr("not_what_its_chain_sends_61c7"));
        g.setFont(fonts::sans(13.f, 600));
        const String back = tr("back_to_stereo_full_2a8e");
        const int w = textWidth(g.getCurrentFont(), back) + 20;
        backToFull = in.removeFromRight(w).withSizeKeepingCentre(w, 26);
        g.setColour(altered);
        g.fillRoundedRectangle(backToFull.toFloat(), 4.f);
        g.setColour(onAltered);
        g.drawText(back, backToFull, juce::Justification::centred);
        g.setFont(fonts::sans(13.f));
        g.setColour(text);
        g.drawFittedText(rest, in.withTrimmedRight(12), juce::Justification::centredLeft, 1, 0.9f);
    }
}

// ------------------------------------------------------------------ mini console (menu bar)

void ConsoleView::paintMini(Graphics& g) {
    g.fillAll(bar);
    auto r = getLocalBounds();
    // Header: lamp, scene picker, Bypass all.
    {
        auto h = r.removeFromTop(kHeaderH).reduced(14, 0);
        const bool bypassed = core.bypass();
        lamp(g, juce::Rectangle<float>(float(h.getX()), float(h.getCentreY() - 4), 8.f, 8.f), bypassed ? bypass : green, !bypassed);
        const String scene = core.currentScene().isNotEmpty() ? core.currentScene() : tr("no_scene_6b0f");
        g.setFont(fonts::sans(15.f, 600));
        g.setColour(core.currentScene().isNotEmpty() ? text : faint);
        const int sw = textWidth(g.getCurrentFont(), scene);
        scenePicker = {h.getX(), h.getY(), 16 + sw + 22, h.getHeight()};
        g.drawText(scene, h.getX() + 16, h.getY(), sw + 2, h.getHeight(), juce::Justification::centredLeft);
        icon(g, icons::chevron, juce::Rectangle<float>(float(h.getX() + 20 + sw), float(h.getCentreY() - 6), 12.f, 12.f), dim, 2.f);
        settingsButton = {};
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
            g.setColour(dim);
            g.drawRect(bypassButton.withSizeKeepingCentre(12, 12).toFloat(), 1.6f);
        }
    }
    g.setColour(panelLine);
    g.fillRect(r.removeFromTop(1));
    const bool selected = open >= 0 && size_t(open) < strips.size();
    auto stripsR = selected ? r.removeFromTop(196) : r;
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
    auto c = r.reduced(14, 8);
    auto head = c.removeFromTop(28);
    drawerClose = head.removeFromRight(24).withSizeKeepingCentre(24, 24);
    icon(g, icons::close, drawerClose.reduced(5).toFloat(), dim, 2.f);
    g.setFont(fonts::label());
    g.setColour(faint);
    const String lbl = tr("chain_7d22") + u8(" · ") + s.name;
    const int lw = std::min(textWidth(g.getCurrentFont(), lbl) + 4, head.getWidth() * 45 / 100);
    g.drawText(lbl, head.removeFromLeft(lw), juce::Justification::centredLeft, true);
    g.setFont(fonts::sans(13.f, 500));
    g.setColour(s.slots.empty() ? faint : text);
    g.drawText(s.chain, head.withTrimmedLeft(12), juce::Justification::centredLeft, true);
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
        g.setColour(v.failed ? danger : v.active ? text : fainter);
        const String nm = u8(v.name);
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
        g.drawText(addT, drawerAdd, juce::Justification::centredLeft);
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
    s.keyM = c.removeFromBottom(22).withSizeKeepingCentre(28, 22);
    g.setColour(s.muted ? text : control);
    g.fillRoundedRectangle(s.keyM.toFloat(), 4.f);
    g.setFont(fonts::sans(11.f, 600));
    g.setColour(s.muted ? bg : dim);
    g.drawText("M", s.keyM, juce::Justification::centred);
    s.keyB = s.keyL = {};
    g.setFont(fonts::mono(14.f, 300));
    g.setColour(s.muted ? faint : text);
    g.drawText(s.hasFader ? dbText(s.volumeDb) : String(), c.removeFromBottom(22), juce::Justification::centred);
    // Meter (two thin bars) and fader.
    auto mf = c.reduced(0, 6);
    auto meters = mf.removeFromLeft(12);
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
        const int y = track.getBottom() - int(float(track.getHeight()) * faderPos(s.volumeDb));
        g.setColour(text);
        g.fillRect(s.fader.getX() + 2, y - 1, s.fader.getWidth() - 4, 2);
    }
    s.checks.clear();
    s.add = {};
}

void ConsoleView::openDrawer(int strip) {
    open = strip;
    drawerScroll = 0;
    rebuild();
}

bool ConsoleView::keyPressed(const juce::KeyPress& k) {
    if (k == juce::KeyPress::escapeKey && open >= 0) { openDrawer(-1); return true; }
    return false;
}

// ------------------------------------------------------------------ interaction

void ConsoleView::mouseDown(const juce::MouseEvent& e) {
    const auto p = e.getPosition();
    dragStrip = -1;
    dragDrawerFader = false;
    dragApp = {};
    if (bypassButton.contains(p)) { core.setBypass(!core.bypass()); rebuild(); return; }
    if (backToFull.contains(p)) { core.toggleMonitor("off"); rebuild(); return; }
    if (settingsButton.contains(p)) { if (onSettings) onSettings(); return; }
    if (scenePicker.contains(p)) { showSceneMenu(); return; }
    if (const int at = latencyAt(p); at >= 0) {
        if (onLatency) onLatency(localAreaToGlobal(open >= 0 ? drawerLatency : strips[size_t(at)].latency), strips[size_t(at)].slots, true);
        return;
    }
    if (!mini && addOutput.contains(p) && open < 0) { showAddOutputMenu(); return; }
    if (!mini && addInput.contains(p) && open < 0) { showAddInputMenu(); return; }
    if (p.y < kHeaderH) { if (onDragWindow) onDragWindow(e.getNumberOfClicks() == 2); return; }
    if (open >= 0 && size_t(open) < strips.size()) {
        auto& s = strips[size_t(open)];
        if (drawerClose.contains(p)) { openDrawer(-1); return; }
        if (!mini && drawerMute.contains(p)) { toggleMute(s); return; }
        if (!mini && drawerBypass.contains(p)) { core.setEndpointBypassed(s.key, !core.endpointBypassed(s.key)); rebuild(); return; }
        if (drawerAdd.contains(p)) { if (onAddPlugin) onAddPlugin(s.key); return; }
        if (routeHelp.contains(p)) { if (onRoutingHelp) onRoutingHelp(outsideNames); return; }
        if (toMicRow.contains(p) || toMixRow.contains(p))
            for (auto& in : core.inputPaths())
                if (in.name == s.name) {
                    const bool mic = toMicRow.contains(p);
                    core.setInputPath(in.name, in.gainDb, in.muted, mic ? in.toMix : !in.toMix, mic ? !in.toMic : in.toMic);
                    rebuild();
                    return;
                }
        if (!mini && drawerFader.contains(p)) { dragStrip = open; dragDrawerFader = true; mouseDrag(e); return; }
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
        for (auto& [key, r] : appSolos)
            if (r.contains(p)) { for (auto& a : core.appRows()) if (a.key == key) core.setAppSoloed(key, !a.soloed); repaint(); return; }
        for (auto& [key, r] : appFaders)
            if (r.expanded(0, 6).contains(p)) { dragApp = key; mouseDrag(e); return; }
        for (auto& [key, r] : appChevrons)
            if (r.contains(p)) { if (!openApps.erase(key)) openApps.insert(key); repaint(); return; }
        for (auto& [key, r] : appAdds)
            if (r.contains(p)) { if (onAddPlugin) onAddPlugin(key); return; }
        for (auto& [name, r] : listenHits)
            if (r.contains(p)) {
                const bool channel = name == "stereo" || name == "mono" || name == "side" || name == "left" || name == "right";
                const String cur = channel ? core.monitorChannel() : core.monitorBand();
                if (name == "stereo" || name == "full") { if (cur.isNotEmpty()) core.toggleMonitor(cur); }
                else if (cur != name) core.toggleMonitor(name);
                rebuild();
                return;
            }
    }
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
        if (open < 0 && !mini && s.routeHit.contains(p)) { showRouteMenu(int(i), s.routeHit); return; }
        if (open < 0 && !mini && s.chainHit.contains(p)) { showChainMenu(int(i), s.chainHit); return; }
        if (s.keyM.contains(p)) { toggleMute(s); return; }
        if (s.keyB.contains(p)) { core.setEndpointBypassed(s.key, !core.endpointBypassed(s.key)); rebuild(); return; }
        if (s.keyL.contains(p)) { if (s.altered) core.toggleMonitor("off"); else openDrawer(int(i)); return; }
        if (s.header.contains(p)) { openDrawer(open == int(i) ? -1 : int(i)); if (onOpen) onOpen(int(i)); return; }
        if (s.fader.contains(p) && s.hasFader) { dragStrip = int(i); mouseDrag(e); return; }
    }
}

void ConsoleView::mouseDrag(const juce::MouseEvent& e) {
    if (dragApp.isNotEmpty()) {
        for (auto& [key, r] : appFaders)
            if (key == dragApp) {
                const float pos = juce::jlimit(0.f, 1.f, float(e.getPosition().x - r.getX()) / float(std::max(1, r.getWidth() - 2)));
                const float db = app::Core::kAppMinDb + pos * (app::Core::kAppMaxDb - app::Core::kAppMinDb);
                for (auto& a : core.appRows()) if (a.key == key && a.muted) core.setAppMuted(key, false);
                core.setAppGain(key, db);
                repaint();
            }
        return;
    }
    if (dragStrip < 0 || size_t(dragStrip) >= strips.size()) return;
    auto& s = strips[size_t(dragStrip)];
    const float pos = dragDrawerFader ? float(e.getPosition().x - drawerFader.getX()) / float(std::max(1, drawerFader.getWidth()))
                                      : 1.f - float(e.getPosition().y - s.fader.getY()) / float(std::max(1, s.fader.getHeight()));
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

void ConsoleView::mouseUp(const juce::MouseEvent&) { dragStrip = -1; dragDrawerFader = false; dragApp = {}; }

int ConsoleView::latencyAt(juce::Point<int> p) const {
    if (open >= 0 && !mini && drawerLatency.contains(p)) return open;
    if (open >= 0 || mini) return -2;
    for (size_t i = 0; i < strips.size(); ++i)
        if (strips[i].kind != Strip::System && strips[i].latency.contains(p)) return int(i);
    return -2;
}

void ConsoleView::mouseMove(const juce::MouseEvent& e) {
    const int at = latencyAt(e.getPosition());
    if (at == hoveredLatency) return;
    hoveredLatency = at;
    if (at < 0) { if (onLatencyLeave) onLatencyLeave(); return; }
    const auto area = open >= 0 ? drawerLatency : strips[size_t(at)].latency;
    if (onLatency) onLatency(localAreaToGlobal(area), strips[size_t(at)].slots, false);
}

void ConsoleView::mouseExit(const juce::MouseEvent&) {
    if (hoveredLatency >= 0 && onLatencyLeave) onLatencyLeave();
    hoveredLatency = -2;
}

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

// Pairs of the main interface; the ones in use are greyed out.
void ConsoleView::showAddOutputMenu() {
    const auto info = core.deviceInfo();
    std::set<int> used{core.engineConfig().mainOut};
    for (auto& o : core.outputPaths()) if (o.deviceUID.isEmpty()) used.insert(o.pair);
    juce::PopupMenu m;
    for (int pair = 0; pair + 1 < int(info.outChannels); pair += 2)
        m.addItem(pair + 1, u8(info.name) + u8(" · ") + String(pair + 1) + "/" + String(pair + 2), !used.count(pair));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(addOutput.withHeight(40))),
                    [this](int r) {
                        if (r <= 0) return;
                        const int pair = r - 1;
                        core.addOutputPath(tr("output_2f6b") + " " + String(pair + 1) + "/" + String(pair + 2), pair);
                        rebuild();
                    });
}

// Each input device with its channels: one at a time (mono, to both sides) and the stereo pairs.
void ConsoleView::showAddInputMenu() {
    struct Pick { String uid, name; int channel; String label; bool mono; };
    auto picks = std::make_shared<std::vector<Pick>>();
    juce::PopupMenu m;
    std::vector<engine::OutputDevice> devices;
    if (preview) devices.push_back({"demo", "USB Audio Interface", 4, 0, false});
    else devices = engine::Engine::inputDevices();
    for (auto& d : devices) {
        juce::PopupMenu sub;
        for (int c = 0; c < int(d.channels); ++c) {
            picks->push_back({u8(d.uid), u8(d.name), c, "In " + String(c + 1), true});
            sub.addItem(int(picks->size()), picks->back().label);
        }
        for (int c = 0; c + 1 < int(d.channels); c += 2) {
            picks->push_back({u8(d.uid), u8(d.name), c, "In " + String(c + 1) + "+" + String(c + 2), false});
            sub.addItem(int(picks->size()), picks->back().label);
        }
        m.addSubMenu(u8(d.name), sub);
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

void ConsoleView::showSlotMenu(int id, juce::Rectangle<int> at) {
    juce::PopupMenu m;
    m.addItem(1, tr("move_up_aff4"));
    m.addItem(2, tr("move_down_98ff"));
    m.addSeparator();
    m.addItem(3, tr("remove_from_chain_e896"));
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)), [this, id](int r) {
        if (r == 1) core.moveSlot(id, -1);
        else if (r == 2) core.moveSlot(id, 1);
        else if (r == 3) core.removeSlot(id);
        rebuild();
    });
}

// Inputs choose where they go (the virtual mic, every output); outputs take System and the inputs routed to every output.
void ConsoleView::showRouteMenu(int strip, juce::Rectangle<int> at) {
    if (size_t(strip) >= strips.size()) return;
    const auto& s = strips[size_t(strip)];
    juce::PopupMenu m;
    if (s.kind == Strip::Input) {
        for (auto& in : core.inputPaths())
            if (in.name == s.name) {
                m.addItem(1, "ZH Mic", true, in.toMic);
                m.addItem(2, tr("to_all_outputs_9d04"), true, in.toMix);
            }
    } else if (s.kind == Strip::Main || s.kind == Strip::Output) {
        m.addItem(-1, tr("system_5f1a"), false, true);
        for (auto& in : core.inputPaths()) m.addItem(-1, in.name, false, in.toMix);
    } else {
        m.addItem(-1, tr("to_all_outputs_9d04"), false, true);
    }
    const String name = s.name;
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)), [this, name](int r) {
        if (r <= 0) return;
        for (auto& in : core.inputPaths())
            if (in.name == name) core.setInputPath(in.name, in.gainDb, in.muted, r == 2 ? !in.toMix : in.toMix, r == 1 ? !in.toMic : in.toMic);
        rebuild();
    });
}

// The main output switches between saved chains; an added endpoint can clear its chain or be removed.
void ConsoleView::showChainMenu(int strip, juce::Rectangle<int> at) {
    if (size_t(strip) >= strips.size()) return;
    const auto& s = strips[size_t(strip)];
    juce::PopupMenu m;
    const auto chains = core.chainInfos();
    if (s.kind == Strip::Main) {
        for (int i = 0; i < int(chains.size()); ++i) m.addItem(i + 1, chains[size_t(i)].name, true, chains[size_t(i)].name == core.currentChain());
        if (chains.empty()) m.addItem(-1, tr("no_saved_chains_yet_2234"), false);
    } else if (s.kind == Strip::Output || s.kind == Strip::Input) {
        m.addItem(1001, tr("clear_chain_6a1f"), !s.slots.empty());
        m.addSeparator();
        m.addItem(1002, s.kind == Strip::Output ? tr("remove_output_4c8e") : tr("remove_input_2b5d"));
    } else {
        return;
    }
    const auto kind = s.kind;
    const String name = s.name;
    const auto slots = s.slots;
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withTargetScreenArea(localAreaToGlobal(at)),
                    [this, kind, name, slots, chains](int r) {
                        if (r > 0 && r <= int(chains.size())) core.loadChain(chains[size_t(r - 1)].name);
                        else if (r == 1001) for (auto& v : slots) core.removeSlot(v.id);
                        else if (r == 1002) {
                            if (kind == Strip::Output) core.removeOutputPath(name);
                            else core.removeInputPath(name);
                        }
                        rebuild();
                    });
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
