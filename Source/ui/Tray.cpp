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

constexpr int kRowH = 38;

// One saved chain: radio, name, and "edited" or its plugin count. Clicking loads it.
class ChainItem : public juce::Component {
public:
    std::function<void()> onPick;
    String name, right;
    bool on = false, rightIsState = false;
    void paint(Graphics& g) override {
        auto row = getLocalBounds();
        if (on || isMouseOver()) { g.setColour(control); g.fillRoundedRectangle(row.toFloat(), 7.f); }
        row = row.reduced(10, 0);
        auto radio = row.removeFromLeft(14).withSizeKeepingCentre(14, 14).toFloat();
        g.setColour(on ? accent : handle);
        g.drawEllipse(radio.reduced(on ? 2.f : 0.75f), on ? 4.f : 1.5f);
        row.removeFromLeft(10);
        g.setFont(rightIsState ? fonts::sans(11.f) : fonts::mono(11.f));
        g.setColour(rightIsState ? warn : faint);
        const int rw = textWidth(g.getCurrentFont(), right);
        g.drawText(right, row.removeFromRight(rw), juce::Justification::centredRight);
        g.setColour(text);
        g.setFont(fonts::sans(13.f, on ? 600 : 400));
        g.drawText(name, row.withTrimmedRight(8), juce::Justification::centredLeft, true);
    }
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseUp(const juce::MouseEvent& e) override { if (e.mouseWasClicked() && onPick) onPick(); }
};

// A plugin of the current chain: name, latency, open its editor, on / off.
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
    void set(const app::SlotView& v, double r) {
        view = v;
        rate = r;
        open.setButtonText(v.failed ? tr("Reintentar", "Retry") : tr("Abrir", "Open"));
        power.setToggleState(v.active && !v.failed, juce::dontSendNotification);
        power.setEnabled(!v.failed);
        resized();
        repaint();
    }
    void resized() override {
        auto r = getLocalBounds().reduced(10, 0);
        power.setBounds(r.removeFromRight(34).withSizeKeepingCentre(34, 20));
        r.removeFromRight(10);
        const int w = std::max(56, buttonWidth(open));
        open.setBounds(r.removeFromRight(w).withSizeKeepingCentre(w, 26));
        textRight = r.getRight() - 10;
    }
    void paint(Graphics& g) override {
        auto row = getLocalBounds().reduced(10, 0).withRight(textRight);
        const bool on = view.active && !view.failed;
        if (view.latency > 0 && on && view.latency * 1000.0 / rate >= 1.0) {
            const String lat = num(1000.0 * view.latency / rate, 0) + " ms";
            g.setColour(warnDim);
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

// An app: icon, name, mute, volume, value. The value column is wide enough for "−60,0 dB" and "+12,0 dB".
class AppItem : public juce::Component {
public:
    explicit AppItem(app::Core& c) : core(c) {
        addAndMakeVisible(mute);
        addAndMakeVisible(slider);
        mute.setButtonText({});
        setKind(mute, "ghost");
        mute.getProperties().set("iconStroke", 1.8);
        mute.onClick = [this] { core.setAppMuted(row.name, !row.muted); };
        slider.thumbPx = 12.f;
        slider.onChange = [this](float db) {
            if (row.muted) core.setAppMuted(row.name, false);
            core.setAppGain(row.name, db);
            repaint(valueArea);
        };
    }
    void set(const app::AppRow& r) {
        row = r;
        slider.setDb(r.muted ? app::Core::kAppMinDb : r.gainDb);
        slider.dimmed = !r.playing;
        mute.getProperties().set("icon", r.muted ? icons::speakerOff : icons::speaker);
        mute.getProperties().set("textColour", int64_t(r.muted ? 0xffff8a8a : 0xff9aa1ab));
        mute.setTooltip((r.muted ? tr("Quitar silencio de ", "Unmute ") : tr("Silenciar ", "Mute ")) + r.name);
        mute.repaint();
        slider.repaint();
        repaint();
    }
    void setLevel(float l) { if (l != slider.level) { slider.level = l; slider.repaint(); } }
    float level() const { return slider.level; }
    static int valueWidth() { return std::max(textWidth(fonts::mono(11.f), u8("−60,0 dB")), textWidth(fonts::mono(11.f), "+12,0 dB")) + 2; }
    void resized() override {
        auto r = getLocalBounds().reduced(10, 0);
        iconArea = r.removeFromLeft(22);
        r.removeFromLeft(8);
        nameArea = r.removeFromLeft(84);
        r.removeFromLeft(4);
        mute.setBounds(r.removeFromLeft(26).withSizeKeepingCentre(26, 26));
        r.removeFromLeft(6);
        valueArea = r.removeFromRight(valueWidth());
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
        g.setFont(fonts::mono(11.f));
        g.drawText(fmtGain(slider.getDb(), row.muted), valueArea, juce::Justification::centredRight, false);
    }
    app::AppRow row;

private:
    app::Core& core;
    juce::TextButton mute;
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
        for (auto* b : {&bypass}) { content.addAndMakeVisible(*b); b->setButtonText({}); }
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
        channels.onClick = [this](int i) { static const char* k[] = {"stereo", "mono", "left", "right", "side"}; core.toggleMonitor(k[i]); };
        bands.onClick = [this](int i) { static const char* k[] = {"full", "lows", "lowmids", "mids", "highs", "veryhighs"}; core.toggleMonitor(k[i]); };
        content.addAndMakeVisible(newChain);
        newChain.onPick = [this] { core.newChain(); };
        for (auto* b : {&open, &feedback, &about, &quit}) addAndMakeVisible(*b);
        makeIconButton(feedback, icons::message, 1.8f);
        setKind(feedback, "");
        feedback.onClick = [this] {
            juce::PopupMenu m;
            m.addSectionHeader(tr("¿Ideas o fallos? Escríbeme", "Ideas or bugs? Write to me"));
            m.addItem(1, "X  @jorge_galician");
            m.addItem(2, "Instagram  @jorge.galician");
            m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&feedback), [](int r) {
                if (r > 0) juce::URL(r == 1 ? kFeedbackX : kFeedbackInstagram).launchInDefaultBrowser();
            });
        };
        makeIconButton(about, icons::info, 1.8f);
        setKind(about, "");
        about.getProperties().set("textColour", int64_t(0xffaeb4bd));
        quit.getProperties().set("textColour", int64_t(0xffaeb4bd));
        open.onClick = [this] { if (!tray) return; tray->hide(true); if (tray->showWindow) tray->showWindow(); };
        about.onClick = [this] { if (!tray) return; tray->hide(true); if (tray->showAbout) tray->showAbout(); };
        quit.onClick = [this] { if (!tray) return; tray->hide(true); if (tray->quit) tray->quit(); };
        core.addChangeListener(this);
        volume.level = 0.f;
        rebuild();
        startTimerHz(30);
    }
    ~Panel() override {
        view.setViewedComponent(nullptr, false);
        core.removeChangeListener(this);
    }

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
        open.setButtonText(tr("Abrir Zero Hijack", "Open Zero Hijack"));
        quit.setButtonText(tr("Salir", "Quit"));
        about.setTooltip(tr("Acerca de Zero Hijack", "About Zero Hijack"));
        feedback.setTooltip(tr("Enviar comentarios", "Send feedback"));
        deviceHit.setTooltip(tr("Salida de audio", "Audio output"));
        updatePin();

        // Monitoring: each group keeps its selection, amber only where it alters what you hear.
        channels.setItems({tr("Estéreo", "Stereo"), "Mono", "L", "R", "Side"});
        bands.setItems({tr("Todo", "Full"), tr("Graves", "Lows"), tr("M-gr.", "L-mid"), tr("Medios", "Mids"), tr("Agudos", "Highs"), tr("M-ag.", "V-high")});
        bands.setItemTips({tr("Todo el rango", "Full range"), tr("Graves", "Lows"), tr("Medios-graves", "Low mids"), tr("Medios", "Mids"), tr("Agudos", "Highs"), tr("Muy agudos", "Very highs")});
        static const char* ck[] = {"", "mono", "left", "right", "side"};
        static const char* bk[] = {"", "lows", "lowmids", "mids", "highs", "veryhighs"};
        int ci = 0, bi = 0;
        for (int i = 1; i < 5; ++i) if (core.monitorChannel() == ck[i]) ci = i;
        for (int i = 1; i < 6; ++i) if (core.monitorBand() == bk[i]) bi = i;
        channels.setSelected(ci);
        bands.setSelected(bi);
        channels.setStyle(ci ? Seg::Style::Solo : Seg::Style::Normal);
        bands.setStyle(bi ? Seg::Style::Solo : Seg::Style::Normal);
        for (auto* s : {&channels, &bands}) s->setVisible(prefs.trayFull);

        // Chains.
        while (chainItems.size() > chains.size()) chainItems.pop_back();
        while (chainItems.size() < chains.size()) { chainItems.push_back(std::make_unique<ChainItem>()); content.addAndMakeVisible(*chainItems.back()); }
        for (size_t i = 0; i < chains.size(); ++i) {
            auto& it = *chainItems[i];
            it.name = chains[i].name;
            it.on = chains[i].name == current;
            it.rightIsState = it.on && modified;
            it.right = it.rightIsState ? tr("con cambios", "edited") : String(chains[i].plugins);
            const String n = chains[i].name;
            it.onPick = [this, n] { core.loadChain(n); };
            it.repaint();
        }
        newChain.name = tr("Nueva cadena vacía", "New empty chain");
        newChain.on = current.isEmpty() && slots.empty();
        newChain.right = {};

        // Plugins and apps.
        const size_t nSlots = prefs.trayFull ? slots.size() : 0, nApps = prefs.trayFull ? apps.size() : 0;
        while (pluginItems.size() > nSlots) pluginItems.pop_back();
        while (pluginItems.size() < nSlots) { pluginItems.push_back(std::make_unique<PluginItem>(core)); content.addAndMakeVisible(*pluginItems.back()); }
        for (size_t i = 0; i < nSlots; ++i) pluginItems[i]->set(slots[i], rate);
        while (appItems.size() > nApps) appItems.pop_back();
        while (appItems.size() < nApps) { appItems.push_back(std::make_unique<AppItem>(core)); content.addAndMakeVisible(*appItems.back()); }
        for (size_t i = 0; i < nApps; ++i) appItems[i]->set(apps[i]);

        // As tall as the content, but never taller than the screen below the menu bar.
        const int natural = layoutContent(kInnerW);
        const int screenH = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userBounds.toNearestInt().getHeight();
        const int want = natural + kFoot + 28 + (snapshotMode ? 38 : 0);
        setSize(380, std::min(want, std::max(320, screenH - 40)));
        resized();
        repaint();
    }

    juce::Rectangle<int> card() const { return getLocalBounds().withTrimmedTop(snapshotMode ? 38 : 0).reduced(10, 0).withTrimmedBottom(10); }

    void resized() override {
        auto r = card().reduced(14);
        auto foot = r.removeFromBottom(32);
        quit.setBounds(foot.removeFromRight(buttonWidth(quit)));
        foot.removeFromRight(8);
        about.setBounds(foot.removeFromRight(32));
        foot.removeFromRight(4);
        feedback.setBounds(foot.removeFromRight(32));
        foot.removeFromRight(8);
        open.setBounds(foot);
        footLine = r.getBottom() - 13;
        r.removeFromBottom(26);
        view.setBounds(r);
        // Room for the scroll bar only when there is something to scroll.
        if (layoutContent(r.getWidth()) > r.getHeight()) layoutContent(r.getWidth() - 14);
    }

    void paint(Graphics& g) override {
        const auto c = card().toFloat();
        if (snapshotMode) paintMenuBarMock(g);
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        g.fillRoundedRectangle(c.translated(0, 6), 12.f);
        panelBox(g, card(), juce::Colour(0xff14161a), ctlLine, 12.f);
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
        out.push_back((tr("Latencia total: ", "Total latency: ") + latencyText() + " ms").toStdString());
        out.push_back(std::string(core.bypass() ? "[x] " : "[ ] ") + "BYPASS");
        for (auto& c : chains) out.push_back((c.name == current ? "(o) " : "( ) ") + c.name.toStdString());
        for (auto& s : slots) out.push_back((s.active ? "[x] " : "[ ] ") + s.name);
        return out;
    }

    bool snapshotMode = false;

private:
    static constexpr int kFoot = 32 + 26;
    static constexpr int kInnerW = 380 - 20 - 28;   // panel width minus the card's margins and padding

    // The scrolling part: header, volume, bypass, chains, plugins, apps, monitoring.
    class Content : public juce::Component {
    public:
        explicit Content(Panel& p) : owner(p) {}
        void paint(Graphics& g) override { owner.paintContent(g); }
        Panel& owner;
    };

    // Lays the rows out at a width; returns the height they need.
    int layoutContent(int w) {
        int y = 0;
        headerArea = {0, y, w, 40};
        pin.setBounds(w - 28, y + 6, 28, 28);
        deviceHit.setBounds(0, y, w - 160, 40);
        y += 40 + 12;
        volumeRow = {0, y, w, 44};
        volume.setBounds(volumeRow.reduced(12, 0).withTrimmedLeft(70).withSizeKeepingCentre(volumeRow.getWidth() - 24 - 70, 30));
        y += 44 + 8;
        bypassRow = {0, y, w, 44};
        bypass.setBounds(bypassRow.reduced(12, 0).removeFromRight(34).withSizeKeepingCentre(34, 20));
        y += 44 + 12;
        chainsTop = y;
        y += 18;
        for (auto& c : chainItems) { c->setBounds(0, y, w, kRowH); y += kRowH; }
        newChain.setBounds(0, y, w, kRowH);
        y += kRowH + 12;
        pluginsTop = y;
        if (!pluginItems.empty()) {
            y += 18;
            for (auto& p : pluginItems) { p->setBounds(0, y, w, kRowH); y += kRowH; }
            y += 12;
        }
        appsTop = y;
        if (!appItems.empty()) {
            y += 18;
            for (auto& a : appItems) { a->setBounds(0, y, w, kRowH); y += kRowH; }
            y += 12;
        }
        listenTop = y;
        if (prefs.trayFull) {
            y += 20;
            channels.setBounds(0, y, w, 34);
            y += 34 + 6;
            bands.setBounds(0, y, w, 34);
            y += 34 + 4;
        }
        content.setSize(w, y);
        return y;
    }

    void paintContent(Graphics& g) {
        const int w = content.getWidth();
        // Header: status, device (opens the output menu), latency, pin.
        auto head = headerArea.withTrimmedRight(36);
        const bool running = core.running();
        g.setColour(running ? green : warn);
        g.fillEllipse(juce::Rectangle<float>(float(head.getX()), float(head.getCentreY()) - 4.f, 8.f, 8.f));
        auto lat = head.removeFromRight(110);
        const double total = core.totalFrames();
        g.setColour(text);
        g.setFont(fonts::mono(20.f, 600));
        g.drawText(fmtMs(total, rate), lat.removeFromTop(24), juce::Justification::bottomRight);
        g.setColour(muted);
        g.setFont(fonts::sans(11.f));
        g.drawText(tr("latencia total", "total latency"), lat, juce::Justification::topRight);
        auto t = head.withTrimmedLeft(18);
        const String dev = core.statusLine();
        auto nameRow = t.removeFromTop(21);
        const int nw = std::min(nameRow.getWidth() - 16, textWidth(fonts::sans(14.f, 600), dev));
        g.setColour(text);
        g.setFont(fonts::sans(14.f, 600));
        g.drawText(dev, nameRow.withWidth(nw), juce::Justification::bottomLeft, true);
        icon(g, icons::chevron, juce::Rectangle<float>(float(nameRow.getX() + nw + 3), float(nameRow.getBottom() - 13), 11.f, 11.f), muted, 2.f);
        g.setColour(muted);
        g.setFont(fonts::mono(11.f));
        const auto info = core.deviceInfo();
        if (running)
            g.drawText(fmtRate(rate) + u8(" · ") + String(info.bufferFrames) + u8(" · ") + String(core.engine().health().late.load()) + tr(" cortes", " dropouts"), t, juce::Justification::topLeft, true);

        // Volume and bypass rows.
        panelBox(g, volumeRow, control, line, 9.f);
        drawLabel(g, tr("Volumen", "Volume"), volumeRow.reduced(12, 0).withWidth(70));
        panelBox(g, bypassRow, control, line, 9.f);
        g.setColour(core.bypass() ? warn : text);
        g.setFont(fonts::sans(13.f, 600).withExtraKerningFactor(0.04f));
        g.drawText(tr("BYPASS TOTAL", "FULL BYPASS"), bypassRow.reduced(12, 0), juce::Justification::centredLeft);

        drawLabel(g, tr("Cadena", "Chain"), {2, chainsTop, w, 14});
        if (!pluginItems.empty()) drawLabel(g, "Plugins", {2, pluginsTop, w, 14});
        if (!appItems.empty()) drawLabel(g, tr("Aplicaciones", "Apps"), {2, appsTop, w, 14});
        if (prefs.trayFull) drawLabel(g, tr("Escucha", "Monitor"), {2, listenTop, w, 14});
    }

    void paintMenuBarMock(Graphics& g) {
        g.fillAll(juce::Colour(0xff07080a));
        const String lat = latencyText();
        const int w = 18 + 6 + textWidth(fonts::mono(12.f, 600), lat) + 16;
        auto m = juce::Rectangle<int>(getWidth() - 50 - w, 10, w, 22);
        g.setColour(ctlLine);
        g.fillRoundedRectangle(m.toFloat(), 5.f);
        g.setColour(text);
        const float hh[5] = {5, 11, 15, 10, 6};
        for (int i = 0; i < 5; ++i) g.fillRoundedRectangle(float(m.getX() + 8) + i * 3.4f, float(m.getCentreY()) - hh[i] / 2, 2.2f, hh[i], 1.1f);
        g.setFont(fonts::mono(12.f, 600));
        g.drawText(lat, m.withTrimmedLeft(30), juce::Justification::centredLeft);
    }

    void deviceMenu() {
        juce::PopupMenu m;
        m.addSectionHeader(tr("Salida", "Output"));
        const auto devices = core.outputDevices();
        const String active = core.activeDevice();
        for (size_t i = 0; i < devices.size(); ++i)
            m.addItem(int(i) + 1, devices[i], true, devices[i] == active || (active.isNotEmpty() && devices[i].startsWith(active)));
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&deviceHit), [this, devices](int r) {
            if (r > 0 && r <= int(devices.size())) core.setOutputDevice(devices[size_t(r - 1)]);
        });
    }

    void updatePin() {
        const bool on = tray && tray->pinned;
        pin.getProperties().set("textColour", int64_t(on ? 0xff5cc8e6 : 0xff7f8691));
        pin.getProperties().set("iconFill", on);
        pin.setTooltip(on ? tr("Fijado: no se cierra al hacer clic fuera", "Pinned: stays open when you click elsewhere")
                          : tr("Fijar el panel abierto", "Keep the panel open"));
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
        if (!isShowing()) return;
        auto pos = [](float lin) { return lin <= 0.f ? 0.f : juce::jlimit(0.f, 1.f, (20.f * std::log10(lin) + 60.f) / 60.f); };
        float out = core.engine().meters().panelOut.exchange(0.f);
        if (core.isPreview()) out = 0.45f;
        out = core.masterMuted() ? 0.f : out * juce::Decibels::decibelsToGain(app::Core::volumeDb(core.masterVolume()), -1000.f);
        volume.setLevel(std::max(pos(out), volume.level * 0.86f));
        auto peaks = core.takeAppPeaks();
        for (auto& a : appItems) {
            if (!prefs.appLevel) { a->setLevel(-1.f); continue; }
            const auto it = peaks.find(a->row.name);
            const float v = it == peaks.end() || a->row.muted ? 0.f : it->second;
            a->setLevel(std::max(pos(v), std::max(0.f, a->level()) * 0.86f));
        }
    }

    app::Core& core;
    Tray* tray;
    app::UiPrefs prefs;
    std::vector<app::ChainInfo> chains;
    std::vector<app::SlotView> slots;
    std::vector<app::AppRow> apps;
    String current;
    bool modified = false;
    double rate = 48000;
    juce::Viewport view;
    Content content{*this};
    MasterVolume volume;
    juce::ToggleButton bypass;
    juce::TextButton deviceHit, pin, open, feedback, about, quit;
    Seg channels, bands;
    ChainItem newChain;
    std::vector<std::unique_ptr<ChainItem>> chainItems;
    std::vector<std::unique_ptr<PluginItem>> pluginItems;
    std::vector<std::unique_ptr<AppItem>> appItems;
    juce::Rectangle<int> headerArea, volumeRow, bypassRow;
    int chainsTop = 0, pluginsTop = 0, appsTop = 0, listenTop = 0, footLine = 0;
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
    });
    shownDevice = core.activeDevice();
    item->setDevice(shownDevice.toStdString());
    iconTimer = std::make_unique<TitleTimer>([this] { animateIcon(); }, 50);
}

// The icon's two bars are a stereo meter of the output (after the master volume). Quantised so the image only
// changes when it shows.
void Tray::animateIcon() {
    auto& m = core.engine().meters();
    const float in[2] = {m.iconL.exchange(0.f), m.iconR.exchange(0.f)};
    if (!core.uiPrefs().trayMeter) { item->setLevels(nullptr); return; }
    const float gain = core.masterMuted() ? 0.f : juce::Decibels::decibelsToGain(app::Core::volumeDb(core.masterVolume()), -1000.f);
    float lv[2];
    for (int i = 0; i < 2; ++i) {
        const float v = in[i] * gain;
        const float t = v <= 0.f ? 0.f : juce::jlimit(0.f, 1.f, (20.f * std::log10(v) + 50.f) / 50.f);
        iconLevel[i] = t > iconLevel[i] ? t : iconLevel[i] * 0.8f;
        lv[i] = std::round(iconLevel[i] * 11.f) / 11.f;
    }
    item->setLevels(lv);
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
        setSize(420, 586);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (e.y < 38 && getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), e.getNumberOfClicks() == 2);
    }
    void resized() override {
        const int w = buttonWidth(link) + 6, wi = buttonWidth(insta) + 6, x = getWidth() / 2 - (w + 8 + wi) / 2;
        link.setBounds(x, cardTop + 16 + 14 + 10 + 22 + 10, w, 32);
        insta.setBounds(x + w + 8, link.getY(), wi, 32);
    }
    void paint(Graphics& g) override {
        g.fillAll(bg);
        auto r = getLocalBounds().withTrimmedTop(38).reduced(36, 0).withTrimmedTop(12).withTrimmedBottom(28);
        auto ic = r.removeFromTop(96).withSizeKeepingCentre(96, 96);
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.fillRoundedRectangle(ic.toFloat().translated(0, 10).expanded(6), 26.f);
        panelBox(g, ic, juce::Colour(0xff15181c), juce::Colour(0xff2e333b), 22.f);
        icon(g, icons::pulse, ic.toFloat().withSizeKeepingCentre(48.f, 48.f), green, 2.2f);
        r.removeFromTop(20);
        g.setColour(text);
        g.setFont(fonts::sans(24.f, 700));
        g.drawText("Zero Hijack", r.removeFromTop(30), juce::Justification::centred);
        r.removeFromTop(6);
        g.setColour(muted);
        g.setFont(fonts::mono(12.f));
        g.drawText(tr("Versión ", "Version ") + juce::JUCEApplication::getInstance()->getApplicationVersion(), r.removeFromTop(16), juce::Justification::centred);
        r.removeFromTop(18);
        const String blurb = tr("Procesa el audio del sistema con tus plugins antes de que llegue a tus monitores, con la menor latencia posible.",
                                "Processes your system audio with your plug-ins before it reaches your monitors, with the lowest possible latency.");
        const int bh = wrappedHeight(blurb, r.getWidth(), fonts::sans(13.f)) + 4;
        wrapped(g, blurb, r.removeFromTop(bh), fonts::sans(13.f), juce::Colour(0xffb4bac3), juce::Justification::centredTop);
        r.removeFromTop(26);
        auto card = r.removeFromTop(16 + 14 + 10 + 22 + 10 + 32 + 10 + 16 + 16);
        cardTop = card.getY();
        panelBox(g, card);
        auto in = card.reduced(16);
        drawLabel(g, tr("Creado por", "Made by"), in.removeFromTop(14), muted, juce::Justification::centred);
        in.removeFromTop(10);
        g.setColour(text);
        g.setFont(fonts::sans(16.f, 600));
        g.drawText("Jorge Galician", in.removeFromTop(22), juce::Justification::centred);
        in.removeFromTop(10 + 32 + 10);
        g.setColour(muted);
        g.setFont(fonts::sans(12.f));
        g.drawText(tr("¿Ideas o fallos? Escríbeme", "Ideas or bugs? Write to me"), in.removeFromTop(16), juce::Justification::centred);
        g.setColour(faint);
        g.setFont(fonts::sans(11.f));
        auto foot = r.removeFromBottom(36);
        g.drawText(tr("Construido con JUCE", "Built with JUCE"), foot.removeFromTop(18), juce::Justification::centred);
        g.drawText(tr("© 2026 Jorge Galician · Todos los derechos reservados", "© 2026 Jorge Galician · All rights reserved"), foot, juce::Justification::centred);
        if (link.getY() != cardTop + 16 + 14 + 10 + 22 + 10) resized();
    }

private:
    juce::TextButton link, insta;
    int cardTop = 0;
};
}  // namespace

AboutWindow::AboutWindow() : juce::DocumentWindow(tr("Acerca de Zero Hijack", "About Zero Hijack"), bg, juce::DocumentWindow::closeButton) {
    setUsingNativeTitleBar(true);
    setContentOwned(new AboutContent(), true);
    setResizable(false, false);
    centreWithSize(getWidth(), getHeight());
}

void AboutWindow::show() {
    setVisible(true);
    platform::styleWindow(getPeer() ? getPeer()->getNativeHandle() : nullptr);
    toFront(true);
    juce::Process::makeForegroundProcess();
}

}  // namespace zh::ui
