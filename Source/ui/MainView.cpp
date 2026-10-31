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
class LatencyDetail : public juce::Component {
public:
    struct Plugin { String name; int frames; };
    struct Data {
        double rate = 48000, chain = 0, driver = 0, buffer = 0;
        int parts = 7;   // 1 driver, 2 buffer, 4 output device: the rows this strip has
        engine::DeviceInfo info;
        std::vector<Plugin> plugins;   // active ones that add latency
        bool samples = true, bypass = false, running = false;
        uint64_t late = 0;
    };

    LatencyDetail() { setOpaque(false); setInterceptsMouseClicks(false, false); }

    void set(Data d) {
        data = std::move(d);
        const int shown = int(std::min<size_t>(data.plugins.size(), kMaxPlugins));
        int h = 14 + 24 + 12 + 10;                               // top padding, title row, bar, gap
        h += (data.bypass ? 40 : 24) + ((data.parts & 1) ? 40 : 0) + ((data.parts & 2) ? 40 : 0) + ((data.parts & 4) ? 40 : 0);   // chain (no caption unless bypassed), then the parts this strip has
        h += (data.plugins.empty() ? 1 : shown + (data.plugins.size() > size_t(shown) ? 1 : 0)) * 18;
        h += 8 + ((data.parts & 4) ? 3 * 18 + 2 : 0);              // the gap after the plug-ins, and the output's safety, device and stream lines
        h += 12 + 28;                                             // footer
        setSize(kWidth, h);
        repaint();
    }

    void paint(juce::Graphics& g) override {
        auto b = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(panel);
        g.fillRoundedRectangle(b, 8.f);
        g.setColour(line);
        g.drawRoundedRectangle(b, 8.f, 1.f);

        const auto& d = data;
        const double output = (d.parts & 4) ? d.info.safetyOffset + d.info.latency + d.info.streamLatency : 0.0;
        const double total = d.chain + d.driver + d.buffer + output;
        auto ms = [&](double n) { return fmtMs(n, d.rate); };
        const auto txt = text, soft = pal::soft, dim = pal::dim;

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
        r.removeFromTop(6);

        // Proportional bar.
        const juce::Colour colours[4] = {accent, green, warn, fainter};
        const double parts[4] = {d.chain, d.driver, d.buffer, output};
        {
            auto bar = r.removeFromTop(6).toFloat();
            g.setColour(well);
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
            auto line = r.removeFromTop(caption.isEmpty() ? 24 : 40);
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

        row(0, tr("chain_b5a2"), d.bypass ? tr("lat_bypass_8c04") : String(), d.chain);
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
        if (d.parts & 1) row(1, tr("lat_driver_6d12"), tr("lat_driver_caption_f3a8"), d.driver);
        if (d.parts & 2) row(2, tr("lat_buffer_2c47"), tr("lat_buffer_caption_a915"), d.buffer);
        if (d.parts & 4) {
            row(3, tr("output_c3c5"), d.info.bluetooth ? tr("bluetooth_codec_estimate_varies_2da0") : tr("lat_output_caption_04be"), output);
            r.removeFromTop(2);
            sub(tr("safety_offset_57b0"), d.info.safetyOffset);
            sub(tr("device_276e"), d.info.latency);
            sub(tr("stream_fcea"), d.info.streamLatency);
        }

        r.removeFromTop(8);
        g.setColour(panelLine);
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
        case Kind::Info: return noticeInfoText;
        case Kind::Warn: return noticeWarnText;
        case Kind::Error: return noticeErrorText;
        default: return soft;
        }
    }
    static juce::Colour boldColour(Kind k) {
        switch (k) {
        case Kind::Info: return noticeInfoBold;
        case Kind::Warn: return noticeWarnBold;
        case Kind::Error: return noticeErrorBold;
        default: return text;
        }
    }

    void paint(Graphics& g) override {
        juce::Colour fill, border, ic;
        const char* svg = icons::info;
        switch (spec.kind) {
        case Kind::Info: fill = noticeInfoFill; border = noticeInfoLine; ic = accent; break;
        case Kind::Warn: fill = noticeWarnFill; border = noticeWarnLine; ic = warn; svg = icons::alert; break;
        case Kind::Error: fill = noticeErrorFill; border = noticeErrorLine; ic = danger; svg = icons::alert; break;
        default: fill = noticeNeutralFill; border = ctlLine; ic = fainter; break;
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

}  // namespace

// ================================================================== main component

class MainComponent : public juce::Component, private juce::ChangeListener {
public:
    explicit MainComponent(app::Core& c) : core(c), console(c) {
        addAndMakeVisible(console);
        console.headerInset = 84;   // the window's own buttons sit in the console's header
        console.onSettings = [this] { if (onSettings) onSettings(-1); };
        console.onMatrix = [this] { if (onMatrix) onMatrix(); };
        console.onAddPlugin = [this](const String& owner) {
            // Into that endpoint's chain, at the end; the main output's chain has no owner key.
            openBrowser(-1, owner == "system" ? String() : owner, {});
        };
        console.onDragWindow = [this](bool twice) { if (getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), twice); };
        console.onLatency = [this](juce::Rectangle<int> area, const std::vector<app::SlotView>& slots, int parts, bool pin) { showLatency(area, slots, parts, pin); };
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
        setSize(1100, 800);
        refresh();
    }
    ~MainComponent() override {
        juce::Desktop::getInstance().removeGlobalMouseListener(&clickAway);
        core.removeChangeListener(this);
    }

    // The latency breakdown card (docs/DESIGN.md §4.3): opens on hover, pins on click until a click elsewhere.
    void showLatency(juce::Rectangle<int> anchor, const std::vector<app::SlotView>& slots, int parts, bool pin) {
        if (!isShowing()) return;
        const auto info = core.deviceInfo();
        LatencyDetail::Data d;
        d.rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        d.info = info;
        d.parts = parts;   // only what this strip's own latency is made of
        d.buffer = (parts & 2) ? info.bufferFrames : 0;
        d.driver = (parts & 1) ? (core.isPreview() ? 72 : core.engine().driverAddedFrames()) : 0;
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
    std::function<void()> onMatrix;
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
        if (!console.dragging()) console.rebuild();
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
    content->onMatrix = [this] { showMatrix(); };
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
    platform::styleWindow(getPeer() ? getPeer()->getNativeHandle() : nullptr, pal::bg.getARGB());
    toFront(true);
    juce::Process::makeForegroundProcess();
}

void MainWindow::showSettings(int page) {
    if (!settings) settings = std::make_unique<SettingsWindow>(core);
    settings->show(page);
}

void MainWindow::showMatrix() {
    if (!matrix) matrix = std::make_unique<MatrixWindow>(core);
    matrix->show();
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
        console.openDrawer(4);   // Headphones, the artboard's open output
        write(console, "1d-drawer-output");
        console.drawerScroll = 400;
        console.repaint();
        write(console, "1d2-drawer-output-scrolled");
        console.openDrawer(1);
        write(console, "1e-drawer-input");
        console.openDrawer(0);
        console.openApps.insert("com.apple.Music");
        console.openApps.insert("com.brave.Browser");
        console.openApps.insert("com.spotify.client");
        console.openApps.insert("org.mozilla.firefox");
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
        d.chain = 2880;
        d.driver = 72;
        d.buffer = 64;
        d.info.name = "USB Audio Interface";
        d.info.safetyOffset = 24;
        d.info.latency = 32;
        d.info.streamLatency = 0;
        d.info.bufferFrames = 64;
        d.plugins = {{"Pro-L 2", 2880}};
        card.set(d);
        write(card, "1b-latency-card");
    }
    m->openBrowser(-1);
    write(*m, "3-browser");
    m->browser.reset();
    showSettings(SettingsWindow::General);
    settings->snapshot(dir);
    matrix = std::make_unique<MatrixWindow>(core);
    matrix->snapshot(dir);
    showAbout();
    if (auto* a = about->getContentComponent()) write(*a, "4b-about");
    Tray::snapshot(core, dir.getChildFile("4-menubar.png"));
}

}  // namespace zh::ui
