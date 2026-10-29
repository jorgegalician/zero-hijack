#include "Panels.h"
#include "Views.h"

#include "platform/Platform.h"
#include "ui/MasterVolume.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

// ================================================================== menu-bar panel

namespace {

constexpr int kRowH = 36, kPlugH = 32;

// "−3,5", "0,0", "−∞": the panel's figures carry no unit.
String gainText(float db, bool muted) { return fmtGain(db, muted).upToLastOccurrenceOf(" dB", false, false); }

// A plug-in: a small card with its name, latency, open its editor, on / off. Indented under its app when it is one of the
// app's own.
class PluginItem : public juce::Component {
public:
    explicit PluginItem(app::Core& c) : core(c) {
        addAndMakeVisible(open);
        addAndMakeVisible(power);
        power.setButtonText({});
        open.getProperties().set("size", 12.0);
        open.onClick = [this] { if (view.failed) core.retrySlot(view.id); else core.openEditor(view.id); };
        power.onClick = [this] { core.setActive(view.id, power.getToggleState()); };
    }
    int indent = 0;
    void set(const app::SlotView& v, double r) {
        view = v;
        rate = r;
        open.setButtonText(v.failed ? tr("retry_9e2c") : tr("open_a2df"));
        power.setToggleState(v.active && !v.failed, juce::dontSendNotification);
        power.setEnabled(!v.failed);
        power.setTitle(tr("turn_on_or_off_0d43") + u8(v.name));
        resized();
        repaint();
    }
    juce::Rectangle<int> box() const { return getLocalBounds().withTrimmedLeft(indent); }
    void resized() override {
        auto r = box().withTrimmedLeft(12).withTrimmedRight(8);
        power.setBounds(r.removeFromRight(32).withSizeKeepingCentre(32, 20));
        r.removeFromRight(8);
        const int w = std::max(52, buttonWidth(open));
        open.setBounds(r.removeFromRight(w).withSizeKeepingCentre(w, 24));
        textRight = r.getRight() - 8;
    }
    void paint(Graphics& g) override {
        panelBox(g, box(), slot, view.failed ? themed(juce::Colour(0xff4a2626)) : slotLine, 10.f);
        auto row = box().withTrimmedLeft(12).withRight(textRight);
        const bool on = view.active && !view.failed;
        if (view.latency > 0 && on && view.latency * 1000.0 / rate >= 1.0) {
            const String lat = num(1000.0 * view.latency / rate, 0) + " ms";
            g.setColour(pal::altered);
            g.setFont(fonts::mono(11.f));
            const int lw = textWidth(fonts::mono(11.f), lat);
            g.drawText(lat, row.removeFromRight(lw), juce::Justification::centredRight);
            row.removeFromRight(8);
        }
        g.setColour(view.failed ? dangerText : on ? text : muted);
        g.setFont(fonts::sans(13.f));
        g.drawText(u8(view.name), row, juce::Justification::centredLeft, true);
    }

private:
    app::Core& core;
    app::SlotView view{};
    double rate = 48000;
    juce::TextButton open;
    juce::ToggleButton power;
    int textRight = 0;
};

// An app: its plug-ins (shown under it), icon, name, mute, solo, volume, value.
class AppItem : public juce::Component {
public:
    explicit AppItem(app::Core& c) : core(c) {
        for (auto* b : std::initializer_list<juce::Component*>{&chevron, &mute, &solo, &slider}) addAndMakeVisible(b);
        chevron.onClick = [this] { if (onToggle) onToggle(row.key); };
        mute.onClick = [this] { core.setAppMuted(row.key, !row.muted); };
        solo.onClick = [this] { core.setAppSoloed(row.key, !row.soloed); };
        slider.thumbPx = 12.f;
        slider.onChange = [this](float db) {
            if (row.muted) core.setAppMuted(row.key, false);
            core.setAppGain(row.key, db);
            repaint(valueArea);
        };
    }
    std::function<void(const String&)> onToggle;
    void set(const app::AppRow& r, bool open) {
        row = r;
        slider.setDb(r.muted ? app::Core::kAppMinDb : r.gainDb);
        slider.dimmed = !r.playing;
        chevron.open = open;
        chevron.highlighted = r.plugins > 0;
        chevron.setTooltip((open ? tr("hide_plugins_of") : tr("show_plugins_of")) + r.name + " (" + (r.plugins ? String(r.plugins) : tr("none_lower")) + ")");
        chevron.setTitle(chevron.getTooltip());
        mute.on = r.muted;
        solo.on = r.soloed;
        mute.setTooltip((r.muted ? tr("unmute_b1da") : tr("mute_2d52")) + r.name);
        solo.setTooltip((r.soloed ? tr("unsolo_app") : tr("solo_app")) + r.name);
        for (auto* c : std::initializer_list<juce::Component*>{&chevron, &mute, &solo, &slider}) c->repaint();
        repaint();
    }
    void setLevel(float l) { if (l != slider.level) { slider.level = l; slider.repaint(); } }
    float level() const { return slider.level; }
    void resized() override {
        auto r = getLocalBounds().reduced(2, 0);
        chevron.setBounds(r.removeFromLeft(22).withSizeKeepingCentre(22, 20));
        r.removeFromLeft(6);
        iconArea = r.removeFromLeft(22);
        r.removeFromLeft(8);
        nameArea = r.removeFromLeft(64);
        r.removeFromLeft(4);
        mute.setBounds(r.removeFromLeft(22).withSizeKeepingCentre(22, 22));
        r.removeFromLeft(4);
        solo.setBounds(r.removeFromLeft(22).withSizeKeepingCentre(22, 22));
        r.removeFromLeft(10);
        valueArea = r.removeFromRight(40);
        r.removeFromRight(8);
        slider.setBounds(r.withSizeKeepingCentre(r.getWidth(), 20));
    }
    void paint(Graphics& g) override {
        juce::Graphics::ScopedSaveState s(g);
        if (!row.playing) g.setOpacity(0.55f);
        drawAppIcon(g, row.bundleID, row.name, iconArea.withSizeKeepingCentre(22, 22).toFloat());
        g.setColour(text);
        g.setFont(fonts::sans(13.f));
        String n = row.name;
        if (n.endsWith(" Browser")) n = n.dropLastCharacters(8);
        g.drawText(n, nameArea, juce::Justification::centredLeft, true);
        g.setColour(row.muted ? dangerText : soft);
        g.setFont(fonts::mono(12.f));
        g.drawText(gainText(slider.getDb(), row.muted), valueArea, juce::Justification::centredRight, false);
    }
    app::AppRow row;

private:
    app::Core& core;
    ChevronToggle chevron;
    LetterToggle mute{"M", dangerText, dangerBg}, solo{"S", pal::altered, onAltered};
    GainSlider slider;
    juce::Rectangle<int> iconArea, nameArea, valueArea;
};

}  // namespace

// Everything inside the panel; it scrolls when it does not fit on the screen.
class Tray::Panel : public juce::Component, private juce::ChangeListener, private juce::Timer {
public:
    Panel(app::Core& c, Tray* t) : core(c), tray(t), volume(c) {
        setOpaque(false);
        addAndMakeVisible(view);
        view.setViewedComponent(&content, false);
        view.setScrollBarsShown(true, false);
        content.addAndMakeVisible(volume);
        volume.showCaption = false;
        volume.unitless = true;
        content.addAndMakeVisible(bypass);
        bypass.setButtonText({});
        bypass.onClick = [this] { core.setBypass(bypass.getToggleState()); };
        content.addAndMakeVisible(deviceHit);
        deviceHit.setAlpha(0.f);
        deviceHit.onClick = [this] { deviceMenu(); };
        content.addAndMakeVisible(pin);
        makeIconButton(pin, "M12 17v5M9 3h6l-1 6 3 4H7l3-4-1-6z", 1.8f);
        pin.onClick = [this] { if (tray) tray->setPinned(!tray->pinned); updatePin(); };
        for (auto* s : {&channels, &bands}) {
            content.addAndMakeVisible(*s);
            s->setFill(true);
            s->setFontSize(11.5f);
        }
        channels.onClick = [this](int i) { core.toggleMonitor(kChannelKeys[i]); };
        bands.onClick = [this](int i) { static const char* k[] = {"full", "lows", "lowmids", "mids", "highs", "veryhighs"}; core.toggleMonitor(k[i]); };
        content.addAndMakeVisible(chainBtn);
        chainBtn.getProperties().set("chevron", true);
        chainBtn.getProperties().set("spread", true);
        chainBtn.getProperties().set("weight", 600);
        chainBtn.onClick = [this] { chainMenu(); };
        content.addAndMakeVisible(save);
        save.onClick = [this] {
            if (current.isNotEmpty()) juce::MessageManager::callAsync([c = &core, n = current] { c->saveChain(n); });
            else if (tray) { tray->hide(true); if (tray->showWindow) tray->showWindow(); }   // naming a chain happens in the window
        };
        for (auto* b : {&open, &feedback, &about, &quit}) addAndMakeVisible(*b);
        makeIconButton(feedback, icons::message, 1.8f);
        setKind(feedback, "");
        feedback.onClick = [this] { showFeedbackMenu(feedback); };
        makeIconButton(about, icons::info, 1.8f);
        setKind(about, "");
        about.getProperties().set("textColour", int64_t(0xffaeb4bd));
        quit.getProperties().set("textColour", int64_t(0xffaeb4bd));
        open.onClick = [this] { if (!tray) return; tray->hide(true); if (tray->showWindow) tray->showWindow(); };
        about.onClick = [this] { if (!tray) return; tray->hide(true); if (tray->showAbout) tray->showAbout(); };
        quit.onClick = [this] { if (!tray) return; tray->hide(true); if (tray->quit) tray->quit(); };
        core.addChangeListener(this);
        volume.level = 0.f;
        // The approved menu bar is the mini console (docs/DESIGN.md §5); the older rows stay out of sight until removed.
        mini = std::make_unique<ConsoleView>(core);
        mini->mini = true;
        mini->onAddPlugin = [this](const String&) { if (!tray) return; tray->hide(true); if (tray->showWindow) tray->showWindow(); };
        addAndMakeVisible(*mini);
        for (juce::Component* old : std::initializer_list<juce::Component*>{&view, &feedback, &about, &pin}) old->setVisible(false);
        rebuild();
        startTimerHz(30);
    }
    std::unique_ptr<ConsoleView> mini;
    ~Panel() override {
        view.setViewedComponent(nullptr, false);
        core.removeChangeListener(this);
    }

    void wake() { if (!isTimerRunning()) startTimerHz(30); volume.wake(); }   // the timers stop while the panel is hidden

    void rebuild() {
        prefs = core.uiPrefs();
        chains = core.chainInfos();
        slots = core.slots();
        apps = core.appRows();
        current = core.currentChain();
        modified = core.chainModified();
        const auto info = core.deviceInfo();
        rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        bypass.setToggleState(core.bypass(), juce::dontSendNotification);
        bypass.setTooltip(tr("full_bypass_6273"));
        bypass.setTitle(tr("full_bypass_6273"));
        open.setButtonText(tr("open_zero_hijack_e6cc"));
        quit.setButtonText(tr("quit_3fff"));
        about.setTooltip(tr("about_zero_hijack_d62a"));
        feedback.setTooltip(tr("send_feedback_ccef"));
        deviceHit.setTooltip(tr("audio_output_and_sample_rate_111a"));
        chainBtn.setButtonText(current.isEmpty() ? tr("unsaved_chain_e20d") : current);
        chainBtn.setTooltip(tr("saved_chains_the_plug_ins_849c"));
        save.setButtonText(current.isEmpty() ? tr("save_as_ac74") : tr("save_ad0f"));
        save.setVisible(modified || current.isEmpty());
        updatePin();

        // Listening: each group keeps its selection, amber only where it alters what you hear. Same order as the window.
        channels.setItems({tr("stereo_50aa"), "Mono", "Side", "L", "R"});
        bands.setItems({tr("full_3236"), tr("lows_9a13"), tr("l_mid_05a8"), tr("mids_bec9"), tr("highs_5f24"), tr("v_high_73f4")});
        bands.setItemTips({tr("full_range_17bc"), tr("lows_9a13"), tr("low_mids_5b6a"), tr("mids_bec9"), tr("highs_5f24"), tr("very_highs_e4f7")});
        static const char* bk[] = {"", "lows", "lowmids", "mids", "highs", "veryhighs"};
        int ci = 0, bi = 0;
        for (int i = 1; i < 5; ++i) if (core.monitorChannel() == kChannelKeys[i]) ci = i;
        for (int i = 1; i < 6; ++i) if (core.monitorBand() == bk[i]) bi = i;
        channels.setSelected(ci);
        bands.setSelected(bi);
        channels.setStyle(ci ? Seg::Style::Solo : Seg::Style::Normal);
        bands.setStyle(bi ? Seg::Style::Solo : Seg::Style::Normal);
        for (auto* s : {&channels, &bands}) s->setVisible(prefs.trayFull);

        // Apps, each followed by its own plug-ins when open; then the monitor chain's plug-ins.
        const size_t nApps = prefs.trayFull ? apps.size() : 0;
        while (appItems.size() > nApps) appItems.pop_back();
        while (appItems.size() < nApps) {
            appItems.push_back(std::make_unique<AppItem>(core));
            appItems.back()->onToggle = [this](const String& key) {
                if (!openApps.erase(key)) openApps.insert(key);
                const int before = getHeight();
                rebuild();
                if (getHeight() != before && tray) tray->reposition();
            };
            content.addAndMakeVisible(*appItems.back());
        }
        std::vector<std::pair<app::SlotView, int>> wanted;   // (slot, indent)
        appPluginCount.assign(nApps, 0);
        for (size_t i = 0; i < nApps; ++i) {
            const bool isOpen = openApps.count(apps[i].key) > 0;
            appItems[i]->set(apps[i], isOpen);
            if (!isOpen) continue;
            for (auto& v : core.appSlots(apps[i].key)) { wanted.push_back({v, 28}); ++appPluginCount[i]; }
        }
        if (prefs.trayFull)
            for (auto& v : slots) wanted.push_back({v, 0});
        while (pluginItems.size() > wanted.size()) pluginItems.pop_back();
        while (pluginItems.size() < wanted.size()) { pluginItems.push_back(std::make_unique<PluginItem>(core)); content.addAndMakeVisible(*pluginItems.back()); }
        for (size_t i = 0; i < wanted.size(); ++i) { pluginItems[i]->indent = wanted[i].second; pluginItems[i]->set(wanted[i].first, rate); }

        // As tall as the content, but never taller than the screen below the menu bar.
        const int natural = layoutContent(kInnerW);
        const int screenH = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userBounds.toNearestInt().getHeight();
        const int want = natural + kFoot + 28 + 10 + (snapshotMode ? kMenuBarH + 6 : 0);
        setSize(kWidth, std::min(want, std::max(320, screenH - 40)));
        if (mini) {
            mini->preview = snapshotMode;
            mini->rebuild();
            setSize(kWidth, ConsoleView::kMiniHeight + kFoot + 28 + 10 + (snapshotMode ? kMenuBarH + 6 : 0));
        }
        resized();
        repaint();
    }

    juce::Rectangle<int> card() const { return getLocalBounds().withTrimmedTop(snapshotMode ? kMenuBarH + 6 : 0).reduced(10, 0).withTrimmedBottom(10); }

    void resized() override {
        auto r = card().reduced(14);
        auto foot = r.removeFromBottom(32);
        quit.setBounds(foot.removeFromRight(buttonWidth(quit)));
        foot.removeFromRight(8);
        about.setBounds(foot.removeFromRight(32));
        foot.removeFromRight(8);
        feedback.setBounds(foot.removeFromRight(32));
        foot.removeFromRight(8);
        open.setBounds(foot);
        footLine = r.getBottom() - 13;
        r.removeFromBottom(26);
        view.setBounds(r);
        if (mini) mini->setBounds(card().reduced(1).withTrimmedBottom(14 + 32 + 26 - 13).withTrimmedTop(1));
        // Room for the scroll bar only when there is something to scroll.
        if (layoutContent(r.getWidth()) > r.getHeight()) layoutContent(r.getWidth() - 14);
    }

    void paint(Graphics& g) override {
        const auto c = card().toFloat();
        if (snapshotMode) paintMenuBarMock(g);
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        g.fillRoundedRectangle(c.translated(0, 6), 12.f);
        panelBox(g, card(), themed(juce::Colour(0xff14161a)), ctlLine, 16.f);
        auto r = card().reduced(14);
        g.setColour(line);
        g.fillRect(r.getX(), footLine, r.getWidth(), 1);
    }

    String latencyText() const {
        const auto info = core.deviceInfo();
        const double rt = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        return fmtMs(core.totalFrames(), rt).upToLastOccurrenceOf(" ", false, false);
    }

    std::vector<std::string> titles() const {
        std::vector<std::string> out;
        out.push_back(core.statusLine().toStdString());
        out.push_back((tr("total_latency_9a16") + latencyText() + " ms").toStdString());
        out.push_back(std::string(core.bypass() ? "[x] " : "[ ] ") + "BYPASS");
        for (auto& c : chains) out.push_back((c.name == current ? "(o) " : "( ) ") + c.name.toStdString());
        for (auto& s : slots) out.push_back((s.active ? "[x] " : "[ ] ") + s.name);
        return out;
    }

    bool snapshotMode = false;

private:
    static constexpr int kWidth = 440, kFoot = 32 + 26, kMenuBarH = 24;
    static constexpr int kInnerW = kWidth - 20 - 28;   // panel width minus the card's margins and padding
    static inline const char* const kChannelKeys[] = {"stereo", "mono", "side", "left", "right"};   // as the buttons are ordered

    // The scrolling part: header, volume, apps, monitor chain, listening.
    class Content : public juce::Component {
    public:
        explicit Content(Panel& p) : owner(p) {}
        void paint(Graphics& g) override { owner.paintContent(g); }
        Panel& owner;
    };

    // Lays the rows out at a width; returns the height they need.
    int layoutContent(int w) {
        int y = 0;
        headerArea = {0, y, w, 48};
        pin.setBounds(w - 26, y + 11, 26, 26);
        bypass.setBounds(w - 26 - 6 - 34, y + 14, 34, 20);
        deviceHit.setBounds(0, y, w - 200, 48);
        y += 48 + 8;
        volumeRow = {0, y, w, 44};
        volume.setBounds(volumeRow.reduced(12, 0).withTrimmedLeft(70).withSizeKeepingCentre(volumeRow.getWidth() - 24 - 70, 30));
        y += 44;
        size_t p = 0;
        appsTop = y + 14;
        if (!appItems.empty()) {
            y += 14 + 14 + 6;
            for (size_t i = 0; i < appItems.size(); ++i) {
                appItems[i]->setBounds(0, y, w, kRowH);
                y += kRowH;
                for (int k = 0; k < appPluginCount[i]; ++k, ++p) { pluginItems[p]->setBounds(0, y, w, kPlugH); y += kPlugH + 6; }
            }
        }
        y += 14;
        chainRow = {0, y, w, 32};
        {
            auto r = chainRow;
            if (save.isVisible()) { const int sw = buttonWidth(save); save.setBounds(r.removeFromRight(sw)); r.removeFromRight(10); }
            if (modified && current.isNotEmpty()) { editedDot = r.removeFromRight(7).withSizeKeepingCentre(7, 7); r.removeFromRight(10); }
            else editedDot = {};
            chainBtn.setBounds(r.removeFromRight(156));
        }
        y += 32;
        for (; p < pluginItems.size(); ++p) { y += 8; pluginItems[p]->setBounds(0, y, w, kPlugH); y += kPlugH; }
        listenTop = y + 14;
        if (prefs.trayFull) {
            y += 14 + 14 + 6;
            channels.setBounds(0, y, w, 32);
            y += 32 + 6;
            bands.setBounds(0, y, w, 32);
            y += 32 + 4;
        }
        content.setSize(w, y);
        return y;
    }

    void paintContent(Graphics& g) {
        const int w = content.getWidth();
        // Header: status, device (opens the output menu), latency, bypass, pin.
        auto head = headerArea.withTrimmedRight(26 + 6 + 34 + 10);
        const bool running = core.running();
        g.setColour(running ? green : warn);
        g.fillEllipse(juce::Rectangle<float>(float(head.getX()), float(head.getCentreY()) - 4.f, 8.f, 8.f));
        auto lat = head.removeFromRight(110).reduced(0, 3);
        g.setColour(text);
        g.setFont(fonts::mono(20.f, 600));
        g.drawText(fmtMs(core.totalFrames(), rate), lat.removeFromTop(24), juce::Justification::bottomRight);
        g.setColour(muted);
        g.setFont(fonts::sans(11.f));
        g.drawText(tr("total_latency_115c"), lat, juce::Justification::topRight);
        auto t = head.withTrimmedLeft(18).reduced(0, 4);
        const String dev = core.statusLine();
        auto nameRow = t.removeFromTop(21);
        const int nw = std::min(nameRow.getWidth() - 16, textWidth(fonts::sans(15.f, 600), dev));
        g.setColour(text);
        g.setFont(fonts::sans(15.f, 600));
        g.drawText(dev, nameRow.withWidth(nw), juce::Justification::bottomLeft, true);
        icon(g, icons::chevron, juce::Rectangle<float>(float(nameRow.getX() + nw + 4), float(nameRow.getBottom() - 13), 11.f, 11.f), muted, 2.f);
        g.setColour(muted);
        g.setFont(fonts::mono(11.f));
        const auto info = core.deviceInfo();
        if (running)
            g.drawText(fmtRate(rate) + u8(" · ") + String(info.bufferFrames) + u8(" · ") + String(core.engine().health().late.load()) + tr("dropouts_5edc"), t, juce::Justification::topLeft, true);

        panelBox(g, volumeRow, slot, slotLine, 10.f);
        drawLabel(g, tr("volume_32ea"), volumeRow.reduced(12, 0).withWidth(70));

        if (!appItems.empty()) drawLabel(g, tr("apps_0ff1"), {2, appsTop, w, 14}, muted, juce::Justification::centredLeft, 13.f);
        drawLabel(g, tr("monitor_chain"), chainRow.withTrimmedLeft(2).withRight(chainBtn.getX() - 8), muted, juce::Justification::centredLeft, 13.f);
        if (!editedDot.isEmpty()) { g.setColour(warn); g.fillEllipse(editedDot.toFloat()); }
        if (prefs.trayFull) drawLabel(g, tr("listen_label"), {2, listenTop, w, 14});
    }

    // The menu-bar item above the panel, as production draws it (StatusItem.mm): two level bars over faint tracks, the
    // output's symbol and the total latency, white on the menu bar, no pill.
    void paintMenuBarMock(Graphics& g) {
        g.fillAll(themed(juce::Colour(0xff08090b)));
        auto bar = getLocalBounds().removeFromTop(kMenuBarH);
        g.setColour(juce::Colour(0xff232428));
        g.fillRect(bar);
        g.setColour(juce::Colours::black);
        g.fillRect(bar.removeFromBottom(1));
        const String lat = core.bypass() ? String("BYPASS") : latencyText();
        const auto titleFont = juce::FontOptions(12.f, juce::Font::bold);
        const int tw = textWidth(juce::Font(titleFont), lat);
        auto item = juce::Rectangle<int>(getWidth() - 40 - (6 + 14 + 4 + 20 + 7 + tw + 6), 1, 6 + 14 + 4 + 20 + 7 + tw + 6, 22);
        auto r = item.reduced(6, 0);
        const auto bars = r.removeFromLeft(14).withSizeKeepingCentre(14, 18).toFloat();
        const float levels[2] = {10.f / 14.f, 12.f / 14.f};
        for (int i = 0; i < 2; ++i) {
            const auto track = juce::Rectangle<float>(bars.getX() + 2.f + 6.f * float(i), bars.getY() + 2.f, 4.f, 14.f);
            g.setColour(juce::Colours::white.withAlpha(0.28f));
            g.fillRoundedRectangle(track, 1.f);
            g.setColour(juce::Colours::white);
            g.fillRoundedRectangle(track.withTop(track.getBottom() - track.getHeight() * levels[i]), 1.f);
        }
        r.removeFromLeft(4);
        {   // hifispeaker.2: two cabinets, a woofer and a tweeter each
            const auto sp = r.removeFromLeft(20).withSizeKeepingCentre(20, 16).toFloat();
            g.setColour(juce::Colours::white);
            for (int i = 0; i < 2; ++i) {
                const float x = sp.getX() + 10.f * float(i);
                g.drawRoundedRectangle(x + 0.75f, sp.getY() + 0.75f, 8.5f, 14.5f, 2.f, 1.5f);
                g.drawEllipse(x + 2.5f, sp.getY() + 7.9f, 5.f, 5.f, 1.5f);
                g.fillEllipse(x + 3.8f, sp.getY() + 3.2f, 2.4f, 2.4f);
            }
        }
        r.removeFromLeft(7);
        g.setColour(juce::Colours::white);
        g.setFont(juce::Font(titleFont));
        g.drawText(lat, r, juce::Justification::centredLeft);
    }

    void deviceMenu() {
        juce::PopupMenu m;
        m.addSectionHeader(tr("output_c3c5"));
        const auto devices = core.outputDevices();
        const String active = core.activeDevice();
        for (size_t i = 0; i < devices.size(); ++i)
            m.addItem(int(i) + 1, devices[i], true, devices[i] == active || (active.isNotEmpty() && devices[i].startsWith(active)));
        const auto rates = core.running() ? core.sampleRates() : std::vector<double>{};
        if (!rates.empty()) {
            m.addSectionHeader(tr("sample_rate_84e5"));
            for (size_t i = 0; i < rates.size(); ++i) m.addItem(kRateBase + int(i), fmtRate(rates[i]), true, rates[i] == rate);
        }
        const auto buffers = core.running() ? core.bufferSizes() : std::vector<uint32_t>{};
        if (!buffers.empty()) {
            m.addSectionHeader(tr("buffer_size_7b3e"));
            for (size_t i = 0; i < buffers.size(); ++i) m.addItem(kBufferBase + int(i), String(buffers[i]) + tr("samples_fce1"), true, buffers[i] == core.engineConfig().bufferFrames);
            m.addItem(kBufferDefault, tr("buffer_default_4d1a"), true, core.engineConfig().bufferFrames == 0);
        } else if (core.running() && core.bufferSetByDevice()) {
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

    // The saved monitor chains, as the window's selector lists them.
    void chainMenu() {
        juce::PopupMenu m;
        for (size_t i = 0; i < chains.size(); ++i) m.addItem(int(i) + 1, chains[i].name, true, chains[i].name == current);
        if (chains.empty()) m.addItem(-10, tr("no_saved_chains_yet_2234"), false);
        m.addSeparator();
        m.addItem(1000, tr("new_empty_chain_50a7"), true, current.isEmpty() && slots.empty());
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&chainBtn).withMinimumWidth(chainBtn.getWidth()), [this, names = chains](int r) {
            if (r > 0 && r <= int(names.size())) core.loadChain(names[size_t(r - 1)].name);
            else if (r == 1000) core.newChain();
        });
    }

    void updatePin() {
        const bool on = tray && tray->pinned;
        pin.getProperties().set("textColour", int64_t(on ? 0xff5cc8e6 : 0xff7f8691));
        pin.getProperties().set("iconFill", on);
        pin.setTooltip(on ? tr("pinned_stays_open_when_you_d057")
                          : tr("keep_the_panel_open_ade0"));
        pin.repaint();
    }

    void changeListenerCallback(juce::ChangeBroadcaster*) override {
        if (!isVisible()) return;
        const int before = getHeight();
        rebuild();
        if (getHeight() != before && tray) tray->reposition();
    }

    // Peak bars: apps as the driver measured them, the output after the chain and the master volume.
    // Fast attack, slow fall, like the window's meters.
    void timerCallback() override {
        if (!isShowing()) { stopTimer(); return; }
        auto pos = [](float lin) { return lin <= 0.f ? 0.f : juce::jlimit(0.f, 1.f, (20.f * std::log10(lin) + 60.f) / 60.f); };
        float out = core.engine().meters().panelOut.exchange(0.f);
        if (core.isPreview()) out = 0.45f;
        out *= core.masterDigitalGain();
        volume.setLevel(std::max(pos(out), volume.level * 0.86f));
        auto peaks = core.takeAppPeaks();
        for (auto& a : appItems) {
            if (!prefs.appLevel) { a->setLevel(-1.f); continue; }
            const auto it = peaks.find(a->row.key);
            const float v = it == peaks.end() || a->row.muted ? 0.f : it->second;
            a->setLevel(std::max(pos(v), std::max(0.f, a->level()) * 0.86f));
        }
    }

    app::Core& core;
    Tray* tray;
    app::UiPrefs prefs;
    static constexpr int kRateBase = 1000, kBufferBase = 2000, kBufferDefault = 3000;
    std::vector<app::ChainInfo> chains;
    std::vector<app::SlotView> slots;
    std::vector<app::AppRow> apps;
    std::set<String> openApps;
    std::vector<int> appPluginCount;   // plug-in rows shown under each app
    String current;
    bool modified = false;
    double rate = 48000;
    juce::Viewport view;
    Content content{*this};
    MasterVolume volume;
    juce::ToggleButton bypass;
    juce::TextButton deviceHit, pin, chainBtn, save, open, feedback, about, quit;
    Seg channels, bands;
    std::vector<std::unique_ptr<PluginItem>> pluginItems;
    std::vector<std::unique_ptr<AppItem>> appItems;
    juce::Rectangle<int> headerArea, volumeRow, chainRow, editedDot;
    int appsTop = 0, listenTop = 0, footLine = 0;
};

namespace {
class TitleTimer : public juce::Timer {
public:
    explicit TitleTimer(std::function<void()> f, int ms = 1000) : fn(std::move(f)) { startTimer(ms); }
    void timerCallback() override { fn(); }
    std::function<void()> fn;
};
}  // namespace

Tray::Tray(app::Core& c, std::function<void()> show, std::function<void()> ab, std::function<void()> q)
    : core(c), showWindow(std::move(show)), showAbout(std::move(ab)), quit(std::move(q)) {
    item = std::make_unique<platform::StatusItem>([this](int x, int y, int w, int h) { toggle(x, y, w, h); });
    panel = std::make_unique<Panel>(core, this);
    titleTimer = std::make_unique<TitleTimer>([this] {
        if (panel) item->setTitle(core.bypass() ? std::string("BYPASS") : core.uiPrefs().trayLatency ? panel->latencyText().toStdString() : std::string());
        if (core.activeDevice() != shownDevice) { shownDevice = core.activeDevice(); item->setDevice(shownDevice.toStdString()); }
        // The meter timer sleeps while the meter is off or the output is silent; this 1 Hz timer wakes it.
        if (core.uiPrefs().trayMeter && !iconTimer->isTimerRunning()) { iconIdle = 0; iconTimer->startTimer(kIconMs); }
    });
    shownDevice = core.activeDevice();
    item->setDevice(shownDevice.toStdString());
    iconTimer = std::make_unique<TitleTimer>([this] { animateIcon(); }, kIconMs);
}

// The icon's two bars are a stereo meter of the output (after the master volume). Quantised so the image only
// changes when it shows.
void Tray::animateIcon() {
    auto& m = core.engine().meters();
    const float in[2] = {m.iconL.exchange(0.f), m.iconR.exchange(0.f)};
    if (!core.uiPrefs().trayMeter) { item->setLevels(nullptr); iconTimer->stopTimer(); return; }
    const float gain = core.masterDigitalGain();
    float lv[2];
    for (int i = 0; i < 2; ++i) {
        const float v = in[i] * gain;
        const float t = v <= 0.f ? 0.f : juce::jlimit(0.f, 1.f, (20.f * std::log10(v) + 50.f) / 50.f);
        iconLevel[i] = t > iconLevel[i] ? t : iconLevel[i] * 0.8f;
        lv[i] = std::round(iconLevel[i] * 11.f) / 11.f;
    }
    item->setLevels(lv);
    // Silent for a second: stop ticking (the 1 Hz title timer starts it again).
    iconIdle = lv[0] == 0.f && lv[1] == 0.f && in[0] == 0.f && in[1] == 0.f ? iconIdle + 1 : 0;
    if (iconIdle > 1000 / kIconMs) iconTimer->stopTimer();
}

Tray::~Tray() {
    hide(true);
    panel.reset();
}

void Tray::setPinned(bool on) {
    pinned = on;
    if (!panel || !panel->isVisible()) return;
    panel->setAlwaysOnTop(on);   // pinned: stays above the windows you move across while tweaking
    if (on) item->stopWatching();
    else item->watchOutsideClicks([this] { hide(); });
}

void Tray::toggle(int x, int y, int w, int h) {
    if (panel->isOnDesktop() && panel->isVisible()) { hide(true); return; }
    anchor = {x, y, w, h};
    panel->rebuild();
    panel->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    reposition();
    panel->setVisible(true);
    panel->wake();
    juce::Process::makeForegroundProcess();
    panel->toFront(true);
    panel->setAlwaysOnTop(pinned);
    if (!pinned) item->watchOutsideClicks([this] { hide(); });
}

void Tray::reposition() {
    if (!panel) return;
    // Right-aligned under the item (as in the design), kept on screen.
    auto area = juce::Desktop::getInstance().getDisplays().getDisplayForPoint(anchor.getCentre().toFloat())->userBounds.toNearestInt();
    int x = anchor.getRight() + 40 - panel->getWidth();
    x = juce::jlimit(area.getX() + 4, area.getRight() - panel->getWidth() - 4, x);
    panel->setTopLeftPosition(x, anchor.getBottom() - 4);
}

void Tray::hide(bool evenIfPinned) {
    if (pinned && !evenIfPinned) return;
    if (item) item->stopWatching();
    if (panel && panel->isOnDesktop()) {
        panel->setVisible(false);
        panel->removeFromDesktop();
    }
}

std::vector<std::string> Tray::currentTitles() const { return panel ? panel->titles() : std::vector<std::string>(); }

void Tray::snapshot(app::Core& c, const juce::File& file) {
    // A panel that is never put on screen, drawn with the menu-bar item above it as in the design board.
    Panel p(c, nullptr);
    p.snapshotMode = true;
    p.rebuild();
    for (int i = 0; i < 12; ++i) p.mini->timerTick();
    auto img = p.createComponentSnapshot(p.getLocalBounds(), true, 2.0f);
    juce::FileOutputStream out(file);
    if (out.openedOk()) { out.setPosition(0); out.truncate(); juce::PNGImageFormat().writeImageToStream(img, out); }
}

// ================================================================== about

namespace {
class AboutContent : public juce::Component {
public:
    AboutContent() {
        addAndMakeVisible(link);
        link.setButtonText("@jorge_galician");
        link.getProperties().set("icon", icons::x);
        link.getProperties().set("iconFill", true);
        link.onClick = [] { juce::URL(kFeedbackX).launchInDefaultBrowser(); };
        addAndMakeVisible(insta);
        insta.setButtonText("@jorge.galician");
        insta.getProperties().set("icon", icons::instagram);
        insta.onClick = [] { juce::URL(kFeedbackInstagram).launchInDefaultBrowser(); };
        addAndMakeVisible(licence);
        licence.setButtonText(tr("about_licence"));
        licence.getProperties().set("icon", icons::info);
        licence.onClick = [] {
            // The licence agreement, the privacy note and the third-party notices travel inside the app.
            const auto dir = juce::File::getSpecialLocation(juce::File::currentApplicationFile).getChildFile("Contents/Resources");
            for (auto* n : {"EULA.txt", "PRIVACY.txt", "THIRD-PARTY.txt"}) dir.getChildFile(n).startAsProcess();
        };
        setSize(420, 586);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (e.y < 38 && getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), e.getNumberOfClicks() == 2);
    }
    void resized() override {
        const int w = buttonWidth(link) + 6, wi = buttonWidth(insta) + 6, x = getWidth() / 2 - (w + 8 + wi) / 2;
        link.setBounds(x, cardTop + 16 + 14 + 10 + 22 + 10, w, 32);
        insta.setBounds(x + w + 8, link.getY(), wi, 32);
        const int wl = buttonWidth(licence) + 6;
        licence.setBounds(getWidth() / 2 - wl / 2, cardTop + 16 + 14 + 10 + 22 + 10 + 32 + 10 + 16 + 16 + 14, wl, 28);
    }
    void paint(Graphics& g) override {
        g.fillAll(bg);
        auto r = getLocalBounds().withTrimmedTop(38).reduced(36, 0).withTrimmedTop(12).withTrimmedBottom(28);
        auto ic = r.removeFromTop(96).withSizeKeepingCentre(96, 96);
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.fillRoundedRectangle(ic.toFloat().translated(0, 10).expanded(6), 26.f);
        panelBox(g, ic, themed(juce::Colour(0xff15181c)), themed(juce::Colour(0xff2e333b)), 22.f);
        icon(g, icons::pulse, ic.toFloat().withSizeKeepingCentre(48.f, 48.f), green, 2.2f);
        r.removeFromTop(20);
        g.setColour(text);
        g.setFont(fonts::sans(24.f, 700));
        g.drawText("Zero Hijack", r.removeFromTop(30), juce::Justification::centred);
        r.removeFromTop(6);
        g.setColour(muted);
        g.setFont(fonts::mono(12.f));
        g.drawText(tr("version_e93a") + juce::JUCEApplication::getInstance()->getApplicationVersion(), r.removeFromTop(16), juce::Justification::centred);
        r.removeFromTop(18);
        const String blurb = tr("processes_your_system_audio_with_7f06");
        const int bh = wrappedHeight(blurb, r.getWidth(), fonts::sans(13.f)) + 4;
        wrapped(g, blurb, r.removeFromTop(bh), fonts::sans(13.f), themed(juce::Colour(0xffb4bac3)), juce::Justification::centredTop);
        r.removeFromTop(26);
        auto card = r.removeFromTop(16 + 14 + 10 + 22 + 10 + 32 + 10 + 16 + 16);
        cardTop = card.getY();
        panelBox(g, card);
        auto in = card.reduced(16);
        drawLabel(g, tr("made_by_5c74"), in.removeFromTop(14), muted, juce::Justification::centred);
        in.removeFromTop(10);
        g.setColour(text);
        g.setFont(fonts::sans(16.f, 600));
        g.drawText("Jorge Galician", in.removeFromTop(22), juce::Justification::centred);
        in.removeFromTop(10 + 32 + 10);
        g.setColour(muted);
        g.setFont(fonts::sans(12.f));
        g.drawText(tr("about_help_line"), in.removeFromTop(16), juce::Justification::centred);
        g.setColour(faint);
        g.setFont(fonts::sans(11.f));
        auto foot = r.removeFromBottom(36);
        g.drawText(tr("built_with_juce_9c45"), foot.removeFromTop(18), juce::Justification::centred);
        g.drawText(tr("about_copyright"), foot, juce::Justification::centred);
        if (link.getY() != cardTop + 16 + 14 + 10 + 22 + 10) resized();
    }

private:
    juce::TextButton link, insta, licence;
    int cardTop = 0;
};
}  // namespace

AboutWindow::AboutWindow() : juce::DocumentWindow(tr("about_zero_hijack_d62a"), bg, juce::DocumentWindow::closeButton) {
    setUsingNativeTitleBar(true);
    setContentOwned(new AboutContent(), true);
    setResizable(false, false);
    centreWithSize(getWidth(), getHeight());
}

void AboutWindow::show() {
    if (!isOnDesktop()) addToDesktop(getDesktopWindowStyleFlags());
    setVisible(true);
    platform::styleWindow(getPeer() ? getPeer()->getNativeHandle() : nullptr, pal::isLight(), pal::bg.getARGB());
    toFront(true);
    juce::Process::makeForegroundProcess();
}

}  // namespace zh::ui
