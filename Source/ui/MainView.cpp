#include "Panels.h"
#include "Views.h"

#include <cmath>

#include "platform/Platform.h"
#include "ui/MasterVolume.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

// ================================================================== shared helpers

String fmtMs(double samples, double rate) {
    if (rate <= 0) return u8("—");
    const double ms = 1000.0 * samples / rate;
    return num(ms, ms < 10 ? 2 : 1) + " ms";
}

String fmtRate(double rate) {
    const double k = rate / 1000.0;
    return num(k, std::abs(k - std::round(k)) < 0.01 ? 0 : 1) + " kHz";
}

String fmtGain(float db, bool muted) {
    if (muted || db <= app::Core::kAppMinDb) return u8("−∞ dB");
    return (db > 0.04f ? "+" : "") + num(db, 1) + " dB";
}

juce::Image appIcon(const String& bundleID, const String&) {
    static std::map<String, juce::Image> cache;
    if (auto it = cache.find(bundleID); it != cache.end()) return it->second;
    juce::Image img;
    const auto png = platform::appIconPNG(bundleID.toStdString(), 64);
    if (!png.empty()) img = juce::ImageFileFormat::loadFrom(png.data(), png.size());
    cache[bundleID] = img;
    return img;
}

void drawAppIcon(Graphics& g, const String& bundleID, const String& name, juce::Rectangle<float> r) {
    auto img = appIcon(bundleID, name);
    if (img.isValid()) {
        g.drawImage(img, r, juce::RectanglePlacement::centred);
        return;
    }
    g.setColour(control);
    g.fillRoundedRectangle(r.reduced(1.f), 6.f);
    g.setColour(dim);
    g.setFont(fonts::sans(13.f, 600));
    g.drawText(name.substring(0, 1).toUpperCase(), r, juce::Justification::centred);
}

namespace {

String deviceShort(const app::Core& core) {
    String n = u8(core.deviceInfo().name);
    return n.isEmpty() ? tr("the_interface_bc2f") : n;
}

String pairName(int first) { return tr("outputs_0f08") + String(first + 1) + "/" + String(first + 2); }

String samplesText(double n) { return String(juce::roundToInt(n)) + tr("samples_fce1"); }

// Asks for a name in a small modal dialog.
void askText(const String& title, const String& message, const String& initial, std::function<void(String)> done) {
    auto* w = new juce::AlertWindow(title, message, juce::MessageBoxIconType::NoIcon);
    w->addTextEditor("v", initial, {});
    w->addButton(tr("save_ad0f"), 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton(tr("cancel_463a"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([w, done](int r) { if (r == 1) done(w->getTextEditorContents("v")); }), true);
}

void routingHelp(const String& app) {
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("how_to_route_it_df6b"),
        (app.isEmpty() ? tr("those_apps_038c") : app) +
        tr("use_a_different_audio_output_4b0b"));
}

// ================================================================== header

// What the output's own latency is made of, shown when its figure in the header is clicked.
class OutputLatencyInfo : public juce::Component {
public:
    OutputLatencyInfo(const engine::DeviceInfo& i, bool samples) : info(i), showSamples(samples) {
        rows = {{tr("safety_offset_57b0"), i.safetyOffset},
                {tr("device_276e"), i.latency},
                {tr("stream_fcea"), i.streamLatency}};
        note = tr("values_the_manufacturer_declares_44fc");
        if (i.bluetooth) note = tr("bluetooth_codec_estimate_varies_2da0");
        setSize(300, 36 + int(rows.size()) * 22 + 14 + 34);
    }

    void paint(juce::Graphics& g) override {
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        auto r = getLocalBounds().reduced(14, 10);
        auto ms = [&](double n) { return fmtMs(n, rate); };
        uint32_t total = 0;
        for (auto& row : rows) total += row.frames;
        auto head = r.removeFromTop(20);
        g.setColour(themed(juce::Colour(0xffe6e9ed)));
        g.setFont(fonts::sans(13.f, 600));
        g.drawText(tr("output_f451") + shortDevice(String(info.name)), head, juce::Justification::centredLeft, true);
        g.setFont(fonts::mono(13.f, 600));
        g.drawText(ms(total), head, juce::Justification::centredRight);
        r.removeFromTop(6);
        g.setColour(themed(juce::Colour(0xff2e333b)));
        g.fillRect(r.removeFromTop(1));
        r.removeFromTop(4);
        for (auto& row : rows) {
            auto line = r.removeFromTop(22);
            g.setColour(themed(juce::Colour(0xffc9ced5)));
            g.setFont(fonts::sans(12.5f));
            g.drawText(row.name, line, juce::Justification::centredLeft);
            g.setFont(fonts::mono(12.f));
            g.drawText(ms(row.frames), line.removeFromRight(70), juce::Justification::centredRight);
            if (showSamples) {
                g.setColour(themed(juce::Colour(0xff8a919b)));
                g.drawText(samplesText(row.frames), line.removeFromRight(100), juce::Justification::centredRight);
            }
        }
        r.removeFromTop(4);
        g.setColour(themed(juce::Colour(0xff2e333b)));
        g.fillRect(r.removeFromTop(1));
        r.removeFromTop(6);
        g.setColour(themed(juce::Colour(0xff8a919b)));
        g.setFont(fonts::sans(11.5f));
        g.drawFittedText(note, r, juce::Justification::topLeft, 2, 1.f);
    }

private:
    static String shortDevice(String n) { return n; }
    struct Row { String name; uint32_t frames; };
    engine::DeviceInfo info;
    bool showSamples;
    std::vector<Row> rows;
    String note;
};


// Hover card of the total latency: where every millisecond comes from. Shown in its own small window under the figure.
class LatencyDetail : public juce::Component {
public:
    struct Plugin { String name; int frames; };
    struct Data {
        double rate = 48000, chain = 0, driver = 0, buffer = 0;
        engine::DeviceInfo info;
        std::vector<Plugin> plugins;   // active ones that add latency
        bool samples = true, bypass = false, running = false;
        uint64_t late = 0;
    };

    LatencyDetail() { setOpaque(false); setInterceptsMouseClicks(false, false); }

    void set(Data d) {
        data = std::move(d);
        const int shown = int(std::min<size_t>(data.plugins.size(), kMaxPlugins));
        int h = 14 + 24 + 18 + 12 + 10;                          // top padding, title row, caption, bar, gap
        h += 4 * 40;                                              // chain, driver, buffer, output
        h += (data.plugins.empty() ? 1 : shown + (data.plugins.size() > size_t(shown) ? 1 : 0)) * 18;
        h += 3 * 18 + 8 + 2;                                      // output: safety, device, stream, and the gaps
        h += 12 + 28;                                             // footer
        setSize(kWidth, h);
        repaint();
    }

    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(themed(juce::Colour(0xff15181c)));
        g.fillRoundedRectangle(b, 10.f);
        g.setColour(themed(juce::Colour(0xff2e333b)));
        g.drawRoundedRectangle(b, 10.f, 1.f);

        const auto& d = data;
        const double output = d.info.safetyOffset + d.info.latency + d.info.streamLatency;
        const double total = d.chain + d.driver + d.buffer + output;
        auto ms = [&](double n) { return fmtMs(n, d.rate); };
        const auto txt = themed(juce::Colour(0xffe6e9ed)), soft = themed(juce::Colour(0xffc9ced5)), dim = themed(juce::Colour(0xff8a919b));

        auto r = getLocalBounds().reduced(16, 14);
        {
            auto head = r.removeFromTop(24);
            g.setColour(txt);
            g.setFont(fonts::sans(13.f, 600));
            g.drawText(tr("lat_total_title_7a21"), head, juce::Justification::centredLeft);
            const auto big = fonts::mono(18.f, 600);
            g.setFont(big);
            g.drawText(ms(total), head, juce::Justification::centredRight);
            if (d.samples) {
                g.setColour(dim);
                g.setFont(fonts::mono(11.5f));
                g.drawText(samplesText(total), head.withTrimmedRight(textWidth(big, ms(total)) + 10), juce::Justification::centredRight);
            }
        }
        g.setColour(dim);
        g.setFont(fonts::sans(11.5f));
        g.drawText(tr("lat_total_caption_3b90"), r.removeFromTop(18), juce::Justification::centredLeft, true);
        r.removeFromTop(6);

        // Proportional bar.
        const juce::Colour colours[4] = {accent, green, warn, themed(juce::Colour(0xff6b7380))};
        const double parts[4] = {d.chain, d.driver, d.buffer, output};
        {
            auto bar = r.removeFromTop(6).toFloat();
            g.setColour(themed(juce::Colour(0xff0f1114)));
            g.fillRoundedRectangle(bar, 3.f);
            float x = bar.getX();
            for (int i = 0; i < 4 && total > 0; ++i) {
                const float w = bar.getWidth() * float(parts[i] / total);
                if (w < 0.5f) continue;
                g.setColour(colours[i]);
                g.fillRect(juce::Rectangle<float>(x, bar.getY(), std::max(1.f, w - 1.f), bar.getHeight()));
                x += w;
            }
        }
        r.removeFromTop(10);

        auto row = [&](int i, const String& name, const String& caption, double frames) {
            auto line = r.removeFromTop(40);
            auto top = line.removeFromTop(20);
            g.setColour(colours[i]);
            g.fillEllipse(float(top.getX()), float(top.getCentreY()) - 4.f, 8.f, 8.f);
            top.removeFromLeft(16);
            g.setColour(txt);
            g.setFont(fonts::sans(13.f, 500));
            g.drawText(name, top, juce::Justification::centredLeft);
            g.setFont(fonts::mono(13.f, 600));
            g.drawText(ms(frames), top.removeFromRight(72), juce::Justification::centredRight);
            if (d.samples) {
                g.setColour(dim);
                g.setFont(fonts::mono(11.5f));
                g.drawText(samplesText(frames), top.removeFromRight(92), juce::Justification::centredRight);
            }
            g.setColour(dim);
            g.setFont(fonts::sans(11.5f));
            g.drawText(caption, line.withTrimmedLeft(16), juce::Justification::topLeft, true);
        };
        auto sub = [&](const String& name, double frames) {
            auto line = r.removeFromTop(18).withTrimmedLeft(16);
            auto right = line.removeFromRight(72 + (d.samples ? 92 : 0));
            g.setColour(soft);
            g.setFont(fonts::sans(12.f));
            g.drawText(name, line, juce::Justification::centredLeft, true);
            g.setFont(fonts::mono(12.f));
            g.drawText(ms(frames), right.removeFromRight(72), juce::Justification::centredRight);
            if (d.samples) {
                g.setColour(dim);
                g.drawText(samplesText(frames), right, juce::Justification::centredRight);
            }
        };

        row(0, tr("chain_b5a2"), d.bypass ? tr("lat_bypass_8c04") : tr("lat_chain_caption_52d7"), d.chain);
        if (d.plugins.empty()) {
            auto line = r.removeFromTop(18).withTrimmedLeft(16);
            g.setColour(dim);
            g.setFont(fonts::sans(12.f));
            g.drawText(tr("lat_chain_none_1e6f"), line, juce::Justification::centredLeft, true);
        } else {
            const size_t shown = std::min<size_t>(d.plugins.size(), kMaxPlugins);
            for (size_t i = 0; i < shown; ++i) sub(d.plugins[i].name, d.plugins[i].frames);
            if (d.plugins.size() > shown) {
                auto line = r.removeFromTop(18).withTrimmedLeft(16);
                g.setColour(dim);
                g.setFont(fonts::sans(12.f));
                g.drawText("+" + String(int(d.plugins.size() - shown)) + tr("lat_more_plugins_90c5"), line, juce::Justification::centredLeft);
            }
        }
        r.removeFromTop(8);
        row(1, tr("lat_driver_6d12"), tr("lat_driver_caption_f3a8"), d.driver);
        row(2, tr("lat_buffer_2c47"), tr("lat_buffer_caption_a915"), d.buffer);
        row(3, tr("output_c3c5"), d.info.bluetooth ? tr("bluetooth_codec_estimate_varies_2da0") : tr("lat_output_caption_04be"), output);
        r.removeFromTop(2);
        sub(tr("safety_offset_57b0"), d.info.safetyOffset);
        sub(tr("device_276e"), d.info.latency);
        sub(tr("stream_fcea"), d.info.streamLatency);

        r.removeFromTop(8);
        g.setColour(themed(juce::Colour(0xff2e333b)));
        g.fillRect(r.removeFromTop(1));
        r.removeFromTop(8);
        auto foot = r.removeFromTop(20);
        g.setColour(d.late > 0 ? dangerText : soft);
        g.setFont(fonts::sans(12.f));
        g.drawText(tr("dropouts_313a") + ": " + String(d.late), foot, juce::Justification::centredLeft);
        g.setColour(dim);
        g.drawText(fmtRate(d.rate) + u8(" · ") + String(d.info.bufferFrames) + tr("samples_fce1"), foot, juce::Justification::centredRight);
    }

private:
    static constexpr int kWidth = 380, kMaxPlugins = 6;
    Data data;
};

// A transparent area that reports the pointer resting on it (after a short delay) and leaving it.
class HoverArea : public juce::Component, private juce::Timer {
public:
    std::function<void()> onHover, onLeave, onClick;
    void mouseEnter(const juce::MouseEvent&) override { startTimer(180); }
    void mouseExit(const juce::MouseEvent&) override { stopTimer(); if (onLeave) onLeave(); }
    void mouseDown(const juce::MouseEvent&) override { stopTimer(); if (onClick) onClick(); }
private:
    void timerCallback() override { stopTimer(); if (onHover) onHover(); }
};

class Header : public juce::Component {
public:
    explicit Header(app::Core& c) : core(c), volume(c) {
        addAndMakeVisible(volume);
        for (auto* b : {&bypass, &settings, &deviceHit}) addAndMakeVisible(*b);
        deviceHit.setAlpha(0.f);   // the device name and chevron are painted by the header
        deviceHit.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        deviceHit.onClick = [this] { deviceMenu(); };
        makeIconButton(settings, icons::sliders);
        bypass.onClick = [this] { core.setBypass(!core.bypass()); };
        bypass.setClickingTogglesState(false);
        addAndMakeVisible(cutsHit);
        cutsHit.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        cutsHit.onClick = [this] { core.resetCounters(); };
        cutsHit.setAlpha(0.f);
        addAndMakeVisible(totalHit);
        totalHit.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        // Hovering the total shows its breakdown; a click keeps it open until the next click anywhere else.
        totalHit.onHover = [this] { showCard(); };
        totalHit.onLeave = [this] { if (!cardPinned) hideCard(); };
        totalHit.onClick = [this] {
            cardPinned = !cardPinned;
            if (cardPinned) { showCard(); juce::Desktop::getInstance().addGlobalMouseListener(&clickAway); }
            else unpinCard();
            repaint();
        };
        clickAway.onDown = [this](const juce::MouseEvent& e) {
            if (!cardPinned || e.eventComponent == &totalHit) return;
            if (card && (e.eventComponent == card.get() || card->isParentOf(e.eventComponent))) return;
            juce::MessageManager::callAsync([safe = juce::Component::SafePointer<Header>(this)] { if (safe) { safe->unpinCard(); safe->repaint(); } });
        };
        addAndMakeVisible(outputHit);
        outputHit.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        outputHit.setAlpha(0.f);
        outputHit.onClick = [this] {
            auto box = std::make_unique<OutputLatencyInfo>(info, prefs.samples);
            juce::CallOutBox::launchAsynchronously(std::move(box), outputHit.getScreenBounds(), nullptr);
        };
        bypass.setButtonText("BYPASS");
        bypass.setAlpha(0.f);   // the face is painted by the header; the button only takes the clicks
    }
    ~Header() override { unpinCard(); }
    std::function<void()> onSettings;

    void update() {
        volume.wake();
        prefs = core.uiPrefs();
        info = core.deviceInfo();
        rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        device = core.statusLine();
        running = core.running();
        detail = running ? fmtRate(rate) + u8(" · ") + String(info.bufferFrames) + tr("samples_fce1") : String();
        chainSamples = core.totalLatencySamples();
        driverSamples = core.driverAddedFrames();
        bufferSamples = running ? info.bufferFrames : 0;
        outputSamples = running ? info.safetyOffset + info.latency + info.streamLatency : 0;
        late = core.engine().health().late.load();
        bypassOn = core.bypass();
        settings.setTooltip(tr("settings_257f"));
        outputHit.setTooltip(tr("latency_the_audio_output_declare_4f4a"));
        cutsHit.setTooltip(tr("dropouts_times_audio_reached_the_56a6"));
        bypass.setTooltip(tr("audio_passes_without_plug_ins_0eec"));
        deviceHit.setTooltip(tr("audio_output_and_sample_rate_111a"));
        preferred = core.preferredDevice();
        onFallback = running && !core.activeDevice().startsWith(preferred) && preferred.isNotEmpty();
        if (onFallback) detail = shortName(preferred) + tr("isn_t_there_playing_here_b627");
        resized();
        if (card) card->set(cardData());
        repaint();
    }

    void paint(Graphics& g) override {
        g.fillAll(bar);
        g.setColour(edge);
        g.fillRect(0, getHeight() - 1, getWidth(), 1);
        // Device status.
        const auto dot = statusArea.withSizeKeepingCentre(8, 8).withX(statusArea.getX()).toFloat();
        const juce::Colour dc = running ? green : core.engine().state() == engine::State::NoDevice ? fainter : warn;
        if (running) { g.setColour(green.withAlpha(0.35f)); g.fillEllipse(dot.expanded(3.f)); }
        g.setColour(dc);
        g.fillEllipse(dot);
        auto t = statusArea.withTrimmedLeft(20);
        g.setColour(text);
        g.setFont(fonts::sans(14.f, 600));
        auto nameRow = t.withHeight(t.getHeight() / 2 + (detail.isEmpty() ? t.getHeight() / 2 : 0)).withTrimmedTop(detail.isEmpty() ? 0 : 6);
        const int nw = std::min(nameRow.getWidth() - 18, textWidth(fonts::sans(14.f, 600), device));
        g.drawText(device, nameRow.withWidth(nw), detail.isEmpty() ? juce::Justification::centredLeft : juce::Justification::bottomLeft, true);
        icon(g, icons::chevron, juce::Rectangle<float>(float(nameRow.getX() + nw + 4), float(detail.isEmpty() ? nameRow.getCentreY() - 6 : nameRow.getBottom() - 13), 12.f, 12.f), muted, 2.f);
        if (detail.isNotEmpty()) {
            g.setColour(onFallback ? warn : muted);
            g.setFont(onFallback ? fonts::sans(12.f) : fonts::mono(12.f));
            g.drawText(detail, t.withTrimmedTop(t.getHeight() / 2 + 2), juce::Justification::topLeft, true);
        }

        const double total = core.totalFrames();
        {
            int x = statsArea.getX();
            auto stat = [&](const String& cap, const String& v, const String& unit, juce::Colour c, bool big) {
                const int w = big ? 96 : 72;
                drawLabel(g, cap, {x, statsArea.getY(), w, 14});
                auto vr = juce::Rectangle<int>(x, statsArea.getY() + 16, w, 26);
                g.setColour(c);
                g.setFont(fonts::mono(big ? 22.f : 15.f, 600));
                g.drawText(v, vr, juce::Justification::bottomLeft);
                if (unit.isNotEmpty()) {
                    const int vw = textWidth(fonts::mono(big ? 22.f : 15.f, 600), v);
                    g.setColour(muted);
                    g.setFont(fonts::mono(big ? 12.f : 11.f));
                    g.drawText(unit, vr.withTrimmedLeft(vw + 4).withTrimmedBottom(big ? 2 : 1), juce::Justification::bottomLeft);
                }
                x += w + 22;
            };
            auto msOnly = [&](double s) { return fmtMs(s, rate).upToLastOccurrenceOf(" ", false, false); };
            if (fullStats) {
                stat(tr("chain_b5a2"), msOnly(chainSamples), "ms", text, false);
                stat("Driver", msOnly(driverSamples), "ms", text, false);
                stat("Buffer", msOnly(bufferSamples), "ms", text, false);
                stat(tr("output_c3c5"), msOnly(outputSamples), "ms", text, false);
                {   // dotted underline: this figure opens its breakdown
                    const int vw = textWidth(fonts::mono(15.f, 600), msOnly(outputSamples));
                    const int ux = x - 72 - 22, uy = statsArea.getY() + 43;
                    g.setColour(muted);
                    for (int dx = 0; dx < vw; dx += 3) g.fillRect(ux + dx, uy, 1, 1);
                }
            }
            stat("Total", msOnly(total), "ms", text, true);
            {   // dotted underline: hovering the total opens its breakdown
                const String v = msOnly(total);
                const int vw = textWidth(fonts::mono(22.f, 600), v) + 4 + textWidth(fonts::mono(12.f), "ms");
                const int uy = statsArea.getY() + 45;
                if (cardPinned) {
                    g.setColour(accent);
                    g.fillRect(totalHit.getX(), uy, vw, 1);
                } else {
                    g.setColour(muted);
                    for (int dx = 0; dx < vw; dx += 3) g.fillRect(totalHit.getX() + dx, uy, 1, 1);
                }
            }
            stat(tr("dropouts_313a"), String(late), {}, late > 0 ? dangerText : text, false);
        }

        // Bypass button face (drawn here so the dot and the amber "on" state match the design).
        auto b = bypass.getBounds().toFloat().reduced(0.5f);
        g.setColour(bypassOn ? warnBg : themed(juce::Colour(0xff15181c)));
        g.fillRoundedRectangle(b, 9.f);
        g.setColour(bypassOn ? warn : themed(juce::Colour(0xff2e333b)));
        g.drawRoundedRectangle(b, 9.f, 1.f);
        const float dx = b.getX() + 16.f;
        g.setColour(bypassOn ? warn : themed(juce::Colour(0xff3a3f47)));
        g.fillEllipse(dx, b.getCentreY() - 4.f, 8.f, 8.f);
        g.setColour(bypassOn ? warn : themed(juce::Colour(0xffc9ced5)));
        g.setFont(fonts::sans(13.f, 600).withExtraKerningFactor(0.06f));
        g.drawText("BYPASS", juce::Rectangle<float>(dx + 16.f, b.getY(), b.getRight() - dx - 28.f, b.getHeight()), juce::Justification::centredLeft);
    }

    void resized() override {
        auto r = getLocalBounds().reduced(20, 0);
        statusArea = r.removeFromLeft(260).withSizeKeepingCentre(260, 40);
        deviceHit.setBounds(statusArea);
        settings.setBounds(r.removeFromRight(32).withSizeKeepingCentre(32, 32));
        r.removeFromRight(28);
        bypass.setBounds(r.removeFromRight(118).withSizeKeepingCentre(118, 44));
        r.removeFromRight(28);
        // The total is always shown, and its hover card has the rest. The individual figures join it only when the
        // volume still fits beside them.
        constexpr int kSmall = 72, kBig = 96, kGap = 22, kVolumeMin = 160, kVolumeGaps = 56;
        const int fullW = 4 * (kSmall + kGap) + (kBig + kGap) + kSmall, compactW = (kBig + kGap) + kSmall;
        fullStats = prefs.latencyBreakdown && r.getWidth() - fullW - kVolumeGaps >= kVolumeMin;
        const int w = fullStats ? fullW : compactW;
        statsArea = r.removeFromRight(w).withSizeKeepingCentre(w, 44);
        const int totalX = statsArea.getX() + (fullStats ? 4 * (kSmall + kGap) : 0);
        totalHit.setBounds(totalX, statsArea.getY(), kBig, 44);
        cutsHit.setBounds(statsArea.getRight() - kSmall, statsArea.getY(), kSmall, 44);
        outputHit.setVisible(fullStats);
        outputHit.setBounds(statsArea.getX() + 3 * (kSmall + kGap), statsArea.getY(), kSmall, 44);
        // Master volume in the space left between the device and the figures.
        r.removeFromLeft(28);
        r.removeFromRight(28);
        const int vw = juce::jlimit(0, 300, r.getWidth());
        volume.setVisible(vw >= kVolumeMin);
        volume.setBounds(r.removeFromLeft(vw).withSizeKeepingCentre(vw, 46));
    }

    LatencyDetail::Data cardData() const {
        LatencyDetail::Data d;
        d.rate = rate;
        d.chain = chainSamples;
        d.driver = driverSamples;
        d.buffer = bufferSamples;
        d.info = info;
        d.samples = prefs.samples;
        d.bypass = bypassOn;
        d.running = running;
        d.late = late;
        std::vector<LatencyDetail::Plugin> plugins;
        for (const auto& sv : core.slots())
            if (sv.active && sv.latency > 0) plugins.push_back({u8(sv.name), sv.latency});
        std::sort(plugins.begin(), plugins.end(), [](const auto& a, const auto& b) { return a.frames > b.frames; });
        d.plugins = std::move(plugins);
        return d;
    }

    void showCard() {
        if (!isShowing()) return;
        if (!card) {
            card = std::make_unique<LatencyDetail>();
            card->addToDesktop(juce::ComponentPeer::windowIsTemporary | juce::ComponentPeer::windowHasDropShadow | juce::ComponentPeer::windowIgnoresKeyPresses);
        }
        card->set(cardData());
        auto anchor = totalHit.getScreenBounds();
        auto area = juce::Desktop::getInstance().getDisplays().getDisplayForPoint(anchor.getCentre())->userArea;
        int x = anchor.getRight() - card->getWidth() + 24;   // right edges line up with the figures
        int y = anchor.getBottom() + 8;
        x = juce::jlimit(area.getX() + 8, std::max(area.getX() + 8, area.getRight() - card->getWidth() - 8), x);
        y = std::min(y, area.getBottom() - card->getHeight() - 8);
        card->setTopLeftPosition(x, y);
        card->setVisible(true);
        card->toFront(false);
    }
    void hideCard() { card.reset(); }
    void unpinCard() {
        cardPinned = false;
        juce::Desktop::getInstance().removeGlobalMouseListener(&clickAway);
        if (!totalHit.isMouseOver()) hideCard();
    }
    // Any click while the card is pinned: one outside it and the total unpins it.
    struct ClickAway : juce::MouseListener {
        std::function<void(const juce::MouseEvent&)> onDown;
        void mouseDown(const juce::MouseEvent& e) override { if (onDown) onDown(e); }
    } clickAway;
    bool cardPinned = false;

    juce::TextButton settings;

    bool fullStats = false;   // chain, driver, buffer and output figures beside the total
    std::unique_ptr<LatencyDetail> card;

    app::Core& core;
    app::UiPrefs prefs;
    static constexpr int kRateBase = 1000, kBufferBase = 2000, kBufferDefault = 3000;
    void deviceMenu() {
        juce::PopupMenu m;
        m.addSectionHeader(tr("output_c3c5"));
        const auto devices = core.outputDevices();
        const String active = core.activeDevice();
        for (size_t i = 0; i < devices.size(); ++i)
            m.addItem(int(i) + 1, devices[i], true, devices[i] == active || (active.isNotEmpty() && devices[i].startsWith(active)));
        const auto rates = running ? core.sampleRates() : std::vector<double>{};
        if (!rates.empty()) {
            m.addSectionHeader(tr("sample_rate_84e5"));
            for (size_t i = 0; i < rates.size(); ++i) m.addItem(kRateBase + int(i), fmtRate(rates[i]), true, rates[i] == rate);
        }
        const auto buffers = running ? core.bufferSizes() : std::vector<uint32_t>{};
        if (!buffers.empty()) {
            m.addSectionHeader(tr("buffer_size_7b3e"));
            for (size_t i = 0; i < buffers.size(); ++i) m.addItem(kBufferBase + int(i), String(buffers[i]) + tr("samples_fce1"), true, buffers[i] == core.engineConfig().bufferFrames);
            m.addItem(kBufferDefault, tr("buffer_default_4d1a"), true, core.engineConfig().bufferFrames == 0);
        } else if (running && core.bufferSetByDevice()) {
            m.addSectionHeader(tr("buffer_size_7b3e"));
            m.addItem(-1, String(core.deviceInfo().bufferFrames) + tr("samples_fce1") + u8(" · ") + tr("buffer_set_by_device_5b21"), false, false);
        }
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&deviceHit), [this, devices, rates, buffers](int r) {
            if (r > 0 && r <= int(devices.size())) core.setOutputDevice(devices[size_t(r - 1)]);
            else if (r >= kRateBase && r - kRateBase < int(rates.size())) core.setSampleRate(rates[size_t(r - kRateBase)]);
            else if (r == kBufferDefault) core.setBuffer(0);
            else if (r >= kBufferBase && r - kBufferBase < int(buffers.size())) core.setBuffer(buffers[size_t(r - kBufferBase)]);
        });
    }
    static String shortName(String n) { return n; }

    MasterVolume volume;
    juce::TextButton bypass, cutsHit, deviceHit, outputHit;
    HoverArea totalHit;
    engine::DeviceInfo info;
    String preferred;
    bool onFallback = false;
    juce::Rectangle<int> statusArea, statsArea;
    String device, detail;
    bool running = false, bypassOn = false;
    double rate = 48000, chainSamples = 0, driverSamples = 0, bufferSamples = 0, outputSamples = 0;
    uint64_t late = 0;
};

// Saved chain ("preset") of the signal chain: selector, its state, save and revert.
class PresetBar : public juce::Component {
public:
    explicit PresetBar(app::Core& c) : core(c) {
        for (auto* b : {&chain, &save, &revert}) addAndMakeVisible(*b);
        chain.getProperties().set("chevron", true);
        chain.getProperties().set("spread", true);
        chain.getProperties().set("weight", 600);
        makeGhost(revert);
        chain.onClick = [this] { chainMenu(); };
        save.onClick = [this] {
            const String n = core.currentChain();
            if (n.isEmpty()) saveAs();
            else juce::MessageManager::callAsync([c = &core, n] { c->saveChain(n); });
        };
        revert.onClick = [this] { core.loadChain(core.currentChain()); };
    }

    void update() {
        compact = core.uiPrefs().latencyBreakdown;
        current = core.currentChain();
        modified = core.chainModified() && current.isNotEmpty();
        loading = core.chainLoadStatus();
        chain.setButtonText(current.isEmpty() ? tr("unsaved_chain_e20d") : current);
        chain.setTooltip(tr("saved_chains_the_plug_ins_849c"));
        save.setButtonText(current.isEmpty() ? tr("save_as_ac74") : tr("save_ad0f"));
        revert.setButtonText(tr("revert_cfda"));
        save.setVisible(modified || current.isEmpty());
        revert.setVisible(modified && !compact);
        resized();
        repaint();
    }

    // Width it needs, for the section to lay it out.
    int preferredWidth() const {
        int w = chainW();
        if (const int sw = stateW()) w += 10 + sw;
        if (save.isVisible()) w += 10 + buttonWidth(const_cast<juce::TextButton&>(save));
        if (revert.isVisible()) w += 8 + buttonWidth(const_cast<juce::TextButton&>(revert));
        return w;
    }

    void resized() override {
        auto row = getLocalBounds();
        chain.setBounds(row.removeFromLeft(chainW()).withSizeKeepingCentre(chainW(), 32));
        stateArea = {};
        if (const int sw = stateW()) { row.removeFromLeft(10); stateArea = row.removeFromLeft(sw).withSizeKeepingCentre(sw, 20); }
        if (save.isVisible()) { row.removeFromLeft(10); const int w = buttonWidth(save); save.setBounds(row.removeFromLeft(w).withSizeKeepingCentre(w, 32)); }
        if (revert.isVisible()) { row.removeFromLeft(8); const int w = buttonWidth(revert); revert.setBounds(row.removeFromLeft(w).withSizeKeepingCentre(w, 32)); }
    }

    void paint(Graphics& g) override {
        if (loading.isNotEmpty()) {
            g.setColour(warn);
            g.setFont(fonts::sans(12.f));
            g.drawText(loading, stateArea, juce::Justification::centredLeft, true);
        } else if (modified) {
            const auto d = stateArea.withSizeKeepingCentre(6, 6).withX(stateArea.getX()).toFloat();
            g.setColour(warn);
            g.fillEllipse(d);
            if (!compact) {
                g.setFont(fonts::sans(12.f));
                g.drawText(tr("edited_856c"), stateArea.withTrimmedLeft(12), juce::Justification::centredLeft, true);
            }
        }
    }

private:
    int chainW() const { return juce::jlimit(180, 260, buttonWidth(const_cast<juce::TextButton&>(chain)) + 10); }
    int stateW() const {
        if (loading.isNotEmpty()) return std::min(240, textWidth(fonts::sans(12.f), loading) + 4);
        if (modified) return compact ? 8 : textWidth(fonts::sans(12.f), tr("edited_856c")) + 14;
        return 0;
    }
    void chainMenu() {
        juce::PopupMenu m;
        const auto infos = core.chainInfos();
        for (size_t i = 0; i < infos.size(); ++i)
            m.addItem(int(i) + 1, infos[i].name, true, infos[i].name == current);
        if (infos.empty()) m.addItem(-10, tr("no_saved_chains_yet_2234"), false);
        m.addSeparator();
        m.addItem(1002, tr("new_empty_chain_50a7"));
        m.addItem(1000, tr("save_as_ac74"));
        if (current.isNotEmpty()) m.addItem(1001, tr("delete_e3d8") + current + tr("text_98e5"));
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&chain).withMinimumWidth(chain.getWidth()), [this, infos](int r) {
            if (r > 0 && r <= int(infos.size())) core.loadChain(infos[size_t(r - 1)].name);
            else if (r == 1000) saveAs();
            else if (r == 1002) {
                if (!modified && !core.slots().empty() && current.isNotEmpty()) { core.newChain(); return; }
                if (core.slots().empty()) { core.newChain(); return; }
                juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::QuestionIcon, tr("new_empty_chain_50a7"),
                    current.isEmpty() ? tr("the_current_chain_isn_t_cd2e")
                                      : tr("unsaved_changes_to_4102") + current + tr("will_be_lost_c8c5"),
                    tr("start_over_2c53"), tr("cancel_463a"), nullptr,
                    juce::ModalCallbackFunction::create([c = &core](int ok) { if (ok == 1) c->newChain(); }));
            }
            else if (r == 1001) {
                const String n = current;
                juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon, tr("delete_chain_f597"),
                    tr("delete_the_saved_chain_43f5") + n + tr("the_loaded_plug_ins_don_8ff8"),
                    tr("delete_3875"), tr("cancel_463a"), nullptr,
                    juce::ModalCallbackFunction::create([c = &core, n](int ok) { if (ok == 1) c->deleteChain(n); }));
            }
        });
    }
    void saveAs() {
        askText(tr("save_chain_abe3"), tr("a_name_for_this_chain_59c3"),
                {}, [c = &core](String n) { c->saveChain(n); });
    }

    app::Core& core;
    juce::TextButton chain, save, revert;
    juce::Rectangle<int> stateArea;
    String current, loading;
    bool modified = false, compact = false;
};

// ================================================================== banners

class BannerView : public juce::Component {
public:
    enum class Kind { Info, Warn, Error, Neutral };
    struct Spec {
        String key;
        Kind kind = Kind::Info;
        juce::AttributedString text;   // built with colours of `kind`
        String lead;                   // optional mono number before the text (dropouts)
        String action;
        std::function<void()> onAction;
        bool dismissible = false;
    };

    BannerView() {
        addAndMakeVisible(action);
        addAndMakeVisible(dismiss);
        makeIconButton(dismiss, icons::close, 2.f);
        dismiss.onClick = [this] { if (onDismiss) onDismiss(spec.key); };
        action.onClick = [this] { if (spec.onAction) spec.onAction(); };
    }
    std::function<void(const String&)> onDismiss;

    void set(Spec s) {
        spec = std::move(s);
        action.setVisible(spec.action.isNotEmpty());
        action.setButtonText(spec.action);
        const bool ghost = spec.kind == Kind::Info || spec.lead.isNotEmpty();
        setKind(action, ghost ? "ghost" : "");
        if (ghost) action.getProperties().set("textColour", int64_t(spec.kind == Kind::Info ? 0xff8fd8ee : 0xfff5d9a0));
        else action.getProperties().remove("textColour");
        dismiss.setVisible(spec.dismissible);
        resized();
        repaint();
    }

    static juce::Colour textColour(Kind k) {
        switch (k) {
        case Kind::Info: return themed(juce::Colour(0xffbfd9ec));
        case Kind::Warn: return themed(juce::Colour(0xfff2ddb5));
        case Kind::Error: return themed(juce::Colour(0xfff4c9c9));
        default: return soft;
        }
    }
    static juce::Colour boldColour(Kind k) {
        switch (k) {
        case Kind::Info: return themed(juce::Colour(0xffe5f2fb));
        case Kind::Warn: return themed(juce::Colour(0xfffff0d2));
        case Kind::Error: return themed(juce::Colour(0xffffe3e3));
        default: return text;
        }
    }

    void paint(Graphics& g) override {
        juce::Colour fill, border, ic;
        const char* svg = icons::info;
        switch (spec.kind) {
        case Kind::Info: fill = themed(juce::Colour(0xff0f1a24)); border = themed(juce::Colour(0xff1c3346)); ic = accent; break;
        case Kind::Warn: fill = themed(juce::Colour(0xff2a1f0e)); border = themed(juce::Colour(0xff4a3818)); ic = warn; svg = icons::alert; break;
        case Kind::Error: fill = themed(juce::Colour(0xff2a1414)); border = themed(juce::Colour(0xff4e2424)); ic = danger; svg = icons::alert; break;
        default: fill = themed(juce::Colour(0xff16181c)); border = ctlLine; ic = fainter; break;
        }
        panelBox(g, getLocalBounds(), fill, border, 9.f);
        auto r = getLocalBounds().withTrimmedLeft(14);
        if (spec.lead.isNotEmpty()) {
            g.setColour(warn);
            g.setFont(fonts::mono(15.f, 600));
            const int w = textWidth(fonts::mono(15.f, 600), spec.lead);
            g.drawText(spec.lead, r.removeFromLeft(w), juce::Justification::centredLeft);
        } else if (spec.kind == Kind::Neutral) {
            g.setColour(ic);
            g.fillEllipse(juce::Rectangle<float>(float(r.getX()), float(r.getCentreY()) - 4.f, 8.f, 8.f));
            r.removeFromLeft(8);
        } else {
            icon(g, svg, r.removeFromLeft(16).withSizeKeepingCentre(16, 16).toFloat(), ic, 2.f);
        }
        r.removeFromLeft(10);
        r.setRight(textRight);
        juce::TextLayout tl;
        auto as = spec.text;
        as.setJustification(juce::Justification::centredLeft);
        tl.createLayout(as, float(r.getWidth()));
        tl.draw(g, r.toFloat());
    }

    void resized() override {
        auto r = getLocalBounds().reduced(12, 0);
        if (dismiss.isVisible()) { dismiss.setBounds(r.removeFromRight(28).withSizeKeepingCentre(28, 28)); r.removeFromRight(4); }
        if (action.isVisible()) { const int w = buttonWidth(action); action.setBounds(r.removeFromRight(w).withSizeKeepingCentre(w, 28)); r.removeFromRight(8); }
        textRight = r.getRight();
    }

    Spec spec;

private:
    juce::TextButton action, dismiss;
    int textRight = 0;
};

juce::AttributedString rich(BannerView::Kind k, std::initializer_list<std::pair<String, bool>> parts) {
    juce::AttributedString as;
    for (auto& [t, bold] : parts) as.append(t, fonts::sans(13.f, bold ? 600 : 400), bold ? BannerView::boldColour(k) : BannerView::textColour(k));
    return as;
}

// ================================================================== signal chain: apps, their own chains, the monitor chain

// One plug-in. Full size in the monitor chain (drag handle, latency in samples and ms); compact inside an app's card.
class SlotRow : public juce::Component, private juce::Timer {
public:
    SlotRow(app::Core& c, bool isCompact) : core(c), compact(isCompact) {
        addAndMakeVisible(power);
        addAndMakeVisible(open);
        addAndMakeVisible(more);
        if (compact) { power.diameter = 26.f; open.getProperties().set("size", 13.0); }
        makeIconButton(more, "M5 12m-1.8 0a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0M12 12m-1.8 0a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0M19 12m-1.8 0a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0", 1.f, true);
        power.onClick = [this] { if (!view.failed) core.setActive(view.id, !view.active); };
        open.onClick = [this] {
            if (view.failed) core.retrySlot(view.id);
            else core.openEditor(view.id);
        };
        more.onClick = [this] { menu(); };
    }

    ~SlotRow() override { if (matchId >= 0) core.stopSlotMatch(matchId); }

    void set(const app::SlotView& s, int index, double r, const app::UiPrefs& p) {
        view = s;
        n = index;
        rate = r;
        prefs = p;
        power.setState(s.failed ? PowerButton::State::Error : s.active ? PowerButton::State::On : PowerButton::State::Off);
        power.setTooltip(tr("turn_on_or_off_0d43") + u8(s.name));
        power.setTitle(tr("turn_on_or_off_0d43") + u8(s.name));
        open.setButtonText(s.failed ? tr("retry_9e2c") : tr("open_a2df"));
        more.setTooltip(tr("more_options_eb30"));
        resized();
        repaint();
    }

    void resized() override {
        if (compact) {
            auto r = getLocalBounds().withTrimmedLeft(12).withTrimmedRight(8);
            r.removeFromLeft(14 + 10);
            power.setBounds(r.removeFromLeft(26).withSizeKeepingCentre(26, 26));
            more.setBounds(r.removeFromRight(28).withSizeKeepingCentre(28, 28));
            r.removeFromRight(6);
            const int w = buttonWidth(open);
            open.setBounds(r.removeFromRight(w).withSizeKeepingCentre(w, 28));
            r.removeFromRight(10);
            meterArea = r.removeFromRight(18).withSizeKeepingCentre(18, 24);
            r.removeFromRight(10);
            textRight = r.getRight();
            return;
        }
        auto r = getLocalBounds().withTrimmedLeft(8).withTrimmedRight(12);
        r.removeFromLeft(14 + 12 + 16 + 12);
        power.setBounds(r.removeFromLeft(30).withSizeKeepingCentre(30, 30));
        more.setBounds(r.removeFromRight(32).withSizeKeepingCentre(32, 32));
        r.removeFromRight(12);
        // A fixed slot for Open / Retry so the meters and latency line up in every row.
        auto buttonSlot = r.removeFromRight(std::max(100, buttonWidth(open)));
        const int w = buttonWidth(open);
        open.setBounds(buttonSlot.removeFromRight(w).withSizeKeepingCentre(w, 32));
        r.removeFromRight(12);
        meterArea = r.removeFromRight(22).withSizeKeepingCentre(22, 30);
        r.removeFromRight(14);
        textRight = r.getRight();
    }

    void paint(Graphics& g) override {
        if (compact) { paintCompact(g); return; }
        panelBox(g, getLocalBounds(), slot, view.failed ? themed(juce::Colour(0xff4a2626)) : slotLine, 10.f);
        auto r = getLocalBounds().withTrimmedLeft(8);
        // Drag handle: six dots.
        auto h = r.removeFromLeft(14).withSizeKeepingCentre(14, 18).toFloat();
        g.setColour(handle);
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 2; ++x) g.fillEllipse(h.getX() + 2.5f + x * 6.f, h.getY() + 2.5f + y * 5.f, 3.f, 3.f);
        r.removeFromLeft(12);
        g.setColour(themed(juce::Colour(0xff6f7681)));
        g.setFont(fonts::mono(12.f));
        g.drawText(String(n), r.removeFromLeft(16), juce::Justification::centred);
        r.removeFromLeft(12 + 30 + 12);
        paintMeters(g, 4.f, 5.f, 13.f);
        r.setRight(textRight);

        // Latency on the right.
        const bool counts = view.active && !view.failed;
        if (prefs.samples) {
            auto lr = r.removeFromRight(118);
            const String top = view.failed ? u8("—") : samplesText(view.latency);
            const String bottom = view.failed ? String() : fmtMs(view.latency, rate);
            g.setFont(fonts::mono(12.f));
            g.setColour(view.failed ? dangerText : !counts ? faint : view.latency > 0 && view.latency * 1000.0 / rate >= 3.0 ? warn : dim);
            g.drawText(top, lr.removeFromTop(lr.getHeight() / 2).withTrimmedBottom(1), juce::Justification::bottomRight);
            g.setColour(faint);
            g.drawText(bottom, lr.withTrimmedTop(1), juce::Justification::topRight);
        } else {
            String pill;
            juce::Colour fg = dim, bgc = themed(juce::Colour(0xff1f2329));
            if (view.failed) { pill = tr("error_b751"); fg = dangerText; bgc = dangerBg; }
            else if (view.latency <= 0) { pill = tr("no_latency_2806"); fg = faint; bgc = juce::Colours::transparentBlack; }
            else {
                pill = fmtMs(view.latency, rate);
                if (counts && view.latency * 1000.0 / rate >= 3.0) { fg = warn; bgc = warnBg; }
            }
            const int pw = textWidth(fonts::mono(12.f), pill) + 16;
            auto pr = r.removeFromRight(pw).withSizeKeepingCentre(pw, 22);
            g.setColour(bgc);
            g.fillRoundedRectangle(pr.toFloat(), 5.f);
            g.setColour(fg);
            g.setFont(fonts::mono(12.f));
            g.drawText(pill, pr, juce::Justification::centred);
        }
        r.removeFromRight(12);

        auto top = r.removeFromTop(r.getHeight() / 2 + 1);
        g.setColour(view.failed ? dangerText : view.active ? strong : muted);
        g.setFont(fonts::sans(14.f, 600));
        g.drawText(u8(view.name), top.withTrimmedBottom(1), juce::Justification::bottomLeft, true);
        g.setColour(muted);
        g.setFont(fonts::sans(12.f));
        g.drawText(subtitle(), r.withTrimmedTop(1), juce::Justification::topLeft, true);
    }

    // An app's plug-in: one line, name and maker side by side, latency in ms.
    void paintCompact(Graphics& g) {
        panelBox(g, getLocalBounds(), panel, view.failed ? themed(juce::Colour(0xff4a2626)) : slotLine, 8.f);
        auto r = getLocalBounds().withTrimmedLeft(12);
        g.setColour(muted);
        g.setFont(fonts::mono(12.f));
        g.drawText(String(n), r.removeFromLeft(14), juce::Justification::centred);
        r.removeFromLeft(10 + 26 + 10);
        paintMeters(g, 3.f, 4.f, 11.f);
        r.setRight(textRight);
        const bool counts = view.active && !view.failed;
        const String lat = view.failed ? u8("—") : fmtMs(view.latency, rate);
        g.setFont(fonts::mono(12.f));
        g.setColour(view.failed ? dangerText : !counts ? faint : view.latency > 0 && view.latency * 1000.0 / rate >= 3.0 ? warn : dim);
        const int lw = textWidth(fonts::mono(12.f), lat);
        g.drawText(lat, r.removeFromRight(lw), juce::Justification::centredRight);
        r.removeFromRight(10);
        const String name = u8(view.name);
        const int nw = std::min(r.getWidth(), textWidth(fonts::sans(13.f, 600), name) + 2);
        g.setColour(view.failed ? dangerText : view.active ? strong : muted);
        g.setFont(fonts::sans(13.f, 600));
        g.drawText(name, r.removeFromLeft(nw), juce::Justification::centredLeft, true);
        r.removeFromLeft(10);
        g.setColour(muted);
        g.setFont(fonts::sans(12.f));
        g.drawText(subtitle(), r, juce::Justification::centredLeft, true);
    }

    // Input L R, then output L R: two stereo pairs, `pairAt` apart, so they don't read as one L/R meter.
    void paintMeters(Graphics& g, float barW, float pitch, float pairAt) {
        for (int k = 0; k < 4; ++k) {
            const float x = float(meterArea.getX()) + (k / 2) * pairAt + (k % 2) * pitch;
            const auto b = juce::Rectangle<float>(x, float(meterArea.getY()), barW, float(meterArea.getHeight()));
            g.setColour(meterBg);
            g.fillRoundedRectangle(b, 1.f);
            const float v = meter[k];
            if (v > 0.f) {
                const float yG = 48.f / 60.f, yY = 57.f / 60.f;   // -12 dB and -3 dB
                juce::Graphics::ScopedSaveState ss(g);
                g.reduceClipRegion(b.withTop(b.getBottom() - b.getHeight() * v).toNearestInt());
                g.setColour(green);
                g.fillRect(b.withTop(b.getBottom() - b.getHeight() * yG));
                g.setColour(altered);
                g.fillRect(b.withTop(b.getBottom() - b.getHeight() * yY).withBottom(b.getBottom() - b.getHeight() * yG));
                g.setColour(danger);
                g.fillRect(b.withBottom(b.getBottom() - b.getHeight() * yY));
            }
        }
    }

    String subtitle() const {
        const String fmt = view.format == "AudioUnit" ? "AU" : u8(view.format);
        String sub = view.name != view.pluginName ? u8(view.pluginName) : u8(view.maker);
        if (view.name != view.pluginName && view.maker.size() && !u8(view.pluginName).startsWith(u8(view.maker))) sub = u8(view.maker) + " " + sub;
        if (prefs.formatMaker) sub += u8(" · ") + fmt;
        if (view.failed) return (prefs.formatMaker ? fmt + u8(" · ") : String()) + tr("couldn_t_load_audio_skips_7641");
        if (matchId == view.id) return tr("match_measuring") + String(int(std::ceil(5.f * (1.f - matchProgress)))) + " s";
        return sub;
    }

    app::SlotView view{};
    int n = 0;
    int matchId = -1, matchTicks = 0;   // the slot being measured, if any
    float matchProgress = 0.f;

    // Little in / out meters: fast attack, slow fall, like the Levels panel.
    void setPeaks(const app::Core::SlotPeaks& p) {
        auto pos = [](float lin) { return lin <= 0.f ? 0.f : juce::jlimit(0.f, 1.f, (20.f * std::log10(lin) + 60.f) / 60.f); };
        const float lin[4] = {p.inL, p.inR, p.outL, p.outR};
        for (int k = 0; k < 4; ++k) meter[k] = std::max(pos(lin[k]), meter[k] * 0.86f);
        repaint(meterArea);
    }

    // The whole row (outside its buttons) can be dragged to reorder; the section does the work. Monitor chain only.
    std::function<void(const juce::MouseEvent&, int phase)> onDrag;   // 0 down, 1 drag, 2 up
    void mouseDown(const juce::MouseEvent& e) override { if (onDrag) onDrag(e, 0); }
    void mouseDrag(const juce::MouseEvent& e) override { if (onDrag) onDrag(e, 1); }
    void mouseUp(const juce::MouseEvent& e) override { if (onDrag) onDrag(e, 2); }
    void mouseEnter(const juce::MouseEvent&) override { if (onDrag) setMouseCursor(juce::MouseCursor::DraggingHandCursor); }

private:
    void menu() {
        juce::PopupMenu m;
        m.addItem(1, tr("rename_ee2c"));
        m.addItem(5, tr("add_plug_in_after_4fa9"));
        m.addItem(6, tr("match_loudness_menu"), core.running() && matchId < 0 && view.active && !view.failed);
        m.addItem(2, tr("move_up_aff4"), n > 1);
        m.addItem(3, tr("move_down_98ff"), n < total);
        m.addSeparator();
        m.addItem(4, tr("remove_from_chain_e896"));
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&more), [this](int r) {
            const int id = view.id;
            if (r == 1) askText(tr("rename_plug_in_10e3"), u8(view.pluginName) + tr("the_name_only_changes_in_67d4"),
                                view.name == view.pluginName ? String() : u8(view.name), [c = &core, id](String a) { c->setAlias(id, a); });
            if (r == 2) core.moveSlot(id, -1);
            if (r == 3) core.moveSlot(id, +1);
            if (r == 4) juce::MessageManager::callAsync([c = &core, id] { c->removeSlot(id); });
            if (r == 5 && onAddAfter) onAddAfter(id);
            if (r == 6) startMatch(id);
        });
    }

    // Measures the plug-in's input and output loudness over 5 s of what is playing, then adds a Gain after it that
    // brings the output back to the input's level.
    void startMatch(int id) {
        matchId = id;
        matchTicks = 0;
        core.startSlotMatch(id);
        startTimerHz(10);
        repaint();
    }
    void timerCallback() override {
        const auto m = core.slotMatch(matchId);
        if (m.progress < 1.f && ++matchTicks < 200) { matchProgress = m.progress; repaint(); return; }   // 20 s without audio: give up
        stopTimer();
        const int id = std::exchange(matchId, -1);
        core.stopSlotMatch(id);
        matchProgress = 0.f;
        repaint();
        if (m.progress < 1.f) return;
        if (m.inLufs <= -150.f || m.outLufs <= -150.f) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("match_no_signal_title"), tr("match_no_signal_body"));
            return;
        }
        const float db = std::round((m.inLufs - m.outLufs) * 2.f) / 2.f;   // the Gain moves in 0.5 dB steps
        if (std::abs(db) < 0.5f) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("match_even_title"), tr("match_even_body"));
            return;
        }
        core.addGainAfter(id, db);
    }

public:
    int total = 0;
    std::function<void(int)> onAddAfter;

private:
    app::Core& core;
    bool compact;
    app::UiPrefs prefs;
    double rate = 48000;
    PowerButton power;
    juce::TextButton open, more;
    int textRight = 0;
    juce::Rectangle<int> meterArea;
    float meter[4] = {};   // in L, in R, out L, out R
};

// An app: its row (plug-ins toggle, pin, icon, name, mute, solo, volume) and, open, its own chain from top to bottom.
class AppCard : public juce::Component {
public:
    explicit AppCard(app::Core& c) : core(c) {
        for (auto* b : std::initializer_list<juce::Component*>{&chevron, &pin, &mute, &solo, &slider}) addAndMakeVisible(b);
        makeIconButton(pin, icons::star, 1.8f);
        chevron.onClick = [this] { if (onToggle) onToggle(row.key); };
        pin.onClick = [this] { core.setAppPinned(row.key, row.name, row.bundleID, !row.pinned); };
        mute.onClick = [this] { core.setAppMuted(row.key, !row.muted); };
        solo.onClick = [this] { core.setAppSoloed(row.key, !row.soloed); };
        slider.onChange = [this](float db) {
            row.gainDb = db;
            if (row.muted) core.setAppMuted(row.key, false);
            core.setAppGain(row.key, db);
            repaint(valueArea);
        };
        slider.setWantsKeyboardFocus(true);
        addChildComponent(add);
        add.getProperties().set("dashed", true);
        add.getProperties().set("icon", icons::plus);
        add.getProperties().set("iconStroke", 2.4);
        makeGhost(add);
        add.onClick = [this] {
            if (!core.canAddToApp(row.key)) {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("app_chain_limit_title"), tr("app_chain_limit_pre") + row.name + tr("app_chain_limit_post"));
                return;
            }
            if (onAdd) onAdd(row.key, row.name, -1);
        };
    }
    std::function<void(const String&)> onToggle;
    std::function<void(const String& key, const String& name, int after)> onAdd;

    void set(const app::AppRow& r, bool isOpen, bool showLevel, double rt, const app::UiPrefs& p) {
        row = r;
        open = isOpen;
        rate = rt;
        prefs = p;
        const auto views = core.appSlots(r.key);
        chevron.open = open;
        chevron.highlighted = !views.empty();
        const String count = views.empty() ? tr("none_lower") : String(int(views.size()));
        chevron.setTooltip((open ? tr("hide_plugins_of") : tr("show_plugins_of")) + r.name + " (" + count + ")");
        chevron.setTitle(chevron.getTooltip());
        pin.getProperties().set("iconFill", r.pinned);
        pin.getProperties().set("textColour", int64_t(r.pinned ? 0xffc3c8cf : 0xff7f8691));
        pin.setTooltip(r.pinned ? tr("unpin_c426") + r.name + tr("text_55d8") : tr("pin_8a3e") + r.name);
        mute.on = r.muted;
        solo.on = r.soloed;
        mute.setTooltip((r.muted ? tr("unmute_b1da") : tr("mute_2d52")) + r.name);
        solo.setTooltip((r.soloed ? tr("unsolo_app") : tr("solo_app")) + r.name);
        slider.setDb(r.muted ? app::Core::kAppMinDb : r.gainDb);
        slider.dimmed = !r.playing;
        if (!showLevel) slider.level = -1.f;
        else if (slider.level < 0.f) slider.level = 0.f;
        add.setButtonText(tr("add_plugin_to") + r.name);
        add.setVisible(open);

        const size_t n = open ? views.size() : 0;
        while (rows.size() > n) rows.pop_back();
        while (rows.size() < n) {
            rows.push_back(std::make_unique<SlotRow>(core, true));
            rows.back()->onAddAfter = [this](int id) { if (onAdd) onAdd(row.key, row.name, id); };
            addAndMakeVisible(*rows.back());
        }
        for (size_t i = 0; i < n; ++i) { rows[i]->total = int(views.size()); rows[i]->set(views[i], int(i) + 1, rate, prefs); }
        empty = open && views.empty();
        for (auto* c : std::initializer_list<juce::Component*>{&chevron, &pin, &mute, &solo, &slider}) c->repaint();
        resized();
        repaint();
    }

    void setLevel(float lin) {
        if (slider.level < 0.f) return;
        const float v = lin <= 0.f ? 0.f : juce::jlimit(0.f, 1.f, (20.f * std::log10(lin) + 60.f) / 60.f);
        slider.level = std::max(v, slider.level * 0.85f);
        slider.repaint();
    }
    void setPeaks(const std::map<int, app::Core::SlotPeaks>& peaks) {
        for (auto& r : rows)
            if (auto it = peaks.find(r->view.id); it != peaks.end()) r->setPeaks(it->second);
            else r->setPeaks({});
    }

    static constexpr int kHead = 44, kSlot = 40, kGap = 6, kAdd = 32;
    int preferredHeight() const {
        if (!open) return kHead;
        return kHead + int(rows.size()) * (kSlot + kGap) + kAdd + 10;
    }

    void resized() override {
        auto r = getLocalBounds();
        auto head = r.removeFromTop(kHead).withTrimmedLeft(6).withTrimmedRight(10);
        chevron.setBounds(head.removeFromLeft(28).withSizeKeepingCentre(28, 28));
        head.removeFromLeft(4);
        pin.setBounds(head.removeFromLeft(24).withSizeKeepingCentre(24, 24));
        head.removeFromLeft(6);
        iconArea = head.removeFromLeft(28);
        head.removeFromLeft(10);
        nameArea = head.removeFromLeft(136);
        mute.setBounds(head.removeFromLeft(24).withSizeKeepingCentre(24, 24));
        head.removeFromLeft(4);
        solo.setBounds(head.removeFromLeft(24).withSizeKeepingCentre(24, 24));
        head.removeFromLeft(12);
        valueArea = head.removeFromRight(64);
        head.removeFromRight(6);
        slider.setBounds(head.withSizeKeepingCentre(head.getWidth(), 28));

        auto body = r.withTrimmedLeft(50).withTrimmedRight(10);
        for (auto& row : rows) { row->setBounds(body.removeFromTop(kSlot)); body.removeFromTop(kGap); }
        const int w = buttonWidth(add) + 4;
        add.setBounds(body.removeFromTop(kAdd).withWidth(w));
    }

    void paint(Graphics& g) override {
        panelBox(g, getLocalBounds(), slot, open ? ctlLine : slotLine, 10.f);
        {
            juce::Graphics::ScopedSaveState s(g);
            if (!row.playing) g.setOpacity(0.7f);
            drawAppIcon(g, row.bundleID, row.name, iconArea.withSizeKeepingCentre(28, 28).toFloat());
        }
        g.setColour(row.playing ? text : muted);
        g.setFont(fonts::sans(14.f, 500));
        g.drawText(row.name, nameArea, juce::Justification::centredLeft, true);
        g.setColour(row.muted ? dangerText : soft);
        g.setFont(fonts::mono(12.f));
        g.drawText(fmtGain(slider.getDb(), row.muted), valueArea, juce::Justification::centredRight);
        if (open) {
            // The rail the audio runs down, from the row to the last plug-in.
            g.setColour(ctlLine);
            g.fillRoundedRectangle(19.f, float(kHead), 2.f, float(getHeight() - kHead - 18), 1.f);
        }
    }

    app::AppRow row;

private:
    app::Core& core;
    app::UiPrefs prefs;
    bool open = false, empty = false;
    double rate = 48000;
    ChevronToggle chevron;
    juce::TextButton pin, add;
    LetterToggle mute{"M", dangerText, dangerBg}, solo{"S", pal::altered, onAltered};
    GainSlider slider;
    std::vector<std::unique_ptr<SlotRow>> rows;
    juce::Rectangle<int> iconArea, nameArea, valueArea;
};

// The whole path, top to bottom: the apps (each one opens on its own chain), then the monitor chain, then the output.
class SignalSection : public juce::Component, private juce::Timer {
public:
    explicit SignalSection(app::Core& c) : core(c), content(*this), preset(c) {
        addAndMakeVisible(view);
        view.setViewedComponent(&content, false);
        view.setScrollBarsShown(true, false);
        view.setScrollBarThickness(8);
        for (auto* b : std::initializer_list<juce::Component*>{&pinApp, &how, &preset, &add, &chainMore}) content.addAndMakeVisible(b);
        makeIconButton(chainMore, "M5 12m-1.8 0a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0M12 12m-1.8 0a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0M19 12m-1.8 0a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0", 1.f, true);
        chainMore.onClick = [this] {
            juce::PopupMenu m;
            m.addItem(1, tr("match_chain_menu"), core.running() && !matching && !rows.empty());
            m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&chainMore), [this](int r) { if (r == 1) startMatch(); });
        };
        pinApp.getProperties().set("icon", icons::star);
        pinApp.getProperties().set("chevron", true);
        pinApp.onClick = [this] { pinMenu(); };
        makeGhost(how);
        how.getProperties().set("textColour", int64_t(0xff8fd8ee));
        how.getProperties().set("size", 12.0);
        how.onClick = [this] { routingHelp(outsideNames.joinIntoString(", ")); };
        makePrimary(add);
        add.getProperties().set("icon", icons::plus);
        add.getProperties().set("iconStroke", 2.4);
        add.onClick = [this] { if (onAdd) onAdd(-1, {}, {}); };
        content.addChildComponent(emptyAdd);
        content.addChildComponent(emptyLoad);
        makePrimary(emptyAdd);
        emptyAdd.getProperties().set("icon", icons::plus);
        emptyAdd.getProperties().set("iconStroke", 2.4);
        emptyAdd.onClick = [this] { if (onAdd) onAdd(-1, {}, {}); };
        emptyLoad.onClick = [this] {
            juce::PopupMenu m;
            auto infos = core.chainInfos();
            for (size_t i = 0; i < infos.size(); ++i) m.addItem(int(i) + 1, infos[i].name);
            if (infos.empty()) m.addItem(-1, tr("no_saved_chains_yet_2234"), false);
            m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&emptyLoad), [this, infos](int r) { if (r > 0) core.loadChain(infos[size_t(r - 1)].name); });
        };
        startTimerHz(30);
    }
    ~SignalSection() override { view.setViewedComponent(nullptr, false); }

    // The meters tick only while the section shows; refresh() (window shown, or a change) starts them again.
    void wake() { if (!isTimerRunning()) startTimerHz(30); }

    // A plug-in goes after slot `after` (-1 at the end) of the monitor chain, or of the app `appKey`.
    std::function<void(int after, const String& appKey, const String& appName)> onAdd;

    void update() {
        prefs = core.uiPrefs();
        const auto info = core.deviceInfo();
        rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        cfg = core.engineConfig();
        device = deviceShort(core);
        safety = core.engine().driverSafety();
        cycle = core.engine().driverCycleFrames();
        const int64_t m = core.engine().health().minMargin.load();
        margin = m == INT64_MAX ? 0 : m;
        pinApp.setButtonText(tr("pin_app_50fe"));
        add.setButtonText(tr("add_plug_in_a669"));
        emptyAdd.setButtonText(tr("add_plug_in_a669"));
        emptyLoad.setButtonText(tr("load_chain_d14f"));
        preset.update();

        // Apps. Cards are reused so a slider being dragged keeps its mouse.
        const auto appRows = core.appRows();
        while (cards.size() > appRows.size()) cards.pop_back();
        while (cards.size() < appRows.size()) {
            cards.push_back(std::make_unique<AppCard>(core));
            cards.back()->onToggle = [this](const String& key) { if (!openApps.erase(key)) openApps.insert(key); update(); };
            cards.back()->onAdd = [this](const String& key, const String& name, int after) { openApps.insert(key); if (onAdd) onAdd(after, key, name); };
            content.addAndMakeVisible(*cards.back());
        }
        for (size_t i = 0; i < appRows.size(); ++i) cards[i]->set(appRows[i], openApps.count(appRows[i].key) > 0, prefs.appLevel, rate, prefs);
        outsideNames.clear();
        if (prefs.outsideRows)
            for (auto& a : core.outsideApps()) outsideNames.add(u8(a.name));
        how.setButtonText(outsideNames.size() == 1 ? tr("how_to_route_it_df6b") : tr("how_to_route_them"));
        how.setVisible(!outsideNames.isEmpty());

        // Monitor chain.
        const auto s = core.slots();
        while (rows.size() > s.size()) rows.pop_back();
        while (rows.size() < s.size()) {
            rows.push_back(std::make_unique<SlotRow>(core, false));
            rows.back()->onAddAfter = [this](int id) { if (onAdd) onAdd(id, {}, {}); };
            rows.back()->onDrag = [this, row = rows.back().get()](const juce::MouseEvent& e, int phase) { dragRow(row, e.getEventRelativeTo(&content), phase); };
            content.addAndMakeVisible(*rows.back());
        }
        for (size_t i = 0; i < s.size(); ++i) { rows[i]->total = int(s.size()); rows[i]->set(s[i], int(i) + 1, rate, prefs); }
        emptyAdd.setVisible(s.empty());
        emptyLoad.setVisible(s.empty());
        resized();
        repaint();
    }

    void resized() override {
        if (dragIndex >= 0 && moved) return;   // a layout pass would snap the dragged row back
        view.setBounds(getLocalBounds().reduced(1).withTrimmedTop(9).withTrimmedBottom(9));
        const int w = view.getWidth() - 2 * kPadX;
        if (layout(w + 2 * kPadX) > view.getHeight()) layout(w + 2 * kPadX - view.getScrollBarThickness());
    }

    void paint(Graphics& g) override { panelBox(g, getLocalBounds()); }

private:
    static constexpr int kPadX = 11, kGap = 4, kHeadH = 40, kSlotH = 48, kNodeH = 38;

    class Content : public juce::Component {
    public:
        explicit Content(SignalSection& s) : owner(s) {}
        void paint(Graphics& g) override { owner.paintContent(g); }
        SignalSection& owner;
    };

    // Lays everything out at a width; returns the height it needs.
    int layout(int width) {
        auto r = juce::Rectangle<int>(kPadX, 0, width - 2 * kPadX, 100000);
        // APPS: title, pin, and the apps that play outside the chain.
        auto head = r.removeFromTop(kHeadH);
        appsTitle = head.removeFromLeft(textWidth(fonts::sans(13.f, 600).withExtraKerningFactor(0.08f), tr("apps_0ff1").toUpperCase()) + 4);
        head.removeFromLeft(12);
        // Pin sits at the right edge, in line with the monitor chain's Add plug-in.
        const int pw = buttonWidth(pinApp);
        pinApp.setBounds(head.removeFromRight(pw).withSizeKeepingCentre(pw, 32));
        head.removeFromRight(12);
        if (how.isVisible()) {
            const int hw = buttonWidth(how);
            how.setBounds(head.removeFromRight(hw).withSizeKeepingCentre(hw, 28));
            head.removeFromRight(2);
        }
        outsideArea = head;
        r.removeFromTop(kGap);
        for (auto& c : cards) { c->setBounds(r.removeFromTop(c->preferredHeight())); r.removeFromTop(kGap); }
        noAppsArea = cards.empty() ? r.removeFromTop(36) : juce::Rectangle<int>();
        if (cards.empty()) r.removeFromTop(kGap);

        // MONITOR CHAIN: title, saved chain, add.
        auto mh = r.removeFromTop(kHeadH);
        const int aw = buttonWidth(add);
        add.setBounds(mh.removeFromRight(aw).withSizeKeepingCentre(aw, 32));
        mh.removeFromRight(12);
        chainMore.setBounds(mh.removeFromRight(32).withSizeKeepingCentre(32, 32));
        mh.removeFromRight(8);
        const int prw = std::min(preset.preferredWidth(), std::max(0, mh.getWidth() - 200));
        preset.setBounds(mh.removeFromRight(prw).withSizeKeepingCentre(prw, 34));
        monitorTitle = mh;
        r.removeFromTop(kGap);

        emptyArea = {};
        if (rows.empty()) {
            emptyArea = r.removeFromTop(96);
            r.removeFromTop(kGap);
            auto e = emptyArea.reduced(24, 0);
            const int lw = buttonWidth(emptyLoad), ew = buttonWidth(emptyAdd);
            emptyLoad.setBounds(e.removeFromRight(lw).withSizeKeepingCentre(lw, 32));
            e.removeFromRight(10);
            emptyAdd.setBounds(e.removeFromRight(ew).withSizeKeepingCentre(ew, 32));
            emptyTextRight = e.getRight() - 20;
        }
        firstY = r.getY();
        for (auto& row : rows) { row->setBounds(r.removeFromTop(kSlotH)); r.removeFromTop(kGap); }
        outputArea = r.removeFromTop(kNodeH);
        healthArea = prefs.driverHealth ? r.removeFromTop(30).withTrimmedTop(4) : juce::Rectangle<int>();
        const int h = (healthArea.isEmpty() ? outputArea : healthArea).getBottom() + 2;
        content.setSize(width, h);
        return h;
    }

    void paintContent(Graphics& g) {
        drawLabel(g, tr("apps_0ff1"), appsTitle, text, juce::Justification::centredLeft, 13.f);
        if (!outsideNames.isEmpty()) {
            const String note = outsideNames.joinIntoString(", ") + (outsideNames.size() == 1 ? tr("doesnt_go_through_note") : tr("dont_go_through_note"));
            g.setColour(muted);
            g.setFont(fonts::sans(12.f));
            g.drawText(note, outsideArea, juce::Justification::centredRight, true);
        }
        if (!noAppsArea.isEmpty()) {
            g.setColour(faint);
            g.setFont(fonts::sans(13.f));
            g.drawText(tr("no_app_is_playing_through_be7b"), noAppsArea.withTrimmedLeft(6), juce::Justification::centredLeft, true);
        }
        drawLabel(g, tr("monitor_chain"), monitorTitle.withTrimmedLeft(2), text, juce::Justification::centredLeft, 13.f);
        if (matching) {
            g.setColour(muted);
            g.setFont(fonts::sans(12.f));
            g.drawText(tr("match_measuring") + String(int(std::ceil(5.f * (1.f - matchProgress)))) + " s",
                       monitorTitle.withTrimmedLeft(textWidth(fonts::sans(13.f, 600).withExtraKerningFactor(0.08f), tr("monitor_chain").toUpperCase()) + 20),
                       juce::Justification::centredLeft, true);
        }

        if (!emptyArea.isEmpty()) {
            dashedBox(g, emptyArea.toFloat(), ctlLine, 12.f);
            auto e = emptyArea.reduced(24, 0);
            auto ic = e.removeFromLeft(48).withSizeKeepingCentre(48, 48);
            g.setColour(control);
            g.fillRoundedRectangle(ic.toFloat(), 12.f);
            icon(g, icons::layers, ic.toFloat().withSizeKeepingCentre(22.f, 22.f), accent, 2.f);
            e.removeFromLeft(20);
            e.setRight(emptyTextRight);
            const String body = tr("add_an_audio_unit_or_394d");
            const int bodyH = wrappedHeight(body, e.getWidth(), fonts::sans(13.f));
            auto block = e.withSizeKeepingCentre(e.getWidth(), 22 + 4 + bodyH);
            g.setColour(text);
            g.setFont(fonts::sans(15.f, 600));
            g.drawText(tr("the_chain_is_empty_75ce"), block.removeFromTop(22), juce::Justification::centredLeft, true);
            block.removeFromTop(4);
            wrapped(g, body, block, fonts::sans(13.f), muted);
        }

        dashedBox(g, outputArea.toFloat(), ctlLine, 10.f);
        auto out = outputArea.reduced(16, 0);
        drawLabel(g, tr("output_c3c5"), out.removeFromLeft(62));
        out.removeFromLeft(12);
        g.setColour(text);
        g.setFont(fonts::sans(13.f));
        g.drawText(device + u8(" · ") + pairName(cfg.mainOut), out, juce::Justification::centredLeft, true);

        if (!healthArea.isEmpty()) {
            g.setColour(panelLine);
            g.fillRect(healthArea.getX(), healthArea.getY(), healthArea.getWidth(), 1);
            g.setColour(faint);
            g.setFont(fonts::mono(11.f));
            const String parts[] = {tr("minimum_margin_1947") + String(margin) + tr("samples_fce1"),
                                    tr("driver_safety_ae10") + String(safety), tr("driver_cycle_acfd") + String(cycle),
                                    tr("read_c7ac") + String(cfg.readDelay)};
            int x = healthArea.getX();
            for (auto& p : parts) {
                const int w = textWidth(fonts::mono(11.f), p);
                g.drawText(p, x, healthArea.getY() + 8, w + 2, 16, juce::Justification::centredLeft);
                x += w + 18;
            }
        }
        if (dragIndex >= 0 && moved) {
            g.setColour(accent);
            const int y = firstY + dropIndex * (kSlotH + kGap) - kGap / 2 - 1;
            g.fillRoundedRectangle(float(kPadX), float(y) - 1.f, float(content.getWidth() - 2 * kPadX), 2.f, 1.f);
        }
    }

    void timerCallback() override {
        if (matching) pollMatch();
        if (!isShowing() && !previewMeters) { if (!matching) stopTimer(); return; }
        const auto peaks = core.takeSlotPeaks();
        for (auto& row : rows)
            if (auto it = peaks.find(row->view.id); it != peaks.end()) row->setPeaks(it->second);
            else row->setPeaks({});
        const auto appPeaks = core.takeAppPeaks();
        for (auto& c : cards) {
            c->setPeaks(peaks);
            c->setLevel(appPeaks.count(c->row.key) ? appPeaks.at(c->row.key) : 0.f);
        }
    }

    // Measures the whole monitor chain over 5 s of what is playing, then adds a Gain at its end that brings the output
    // back to the input's level.
    void startMatch() {
        matching = true;
        wake();
        matchTicks = 0;
        matchProgress = 0.f;
        core.startChainMatch();
        repaint(monitorTitle);
    }
    void pollMatch() {
        const auto m = core.chainMatch();
        if (m.progress < 1.f && ++matchTicks < 600) {   // 20 s without audio: give up
            matchProgress = m.progress;
            repaint(monitorTitle);
            return;
        }
        matching = false;
        core.stopChainMatch();
        repaint(monitorTitle);
        if (m.progress < 1.f) return;
        if (m.inLufs <= -150.f || m.outLufs <= -150.f) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("match_no_signal_title"), tr("match_no_signal_chain_body"));
            return;
        }
        const float db = std::round((m.inLufs - m.outLufs) * 2.f) / 2.f;   // the Gain moves in 0.5 dB steps
        if (std::abs(db) < 0.5f) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("match_even_title"), tr("match_even_chain_body"));
            return;
        }
        core.addGainAfter(-1, db);
    }

public:
    bool previewMeters = false;
    void tick() { timerCallback(); }
    void openApp(const String& key) { openApps.insert(key); update(); }

private:
    // Reorder the monitor chain: the dragged row follows the mouse and a line shows where it will land.
    void dragRow(SlotRow* row, const juce::MouseEvent& e, int phase) {
        const int pitch = kSlotH + kGap;
        if (phase == 0) {
            dragIndex = -1;
            for (size_t i = 0; i < rows.size(); ++i) if (rows[i].get() == row) dragIndex = int(i);
            dropIndex = dragIndex;
            grabOffset = e.y - row->getY();
            moved = false;
            return;
        }
        if (dragIndex < 0) return;
        if (phase == 1) {
            if (!moved && e.getDistanceFromDragStart() < 4) return;
            moved = true;
            row->toFront(false);
            row->setTopLeftPosition(row->getX(), juce::jlimit(firstY - 10, firstY + (int(rows.size()) - 1) * pitch + 10, e.y - grabOffset));
            dropIndex = juce::jlimit(0, int(rows.size()), (e.y - firstY + pitch / 2) / pitch);
            content.repaint();
            return;
        }
        const int from = dragIndex, to = dropIndex;
        dragIndex = dropIndex = -1;
        if (moved && to != from && to != from + 1) {
            const int id = row->view.id;
            const int target = to > from ? to - 1 : to;
            for (int k = 0; k < std::abs(target - from); ++k) core.moveSlot(id, target > from ? 1 : -1);
        }
        resized();
        content.repaint();
    }

    void pinMenu() {
        juce::PopupMenu m;
        auto open = platform::regularApps();
        std::set<String> listed;
        for (auto& r : core.appRows()) if (r.pinned) listed.insert(r.name);
        int id = 1;
        std::vector<platform::NamedApp> items;
        for (auto& a : open) {
            if (listed.count(u8(a.name))) continue;
            items.push_back(a);
            auto img = appIcon(u8(a.bundleID), u8(a.name));
            m.addItem(juce::PopupMenu::Item(u8(a.name)).setID(id++).setImage(img.isValid() ? std::make_unique<juce::DrawableImage>(img) : nullptr));
        }
        if (items.empty()) m.addItem(-1, tr("no_other_open_apps_d143"), false);
        m.addSeparator();
        m.addItem(10000, tr("other_app_f6fa"));
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&pinApp), [this, items](int r) {
            if (r > 0 && r <= int(items.size())) core.setAppPinned(u8(items[size_t(r - 1)].bundleID), u8(items[size_t(r - 1)].name), u8(items[size_t(r - 1)].bundleID), true);
            if (r == 10000) chooseApp();
        });
    }
    void chooseApp() {
        chooser = std::make_unique<juce::FileChooser>(tr("choose_an_app_to_pin_8507"), juce::File("/Applications"), "*.app");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (f == juce::File()) return;
            const auto a = platform::appAt(f.getFullPathName().toStdString());
            if (a.bundleID.empty()) return;
            core.setAppPinned(u8(a.bundleID), u8(a.name), u8(a.bundleID), true);
        });
    }

    app::Core& core;
    app::UiPrefs prefs;
    engine::Config cfg;
    juce::Viewport view;
    Content content;
    PresetBar preset;
    juce::TextButton pinApp, how, add, emptyAdd, emptyLoad, chainMore;
    bool matching = false;
    int matchTicks = 0;
    float matchProgress = 0.f;
    std::unique_ptr<juce::FileChooser> chooser;
    std::vector<std::unique_ptr<AppCard>> cards;
    std::vector<std::unique_ptr<SlotRow>> rows;
    std::set<String> openApps;
    juce::StringArray outsideNames;
    juce::Rectangle<int> appsTitle, outsideArea, noAppsArea, monitorTitle, emptyArea, outputArea, healthArea;
    String device;
    double rate = 48000;
    uint32_t safety = 0, cycle = 0;
    int64_t margin = 0;
    int emptyTextRight = 0, dragIndex = -1, dropIndex = -1, grabOffset = 0, firstY = 0;
    bool moved = false;
};

// ================================================================== levels

class Levels : public juce::Component, private juce::Timer {
public:
    explicit Levels(app::Core& c) : core(c) {
        addChildComponent(mode);
        mode.onClick = [this](int i) { showLufs = i == 1; mode.setSelected(i); repaint(); };
        mode.setSelected(0);
        startTimerHz(30);
    }
    void wake() { if (!isTimerRunning()) startTimerHz(30); }
    void update() {
        prefs = core.uiPrefs();
        mode.setItems({tr("peak_c4b5"), "LUFS-S"});
        mode.setVisible(false);   // the Δ column shows peak and loudness side by side
        if (!prefs.lufs) { showLufs = false; mode.setSelected(0); }
        resized();
        repaint();
    }
    void resized() override {
        auto r = getLocalBounds().reduced(16, 14);
        const int w = mode.preferredWidth();
        mode.setBounds(r.removeFromTop(34).removeFromRight(w).withSizeKeepingCentre(w, 34));
    }
    void mouseDown(const juce::MouseEvent&) override { peakMax[0] = peakMax[1] = 0.f; }

    void paint(Graphics& g) override {
        panelBox(g, getLocalBounds());
        auto r = getLocalBounds().reduced(16, 14);
        g.setColour(text);
        g.setFont(fonts::sans(16.f, 600));
        g.drawText(tr("levels_3f32"), r.removeFromTop(34), juce::Justification::centredLeft);
        r.removeFromTop(prefs.delta ? 6 : 0);
        const int range = rangeDb;
        auto pos = [range](float lin) { return lin <= 0.f ? 0.f : juce::jlimit(0.f, 1.f, (20.f * std::log10(lin) + float(range)) / float(range)); };

        auto drawBar = [&](juce::Rectangle<float> b, float v, float h) {
            g.setColour(meterBg);
            g.fillRoundedRectangle(b, 2.f);
            // Green up to -12 dB, yellow up to -3 dB, red above (as fractions of the bar so any range works).
            const float yG = pos(juce::Decibels::decibelsToGain(-12.f)), yY = pos(juce::Decibels::decibelsToGain(-3.f));
            const float fill = pos(v);
            juce::Graphics::ScopedSaveState s(g);
            g.reduceClipRegion(b.withTop(b.getBottom() - b.getHeight() * fill).toNearestInt());
            g.setColour(green);
            g.fillRect(b.withTop(b.getBottom() - b.getHeight() * yG));
            g.setColour(altered);
            g.fillRect(b.withTop(b.getBottom() - b.getHeight() * yY).withBottom(b.getBottom() - b.getHeight() * yG));
            g.setColour(danger);
            g.fillRect(b.withBottom(b.getBottom() - b.getHeight() * yY));
            juce::ignoreUnused(h);
        };
        auto hold = [&](juce::Rectangle<float> b, float v) {
            const float p = pos(v);
            if (p <= 0.02f) return;
            g.setColour(p > 0.97f ? danger : text);
            g.fillRect(b.getX(), b.getBottom() - b.getHeight() * p - 1.f, b.getWidth(), 2.f);
        };
        auto peakDb = [](float lin) { return lin <= 0.f ? String(u8("—")) : num(20.f * std::log10(lin), 1); };
        auto lufsText = [](float l) { return l <= -150.f ? String(u8("—")) : num(l, 1); };

        if (!prefs.delta) {
            // Essential: two pairs of bars with a scale between them, then four readouts.
            const int tilesH = prefs.lufs ? 2 * 58 + 10 : 58;
            auto barsArea = r.withTrimmedBottom(tilesH + 18);
            const float barH = float(std::max(80, barsArea.getHeight() - 22));
            const int groupW = 2 * 10 + 4, scaleW = 24, gap = 22;
            const int total = groupW * 2 + scaleW + gap * 2;
            int x = barsArea.getCentreX() - total / 2;
            const float top = float(barsArea.getY() + 22);
            for (int grp = 0; grp < 2; ++grp) {
                drawLabel(g, grp == 0 ? tr("input_286b") : tr("output_c3c5"), {x - 20, barsArea.getY(), groupW + 40, 14}, muted, juce::Justification::centred);
                for (int ch = 0; ch < 2; ++ch) {
                    juce::Rectangle<float> b(float(x + ch * 14), top, 10.f, barH);
                    drawBar(b, level[grp * 2 + ch], barH);
                    hold(b, holdV[grp * 2 + ch]);
                }
                x += groupW + gap;
                if (grp == 0) {
                    g.setFont(fonts::mono(10.f));
                    g.setColour(faint);
                    for (int db : {0, -6, -12, -18, -24, -36, -48, -60}) {
                        if (-db > range) continue;
                        const float y = top + barH * (1.f - float(range + db) / float(range));
                        g.drawText(db == 0 ? String("0") : num(db, 0), juce::Rectangle<float>(float(x), y - 6.f, float(scaleW), 12.f), juce::Justification::centredRight);
                    }
                    x += scaleW + gap;
                }
            }
            auto tiles = r.withTrimmedTop(r.getHeight() - tilesH);
            const int tw = (tiles.getWidth() - 10) / 2;
            auto tile = [&](juce::Rectangle<int> t, const String& cap, const String& v, const String& unit) {
                g.setColour(slot);
                g.fillRoundedRectangle(t.toFloat(), 8.f);
                auto in = t.reduced(12, 10);
                drawLabel(g, cap, in.removeFromTop(14), muted, juce::Justification::centredLeft, 10.f);
                in.removeFromTop(4);
                g.setColour(text);
                g.setFont(fonts::mono(17.f, 600));
                g.drawText(v, in, juce::Justification::centredLeft);
                if (unit.isNotEmpty()) {
                    g.setColour(muted);
                    g.setFont(fonts::mono(11.f));
                    g.drawText(unit, in.withTrimmedLeft(textWidth(fonts::mono(17.f, 600), v) + 5), juce::Justification::centredLeft);
                }
            };
            auto row1 = tiles.removeFromTop(58);
            tile(row1.removeFromLeft(tw), tr("input_peak_8b84"), peakDb(peakMax[0]), "dBFS");
            tile(row1.withTrimmedLeft(10), tr("output_peak_2c3c"), peakDb(peakMax[1]), "dBFS");
            if (prefs.lufs) {
                tiles.removeFromTop(10);
                tile(tiles.removeFromLeft(tw), tr("input_lufs_s_7993"), lufsText(lufs[0]), {});
                tile(tiles.withTrimmedLeft(10), tr("output_lufs_s_726c"), lufsText(lufs[1]), {});
            }
            return;
        }

        // Expert: input, output and the difference, each with its figures under the bars.
        const int under = 14 + 6 + 20 + 16 + 12;
        const float barH = float(std::max(80, r.getHeight() - under - 8));
        const float top = float(r.getY() + 8);
        const int colW = r.getWidth() / 3;
        const bool havePeak = recent[0] > 0.f && recent[1] > 0.f, haveLufs = lufs[0] > -150.f && lufs[1] > -150.f;
        const float dPeak = havePeak ? 20.f * std::log10(recent[1] / recent[0]) : 0.f;
        const float dLufs = haveLufs ? lufs[1] - lufs[0] : 0.f;
        auto signedText = [](float v, bool have) { return have ? (v > 0.05f ? "+" : "") + num(v, 1) : String(u8("—")); };
        for (int col = 0; col < 3; ++col) {
            auto c = juce::Rectangle<int>(r.getX() + col * colW, r.getY(), colW, r.getHeight());
            const float cx = float(c.getCentreX());
            if (col < 2) {
                for (int ch = 0; ch < 2; ++ch) {
                    juce::Rectangle<float> b(cx - 11.5f + float(ch) * 13.f, top, 10.f, barH);
                    drawBar(b, level[col * 2 + ch], barH);
                    hold(b, holdV[col * 2 + ch]);
                }
            } else {
                // Two centred bars: peak difference on the left, loudness difference on the right (±12 dB).
                const float ds[2] = {dPeak, dLufs};
                const bool hv[2] = {havePeak, haveLufs && prefs.lufs};
                for (int k = 0; k < (prefs.lufs ? 2 : 1); ++k) {
                    juce::Rectangle<float> b(prefs.lufs ? cx - 11.5f + float(k) * 13.f : cx - 5.f, top, 10.f, barH);
                    g.setColour(meterBg);
                    g.fillRoundedRectangle(b, 2.f);
                    g.setColour(handle);
                    g.fillRect(b.getX(), b.getCentreY() - 1.f, b.getWidth(), 2.f);
                    if (hv[k]) {
                        const float frac = juce::jlimit(-1.f, 1.f, ds[k] / 12.f) * b.getHeight() / 2.f;
                        g.setColour(k == 0 ? accent : accentSoft.withAlpha(0.6f));
                        g.fillRect(frac >= 0 ? juce::Rectangle<float>(b.getX(), b.getCentreY() - frac, b.getWidth(), frac)
                                             : juce::Rectangle<float>(b.getX(), b.getCentreY(), b.getWidth(), -frac));
                    }
                }
            }
            int y = int(top + barH) + 8;
            drawLabel(g, col == 0 ? tr("input_286b") : col == 1 ? tr("output_c3c5") : u8("Δ"), {c.getX(), y, c.getWidth(), 14}, muted, juce::Justification::centred);
            y += 20;
            g.setFont(fonts::mono(14.f, 600));
            g.setColour(col == 2 ? accentSoft : text);
            const String main = col < 2 ? peakDb(peakMax[col]) : signedText(dPeak, havePeak) + " dB";
            g.drawText(main, c.getX(), y, c.getWidth(), 18, juce::Justification::centred);
            y += 20;
            if (prefs.lufs) {
                g.setFont(fonts::mono(11.f));
                g.setColour(muted);
                const String sub = col < 2 ? lufsText(lufs[col]) + " LUFS" : signedText(dLufs, haveLufs) + " LU";
                g.drawText(sub, c.getX(), y, c.getWidth(), 14, juce::Justification::centred);
            }
        }
    }

    void tick() { timerCallback(); }

private:
    void timerCallback() override {
        if (!isShowing() && !preview) { stopTimer(); return; }
        auto& m = core.engine().meters();
        const auto ms = core.meterSettings();
        rangeDb = ms.rangeDb;
        const int holdTicks = int(std::min(1e6, ms.holdSeconds * 30.0));
        const int win = juce::jlimit(1, kMaxWin, int(std::lround(ms.diffWindowSeconds * 30.0)));
        float now[4] = {m.inL.exchange(0.f), m.inR.exchange(0.f), m.outL.exchange(0.f), m.outR.exchange(0.f)};
        if (preview) { const float demo[4] = {0.32f, 0.30f, 0.49f, 0.47f}; for (int i = 0; i < 4; ++i) now[i] = demo[i]; }
        for (int i = 0; i < 4; ++i) {
            level[i] = std::max(now[i], level[i] * 0.86f);
            if (now[i] >= holdV[i]) { holdV[i] = now[i]; holdAge[i] = 0; }
            else if (++holdAge[i] > holdTicks) holdV[i] *= 0.93f;
        }
        for (int grp = 0; grp < 2; ++grp) peakMax[grp] = std::max({peakMax[grp], now[grp * 2], now[grp * 2 + 1]});
        histPos = (histPos + 1) % kMaxWin;
        for (int grp = 0; grp < 2; ++grp) {
            hist[grp][histPos] = std::max(now[grp * 2], now[grp * 2 + 1]);
            float mx = 0.f;
            for (int k = 0; k < win; ++k) mx = std::max(mx, hist[grp][(histPos - k + kMaxWin) % kMaxWin]);
            recent[grp] = mx;
        }
        if (!preview) m.askLoudness();
        lufs[0] = preview ? -16.4f : m.lufsIn.load(std::memory_order_relaxed);
        lufs[1] = preview ? -13.9f : m.lufsOut.load(std::memory_order_relaxed);
        repaint();
    }

public:
    bool preview = false;

private:
    static constexpr int kMaxWin = 90;
    app::Core& core;
    app::UiPrefs prefs;
    Seg mode;
    bool showLufs = false;
    float level[4] = {}, holdV[4] = {}, peakMax[2] = {}, recent[2] = {}, lufs[2] = {-200.f, -200.f};
    int holdAge[4] = {};
    float hist[2][kMaxWin] = {};
    int histPos = 0, rangeDb = 60;
};

// ================================================================== isolated listening

class ListenFooter : public juce::Component {
public:
    explicit ListenFooter(app::Core& c) : core(c) {
        for (auto* s : {&channels, &bands}) addAndMakeVisible(*s);
        channels.setStyle(Seg::Style::Solo);
        bands.setStyle(Seg::Style::Solo);
        channels.onClick = [this](int i) { core.toggleMonitor(i == 0 ? "stereo" : kChannels[i]); };
        bands.onClick = [this](int i) { core.toggleMonitor(i == 0 ? "full" : kBands[i]); };
        addAndMakeVisible(normal);
        setKind(normal, "altered");
        normal.onClick = [this] { core.toggleMonitor("off"); };
    }

    void update() {
        prefs = core.uiPrefs();
        const auto ch = core.monitorChannel(), band = core.monitorBand();
        altered = ch.isNotEmpty() || band.isNotEmpty();
        channels.setTitle(tr("a11y_monitor_channel"));
        bands.setTitle(tr("a11y_monitor_band"));
        channels.setItems({tr("stereo_50aa"), "Mono", "Side", "L", "R"});
        if (prefs.crossovers || prefs.latencyBreakdown)
            bands.setItems({tr("full_3236"), tr("lows_9a13"), tr("low_mids_4f07"), tr("mids_bec9"), tr("highs_5f24"), tr("very_highs_90fd")});
        else
            bands.setItems({tr("full_3236"), tr("lows_9a13"), tr("low_mids_5b6a"), tr("mids_bec9"), tr("highs_5f24"), tr("very_highs_e4f7")});
        const auto e = core.monitorEdges();
        auto hz = [](double v) { return v >= 1000 ? num(v / 1000.0, std::fmod(v, 1000.0) < 1 ? 0 : 1) + " kHz" : String(juce::roundToInt(v)) + " Hz"; };
        bands.setItemTips({tr("the_whole_frequency_range_9cb8"),
                           tr("below_32a2") + hz(e[0]), hz(e[0]) + u8(" – ") + hz(e[1]), hz(e[1]) + u8(" – ") + hz(e[2]),
                           hz(e[2]) + u8(" – ") + hz(e[3]), tr("above_09af") + hz(e[3])});
        channels.setItemTips({tr("full_stereo_bcc1"), tr("l_r_sum_what_a_4427"),
                              tr("only_the_l_r_difference_0dcb"),
                              tr("left_channel_only_in_both_f6af"),
                              tr("right_channel_only_in_both_4c25")});
        int ci = 0, bi = 0;
        for (int i = 1; i < 5; ++i) if (ch == kChannels[i]) ci = i;
        for (int i = 1; i < 6; ++i) if (band == kBands[i]) bi = i;
        channels.setSelected(ci);
        bands.setSelected(bi);
        // Each group keeps its selection; it turns amber only when that group is altering what you hear.
        channels.setStyle(ci ? Seg::Style::Solo : Seg::Style::Normal);
        bands.setStyle(bi ? Seg::Style::Solo : Seg::Style::Normal);
        edges = e;
        activeBand = bi;
        normal.setButtonText(tr("back_to_normal_6efc"));
        normal.setVisible(altered);
        resized();
        repaint();
    }

    void resized() override {
        auto r = getLocalBounds().reduced(20, 0);
        r.removeFromLeft(84 + 18);   // same in both states: the buttons must not move under the mouse
        channels.setBounds(r.removeFromLeft(channels.preferredWidth()).withSizeKeepingCentre(channels.preferredWidth(), 34));
        r.removeFromLeft(18);
        bands.setBounds(r.removeFromLeft(bands.preferredWidth()).withSizeKeepingCentre(bands.preferredWidth(), 34));
        r.removeFromLeft(14);
        if (normal.isVisible()) { const int w = buttonWidth(normal); normal.setBounds(r.removeFromRight(w).withSizeKeepingCentre(w, 32)); }
        chips.clear();
        if (prefs.crossovers) {
            int x = r.getX();
            for (int i = 0; i < 4; ++i) {
                const int w = textWidth(fonts::mono(12.f), chipText(i)) + 14;
                chips.push_back({x, r.getCentreY() - 12, w, 24});
                x += w + 6;
            }
            hzX = x;
        }
        statusArea = r;
    }

    void paint(Graphics& g) override {
        g.fillAll(altered ? themed(juce::Colour(0xff1a170c)) : bar);
        g.setColour(altered ? themed(juce::Colour(0xff4a3d12)) : edge);
        g.fillRect(0, 0, getWidth(), 1);
        drawLabel(g, tr("listen_label"), getLocalBounds().reduced(20, 0).withTrimmedLeft(12).removeFromLeft(84), altered ? juce::Colour(altered_c) : muted);
        if (prefs.crossovers) {
            for (int i = 0; i < 4; ++i) {
                const bool on = activeBand > 0 && (i == activeBand - 1 || i == activeBand - 2);
                g.setColour(on ? pal::altered : themed(juce::Colour(altered ? 0xff3a3320 : 0xff2a2f37)));
                g.drawRoundedRectangle(chips[size_t(i)].toFloat().reduced(0.5f), 5.f, 1.f);
                g.setColour(on ? pal::altered : themed(juce::Colour(altered ? 0xffb8ae8a : 0xffaeb4bd)));
                g.setFont(fonts::mono(12.f));
                g.drawText(chipText(i), chips[size_t(i)], juce::Justification::centred);
            }
            g.setColour(themed(juce::Colour(altered ? 0xffb8ae8a : 0xff8b929c)));
            g.drawText("Hz", hzX, getHeight() / 2 - 8, 24, 16, juce::Justification::centredLeft);
        }
    }

    void mouseUp(const juce::MouseEvent& e) override {
        for (int i = 0; i < int(chips.size()); ++i)
            if (chips[size_t(i)].contains(e.getPosition())) editEdge(i);
    }

private:
    static constexpr uint32_t altered_c = 0xfff5c542;
    String chipText(int i) const {
        const double v = edges[size_t(i)];
        return v >= 1000 ? num(v / 1000.0, std::fmod(v, 1000.0) < 1 ? 0 : 1) + "k" : String(juce::roundToInt(v));
    }
    void editEdge(int i) {
        auto ed = std::make_unique<juce::TextEditor>();
        ed->setSize(90, 28);
        ed->setFont(fonts::mono(13.f));
        ed->setJustification(juce::Justification::centred);
        ed->setText(String(juce::roundToInt(edges[size_t(i)])));
        ed->selectAll();
        auto* raw = ed.get();
        auto apply = [this, raw, i] {
            auto e = core.monitorEdges();
            e[size_t(i)] = raw->getText().replace(",", ".").getDoubleValue() * (raw->getText().containsIgnoreCase("k") ? 1000.0 : 1.0);
            core.setMonitorEdges(e);
            if (auto* box = raw->findParentComponentOfClass<juce::CallOutBox>()) box->dismiss();
        };
        raw->onReturnKey = apply;
        juce::CallOutBox::launchAsynchronously(std::move(ed), localAreaToGlobal(chips[size_t(i)]), nullptr);
        juce::MessageManager::callAsync([raw] { raw->grabKeyboardFocus(); });
    }

    static inline const char* const kChannels[] = {"", "mono", "side", "left", "right"};   // as the buttons are ordered
    static inline const char* const kBands[] = {"", "lows", "lowmids", "mids", "highs", "veryhighs"};
    app::Core& core;
    app::UiPrefs prefs;
    Seg channels, bands;
    juce::TextButton normal;
    bool altered = false;
    std::array<double, 4> edges{};
    int activeBand = 0, hzX = 0;
    std::vector<juce::Rectangle<int>> chips;
    juce::Rectangle<int> statusArea;
};

}  // namespace

// ================================================================== main component

class MainComponent : public juce::Component, private juce::ChangeListener {
public:
    explicit MainComponent(app::Core& c) : core(c), console(c) {
        addAndMakeVisible(console);
        console.headerInset = 84;   // the window's own buttons sit in the console's header
        console.onSettings = [this] { if (onSettings) onSettings(-1); };
        console.onAddPlugin = [this](const String& owner) {
            // Into that endpoint's chain, at the end; the main output's chain has no owner key.
            openBrowser(-1, owner == "system" ? String() : owner, {});
        };
        console.onDragWindow = [this](bool twice) { if (getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), twice); };
        console.onLatency = [this](juce::Rectangle<int> area, const std::vector<app::SlotView>& slots, bool pin) { showLatency(area, slots, pin); };
        console.onLatencyLeave = [this] { if (!latencyPinned) latencyCard.reset(); };
        console.onRoutingHelp = [](const String& apps) { routingHelp(apps); };
        clickAway.onDown = [this](const juce::MouseEvent&) {
            // Any click elsewhere unpins it (the click that pinned it arrives before this listener is added).
            latencyPinned = false;
            juce::Desktop::getInstance().removeGlobalMouseListener(&clickAway);
            latencyCard.reset();
        };
        core.addChangeListener(this);
        setWantsKeyboardFocus(true);
        setSize(1240, 900);
        refresh();
    }
    ~MainComponent() override {
        juce::Desktop::getInstance().removeGlobalMouseListener(&clickAway);
        core.removeChangeListener(this);
    }

    // The latency breakdown card (docs/DESIGN.md §4.3): opens on hover, pins on click until a click elsewhere.
    void showLatency(juce::Rectangle<int> anchor, const std::vector<app::SlotView>& slots, bool pin) {
        if (!isShowing()) return;
        const auto info = core.deviceInfo();
        LatencyDetail::Data d;
        d.rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        d.info = info;
        d.buffer = info.bufferFrames;
        d.driver = core.isPreview() ? 72 : core.engine().driverAddedFrames();
        d.samples = core.uiPrefs().samples;
        d.bypass = core.bypass();
        d.running = core.running();
        d.late = core.engine().health().late.load();
        for (auto& v : slots)
            if (v.active && !v.failed) {
                d.chain += v.latency;
                if (v.latency > 0) d.plugins.push_back({u8(v.name), v.latency});
            }
        std::sort(d.plugins.begin(), d.plugins.end(), [](const auto& a, const auto& b) { return a.frames > b.frames; });
        if (!latencyCard) {
            latencyCard = std::make_unique<LatencyDetail>();
            latencyCard->addToDesktop(juce::ComponentPeer::windowIsTemporary | juce::ComponentPeer::windowHasDropShadow | juce::ComponentPeer::windowIgnoresKeyPresses);
        }
        latencyCard->set(d);
        auto area = juce::Desktop::getInstance().getDisplays().getDisplayForPoint(anchor.getCentre())->userArea;
        int x = juce::jlimit(area.getX() + 8, std::max(area.getX() + 8, area.getRight() - latencyCard->getWidth() - 8), anchor.getX());
        int y = std::min(anchor.getBottom() + 8, area.getBottom() - latencyCard->getHeight() - 8);
        latencyCard->setTopLeftPosition(x, y);
        latencyCard->setVisible(true);
        latencyCard->toFront(false);
        if (pin && !latencyPinned) {
            latencyPinned = true;
            juce::MessageManager::callAsync([this] { if (latencyPinned) juce::Desktop::getInstance().addGlobalMouseListener(&clickAway); });
        }
    }

    std::function<void(int)> onSettings;
    std::unique_ptr<SetupSheet> setup;

    void openBrowser(int after, const String& appKey = {}, const String& appName = {}) {
        browser = std::make_unique<PluginBrowser>(core, after, appKey, appName);
        browser->onClose = [this] { juce::MessageManager::callAsync([this] { browser.reset(); }); };
        addAndMakeVisible(*browser);
        browser->setBounds(getLocalBounds());
    }

    void paint(Graphics& g) override { g.fillAll(bg); }

    void resized() override {
        // Banners sit under the console's header; the console makes room for them.
        int y = 44 + 8;
        for (auto& b : banners) {
            b->setBounds(16, y, getWidth() - 32, 40);
            y += 48;
        }
        console.bannerSpace = banners.empty() ? 0 : y - 44;
        console.setBounds(getLocalBounds());
        for (auto& b : banners) b->toFront(false);
        if (browser) browser->setBounds(getLocalBounds());
        if (setup) setup->setBounds(getLocalBounds());
    }

    bool keyPressed(const juce::KeyPress& k) override {
        if (k == juce::KeyPress(',', juce::ModifierKeys::commandModifier, 0)) { if (onSettings) onSettings(-1); return true; }
        if (k == juce::KeyPress('w', juce::ModifierKeys::commandModifier, 0)) {
            if (auto* w = findParentComponentOfClass<juce::DocumentWindow>()) w->closeButtonPressed();
            return true;
        }
        return false;
    }

    void refresh() {
        prefs = core.uiPrefs();
        console.rebuild();
        rebuildBanners();
        nameButtons(*this);
        if (core.firstRun() && !setup) {
            setup = std::make_unique<SetupSheet>(core);
            addAndMakeVisible(*setup);
        } else if (!core.firstRun() && setup) {
            juce::MessageManager::callAsync([safe = juce::Component::SafePointer<MainComponent>(this)] { if (safe) safe->setup.reset(); });
        } else if (setup) {
            setup->refresh();
        }
        resized();
        repaint();
    }

    ConsoleView& consoleView() { return console; }
    std::unique_ptr<PluginBrowser> browser;

private:
    // A hidden window skips the once-a-second broadcast; MainWindow::visibilityChanged refreshes when it shows again.
    void changeListenerCallback(juce::ChangeBroadcaster*) override { if (isShowing() || core.isPreview()) refresh(); }

    void rebuildBanners() {
        using K = BannerView::Kind;
        std::vector<BannerView::Spec> specs;
        auto add = [&](BannerView::Spec s) { if (!dismissed.contains(s.key)) specs.push_back(std::move(s)); };
        const auto state = core.engine().state();
        const bool previewing = core.running() && state != engine::State::Running;   // offline rendering
        const Err code = core.lastErrorCode();
        if (core.safeMode() && core.lastError().isNotEmpty())
            add({"safe", K::Error, rich(K::Error, {{core.lastError(), false}}), {}, tr("unblock_810b"), [this] { core.unblockPlugins(); }, false});
        else if (core.driverNeedsInstall() && !core.firstRun())
            add({"driver", K::Error, rich(K::Error, {{core.lastError(), false}}), {}, core.bundledDriverAvailable() ? tr("install_the_driver_44d1") : String(),
                 [this] {
                     juce::MessageManager::callAsync([this] {
                         const auto err = core.installDriver();
                         if (err && err.detail != "cancelled")
                             juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Driver", core.describeError(err));
                     });
                 }, false});
        else if (state == engine::State::DriverBusy)
            add({"busy", K::Warn, rich(K::Warn, {{core.lastError(), false}}), {}, {}, nullptr, false});
        else if (core.lastError().isNotEmpty() && code != Err::NoDevice)
            add({"error", K::Error, rich(K::Error, {{core.lastError(), false}}), {}, {}, nullptr, true});
        if (const auto u = core.updateInfo(); u.available)
            add({"update:" + u.version, K::Info, rich(K::Info, {{tr("a_new_version_of_zero_01af"), false}, {u.version, true}}), {},
                 tr("download_43ca"), [url = u.url] { juce::URL(url).launchInDefaultBrowser(); }, true});
        if (state == engine::State::NoDevice && !previewing)
            add({"nodevice", K::Neutral, rich(K::Neutral, {{deviceShort(core) + tr("disconnected_the_chain_is_paused_3737"), false}}), {}, {}, nullptr, false});
        if (!core.driverIsDefault() && core.running())
            add({"default", K::Warn, rich(K::Warn, {{tr("system_sound_isn_t_going_935b"), false}}), {},
                 tr("use_zero_hijack_8d7c"), [this] { core.takeDefaultNow(); }, false});
        for (auto& c : core.conflicts())
            add({"conflict:" + u8(c), K::Warn, rich(K::Warn, {{tr("quit_39e6"), false}, {u8(c), true}, {tr("it_captures_the_same_audio_82ec"), false}}), {}, {}, nullptr, false});
        const auto late = core.engine().health().late.load();
        if (late > 0 && prefs.latencyBreakdown)
            add({"cuts", K::Warn, rich(K::Warn, {{tr("dropouts_since_you_reset_the_e534"), false}}),
                 String(late), tr("reset_d132"), [this] { core.resetCounters(); }, false});
        if (!prefs.outsideRows) {
            juce::StringArray outside;
            for (auto& a : core.outsideApps()) outside.add(u8(a.name));
            if (!outside.isEmpty()) {
                juce::AttributedString as;
                for (int i = 0; i < outside.size(); ++i) {
                    if (i > 0) as.append(i == outside.size() - 1 ? tr("and_e44f") : String(", "), fonts::sans(13.f), BannerView::textColour(K::Info));
                    as.append(outside[i], fonts::sans(13.f, 600), BannerView::boldColour(K::Info));
                }
                as.append(outside.size() == 1 ? tr("plays_outside_the_chain_it_a023")
                                              : tr("play_outside_the_chain_they_98e1"),
                          fonts::sans(13.f), BannerView::textColour(K::Info));
                add({"outside:" + outside.joinIntoString(","), K::Info, as, {}, tr("how_to_fix_it_c51d"),
                     [o = outside.joinIntoString(", ")] { routingHelp(o); }, true});
            }
        }
        while (banners.size() > specs.size()) banners.pop_back();
        while (banners.size() < specs.size()) {
            banners.push_back(std::make_unique<BannerView>());
            banners.back()->onDismiss = [this](const String& key) { dismissed.add(key); refresh(); };
            addAndMakeVisible(*banners.back());
        }
        for (size_t i = 0; i < specs.size(); ++i) banners[i]->set(specs[i]);
    }

    app::Core& core;
    app::UiPrefs prefs;
    ConsoleView console;
    std::unique_ptr<LatencyDetail> latencyCard;
    bool latencyPinned = false;
    struct ClickAway : juce::MouseListener {
        std::function<void(const juce::MouseEvent&)> onDown;
        void mouseDown(const juce::MouseEvent& e) override { if (onDown) onDown(e); }
    } clickAway;
    std::vector<std::unique_ptr<BannerView>> banners;
    juce::StringArray dismissed;
};

// ================================================================== window

MainWindow::MainWindow(app::Core& c) : juce::DocumentWindow("Zero Hijack", bg, juce::DocumentWindow::allButtons), core(c) {
    setUsingNativeTitleBar(true);
    auto* content = new MainComponent(c);
    content->onSettings = [this](int page) { showSettings(page); };
    setContentOwned(content, true);
    setResizable(true, false);
    // Sized from the screen it opens on: 1240x900 does not fit a 1280x800 display.
    const auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea;
    setResizeLimits(std::min(960, area.getWidth()), std::min(640, area.getHeight()), 2000, 1500);
    centreWithSize(std::min(1240, area.getWidth() - 40), std::min(900, area.getHeight() - 60));
}

MainWindow::~MainWindow() = default;

void MainWindow::visibilityChanged() {
    if (isVisible())
        if (auto* m = dynamic_cast<MainComponent*>(getContentComponent())) m->refresh();
    if (onVisible) onVisible(isVisible());
}

void MainWindow::show() {
    if (!isOnDesktop()) addToDesktop(getDesktopWindowStyleFlags());
    setVisible(true);
    platform::styleWindow(getPeer() ? getPeer()->getNativeHandle() : nullptr, pal::isLight(), pal::bg.getARGB());
    toFront(true);
    juce::Process::makeForegroundProcess();
}

void MainWindow::showSettings(int page) {
    if (!settings) settings = std::make_unique<SettingsWindow>(core);
    settings->show(page);
}

void MainWindow::showAbout() {
    if (!about) about = std::make_unique<AboutWindow>();
    about->show();
}

void MainWindow::snapshot(const juce::File& dir) {
    dir.createDirectory();
    juce::PNGImageFormat png;
    auto write = [&](juce::Component& comp, const String& name) {
        auto img = comp.createComponentSnapshot(comp.getLocalBounds(), true, 2.0f);
        juce::FileOutputStream out(dir.getChildFile(name + ".png"));
        if (out.openedOk()) { out.setPosition(0); out.truncate(); png.writeImageToStream(img, out); }
    };
    auto* m = dynamic_cast<MainComponent*>(getContentComponent());
    if (!m) return;
    m->setSize(1100, 800);
    m->consoleView().preview = true;
    m->refresh();
    for (int i = 0; i < 12; ++i) m->consoleView().timerTick();
    if (core.firstRun()) {
        write(*m, "0-setup");
        return;
    }
    write(*m, "1-main");
    {   // the approved console (docs/DESIGN.md §4), while it replaces the old main view
        ConsoleView console(core);
        console.preview = true;
        console.setSize(1100, 800);
        for (int i = 0; i < 12; ++i) console.timerTick();
        write(console, "1c-console");
        console.openDrawer(2);
        write(console, "1d-drawer-output");
        console.drawerScroll = 400;
        console.repaint();
        write(console, "1d2-drawer-output-scrolled");
        console.openDrawer(1);
        write(console, "1e-drawer-input");
        console.openDrawer(0);
        console.openApps.insert("com.spotify.client");
        write(console, "1f-drawer-system");
        console.openDrawer(-1);
        core.setBypass(true);
        core.toggleMonitor("mono");
        core.toggleMonitor("lows");
        console.rebuild();
        write(console, "1g-states");
        core.setBypass(false);
        core.toggleMonitor("off");
        core.setEndpointBypassed(app::Core::outputOwner("Headphones"), true);
        console.rebuild();
        write(console, "1h-strip-bypassed");
        core.setEndpointBypassed(app::Core::outputOwner("Headphones"), false);
    }
    {   // the total latency's hover card, with demo figures
        LatencyDetail card;
        LatencyDetail::Data d;
        d.chain = 2880 + 256;
        d.driver = 72;
        d.buffer = 64;
        d.info.name = "USB Audio Interface";
        d.info.safetyOffset = 24;
        d.info.latency = 32;
        d.info.streamLatency = 0;
        d.info.bufferFrames = 64;
        d.plugins = {{"Pro-L 2", 2880}, {"Sonarworks SoundID Reference", 256}};
        card.set(d);
        write(card, "1b-latency-card");
    }
    m->openBrowser(-1);
    write(*m, "3-browser");
    m->browser.reset();
    showSettings(SettingsWindow::General);
    settings->snapshot(dir);
    showAbout();
    if (auto* a = about->getContentComponent()) write(*a, "4b-about");
    Tray::snapshot(core, dir.getChildFile("4-menubar.png"));
}

}  // namespace zh::ui
