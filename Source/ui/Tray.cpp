#include "Panels.h"
#include "Views.h"

#include "platform/Platform.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

// ================================================================== menu-bar panel

class Tray::Panel : public juce::Component, private juce::ChangeListener {
public:
    Panel(app::Core& c, Tray* t) : core(c), tray(t) {
        setOpaque(false);
        addAndMakeVisible(bypass);
        bypass.setButtonText({});
        bypass.onClick = [this] { core.setBypass(bypass.getToggleState()); };
        addAndMakeVisible(listen);
        listen.setFill(true);
        listen.setFontSize(12.f);
        listen.onClick = [this](int i) { static const char* k[] = {"stereo", "mono", "left", "right", "side"}; core.toggleMonitor(k[i]); };
        for (auto* b : {&open, &about, &quit}) addAndMakeVisible(*b);
        makeIconButton(about, icons::info, 1.8f);
        setKind(about, "");
        about.getProperties().set("textColour", int64_t(0xffaeb4bd));
        quit.getProperties().set("textColour", int64_t(0xffaeb4bd));
        open.onClick = [this] { if (!tray) return; tray->hide(); if (tray->showWindow) tray->showWindow(); };
        about.onClick = [this] { if (!tray) return; tray->hide(); if (tray->showAbout) tray->showAbout(); };
        quit.onClick = [this] { if (!tray) return; tray->hide(); if (tray->quit) tray->quit(); };
        core.addChangeListener(this);
        rebuild();
    }
    ~Panel() override { core.removeChangeListener(this); }

    void rebuild() {
        prefs = core.uiPrefs();
        chains = core.chainInfos();
        slots = core.slots();
        apps.clear();
        for (auto& r : core.appRows()) if (r.pinned) apps.push_back(r);
        current = core.currentChain();
        modified = core.chainModified();
        bypass.setToggleState(core.bypass(), juce::dontSendNotification);
        open.setButtonText(tr("Abrir Zero Hijack", "Open Zero Hijack"));
        quit.setButtonText(tr("Salir", "Quit"));
        about.setTooltip(tr("Acerca de Zero Hijack", "About Zero Hijack"));
        listen.setItems({tr("Estéreo", "Stereo"), "Mono", "L", "R", "Side"});
        const auto ch = core.monitorChannel();
        static const char* k[] = {"", "mono", "left", "right", "side"};
        int sel = 0;
        for (int i = 1; i < 5; ++i) if (ch == k[i]) sel = i;
        listen.setSelected(sel);
        listen.setStyle(sel ? Seg::Style::Solo : Seg::Style::Normal);
        listen.setVisible(prefs.trayFull);

        // Per-item controls.
        while (slotSwitches.size() > (prefs.trayFull ? slots.size() : 0)) slotSwitches.pop_back();
        while (slotSwitches.size() < (prefs.trayFull ? slots.size() : 0)) { slotSwitches.push_back(std::make_unique<juce::ToggleButton>()); addAndMakeVisible(*slotSwitches.back()); }
        for (size_t i = 0; i < slotSwitches.size(); ++i) {
            const int id = slots[i].id;
            slotSwitches[i]->setToggleState(slots[i].active && !slots[i].failed, juce::dontSendNotification);
            slotSwitches[i]->setEnabled(!slots[i].failed);
            slotSwitches[i]->onClick = [this, id, i] { core.setActive(id, slotSwitches[i]->getToggleState()); };
        }
        const size_t nApps = prefs.trayFull ? apps.size() : 0;
        while (sliders.size() > nApps) sliders.pop_back();
        while (sliders.size() < nApps) { sliders.push_back(std::make_unique<GainSlider>()); addAndMakeVisible(*sliders.back()); }
        for (size_t i = 0; i < nApps; ++i) {
            const String name = apps[i].name;
            sliders[i]->thumbPx = 12.f;
            sliders[i]->setDb(apps[i].muted ? app::Core::kAppMinDb : apps[i].gainDb);
            sliders[i]->dimmed = !apps[i].playing;
            sliders[i]->onChange = [this, name](float db) { core.setAppGain(name, db); };
        }
        setSize(380, preferredHeight());
        resized();
        repaint();
    }

    int preferredHeight() const {
        int h = 14 + 40 + 12 + 44 + 12;   // panel padding, header, bypass
        h += 18 + std::max<int>(1, int(chains.size())) * 38 + 12;
        if (prefs.trayFull) {
            if (!slots.empty()) h += 18 + int(slots.size()) * 38 + 12;
            if (!apps.empty()) h += 18 + int(apps.size()) * 38 + 12;
            h += 20 + 34 + 12;
        }
        h += 13 + 32 + 14 + 10;
        return h + (snapshotMode ? 38 : 0);
    }

    juce::Rectangle<int> card() const { return getLocalBounds().withTrimmedTop(snapshotMode ? 38 : 0).reduced(10, 0).withTrimmedBottom(10); }

    void resized() override {
        auto r = card().reduced(14);
        r.removeFromTop(40 + 12);
        bypassRow = r.removeFromTop(44);
        bypass.setBounds(bypassRow.reduced(12, 0).removeFromRight(34).withSizeKeepingCentre(34, 20));
        r.removeFromTop(12);
        chainsTop = r.getY();
        r.removeFromTop(18 + std::max<int>(1, int(chains.size())) * 38 + 12);
        pluginsTop = r.getY();
        if (prefs.trayFull && !slots.empty()) {
            auto list = r.removeFromTop(18 + int(slots.size()) * 38 + 12).withTrimmedTop(18);
            for (auto& s : slotSwitches) s->setBounds(list.removeFromTop(38).reduced(10, 0).removeFromRight(34).withSizeKeepingCentre(34, 20));
        }
        appsTop = r.getY();
        if (prefs.trayFull && !apps.empty()) {
            auto list = r.removeFromTop(18 + int(apps.size()) * 38 + 12).withTrimmedTop(18);
            for (auto& s : sliders) {
                auto row = list.removeFromTop(38).reduced(10, 0);
                row.removeFromLeft(22 + 10 + 92 + 10);
                row.removeFromRight(52 + 10);
                s->setBounds(row.withSizeKeepingCentre(row.getWidth(), 20));
            }
        }
        listenTop = r.getY();
        if (prefs.trayFull) {
            r.removeFromTop(20);
            listen.setBounds(r.removeFromTop(34));
            r.removeFromTop(12);
        }
        auto foot = card().reduced(14).removeFromBottom(32);
        quit.setBounds(foot.removeFromRight(buttonWidth(quit)));
        foot.removeFromRight(8);
        about.setBounds(foot.removeFromRight(32));
        foot.removeFromRight(8);
        open.setBounds(foot);
        footLine = card().reduced(14).getBottom() - 32 - 13;
    }

    void paint(Graphics& g) override {
        const auto c = card().toFloat();
        if (snapshotMode) {
            g.fillAll(juce::Colour(0xff07080a));
            // The menu-bar item as it looks above the panel.
            const String lat = latencyText();
            const int w = 18 + 6 + textWidth(fonts::mono(12.f, 600), lat) + 16;
            auto m = juce::Rectangle<int>(getWidth() - 50 - w, 10, w, 22);
            g.setColour(ctlLine);
            g.fillRoundedRectangle(m.toFloat(), 5.f);
            g.setColour(text);
            for (int i = 0; i < 5; ++i) {
                const float hh[5] = {5, 11, 15, 10, 6};
                g.fillRoundedRectangle(float(m.getX() + 8) + i * 3.4f, float(m.getCentreY()) - hh[i] / 2, 2.2f, hh[i], 1.1f);
            }
            g.setFont(fonts::mono(12.f, 600));
            g.drawText(lat, m.withTrimmedLeft(30), juce::Justification::centredLeft);
        }
        g.setColour(juce::Colours::black.withAlpha(0.35f));
        g.fillRoundedRectangle(c.translated(0, 6), 12.f);
        panelBox(g, card(), juce::Colour(0xff14161a), ctlLine, 12.f);
        auto r = card().reduced(14);

        // Header.
        auto head = r.removeFromTop(40);
        const auto info = core.deviceInfo();
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        const bool running = core.running();
        g.setColour(running ? green : warn);
        g.fillEllipse(juce::Rectangle<float>(float(head.getX()), float(head.getCentreY()) - 4.f, 8.f, 8.f));
        auto lat = head.removeFromRight(120);
        const double total = core.totalLatencySamples() + core.driverAddedFrames();
        const bool high = total * 1000.0 / rate >= 3.0;
        g.setColour(high ? warn : text);
        g.setFont(fonts::mono(20.f, 600));
        g.drawText(fmtMs(total, rate), lat.removeFromTop(24), juce::Justification::bottomRight);
        g.setColour(muted);
        g.setFont(fonts::sans(11.f));
        g.drawText(tr("latencia añadida", "added latency"), lat, juce::Justification::topRight);
        auto t = head.withTrimmedLeft(18);
        g.setColour(text);
        g.setFont(fonts::sans(14.f, 600));
        g.drawText(core.statusLine(), t.removeFromTop(21), juce::Justification::bottomLeft, true);
        g.setColour(muted);
        g.setFont(fonts::mono(11.f));
        const auto late = core.engine().health().late.load();
        if (running)
            g.drawText(fmtRate(rate) + u8(" · ") + String(info.bufferFrames) + u8(" · ") + String(late) + tr(" cortes", " dropouts"), t, juce::Justification::topLeft, true);

        // Bypass.
        panelBox(g, bypassRow, control, line, 9.f);
        g.setColour(core.bypass() ? warn : text);
        g.setFont(fonts::sans(13.f, 600).withExtraKerningFactor(0.04f));
        g.drawText(tr("BYPASS TOTAL", "FULL BYPASS"), bypassRow.reduced(12, 0), juce::Justification::centredLeft);

        auto item = [&](int y, bool highlight) {
            auto row = juce::Rectangle<int>(r.getX(), y, r.getWidth(), 38);
            if (highlight) { g.setColour(control); g.fillRoundedRectangle(row.toFloat(), 7.f); }
            return row.reduced(10, 0);
        };

        // Chains.
        drawLabel(g, tr("Cadena", "Chain"), {r.getX() + 2, chainsTop, r.getWidth(), 14});
        chainRects.clear();
        int y = chainsTop + 18;
        if (chains.empty()) {
            auto row = item(y, false);
            g.setColour(faint);
            g.setFont(fonts::sans(13.f));
            g.drawText(tr("Aún no hay cadenas guardadas", "No saved chains yet"), row, juce::Justification::centredLeft);
        }
        for (auto& ch : chains) {
            const bool on = ch.name == current;
            auto row = item(y, on);
            chainRects.push_back({ch.name, juce::Rectangle<int>(r.getX(), y, r.getWidth(), 38)});
            auto radio = row.removeFromLeft(14).withSizeKeepingCentre(14, 14).toFloat();
            g.setColour(on ? accent : handle);
            g.drawEllipse(radio.reduced(on ? 2.f : 0.75f), on ? 4.f : 1.5f);
            row.removeFromLeft(10);
            const String right = on && modified ? tr("con cambios", "edited") : String(ch.plugins);
            g.setFont(on && modified ? fonts::sans(11.f) : fonts::mono(11.f));
            g.setColour(on && modified ? warn : faint);
            const int rw = textWidth(g.getCurrentFont(), right);
            g.drawText(right, row.removeFromRight(rw), juce::Justification::centredRight);
            g.setColour(text);
            g.setFont(fonts::sans(13.f, on ? 600 : 400));
            g.drawText(ch.name, row.withTrimmedRight(8), juce::Justification::centredLeft, true);
            y += 38;
        }

        if (prefs.trayFull && !slots.empty()) {
            drawLabel(g, "Plugins", {r.getX() + 2, pluginsTop, r.getWidth(), 14});
            y = pluginsTop + 18;
            for (auto& s : slots) {
                auto row = item(y, false).withTrimmedRight(44);
                const bool on = s.active && !s.failed;
                g.setColour(on ? text : muted);
                g.setFont(fonts::sans(13.f));
                const String n = u8(s.name);
                const int nw = std::min(row.getWidth(), textWidth(fonts::sans(13.f), n));
                g.drawText(n, row.removeFromLeft(nw), juce::Justification::centredLeft, true);
                if (s.latency > 0 && on && s.latency * 1000.0 / rate >= 1.0) {
                    g.setColour(warnDim);
                    g.setFont(fonts::mono(11.f));
                    g.drawText(u8(" ") + num(1000.0 * s.latency / rate, 0) + " ms", row, juce::Justification::centredLeft, true);
                }
                y += 38;
            }
        }
        if (prefs.trayFull && !apps.empty()) {
            drawLabel(g, tr("Aplicaciones fijadas", "Pinned apps"), {r.getX() + 2, appsTop, r.getWidth(), 14});
            y = appsTop + 18;
            for (size_t i = 0; i < apps.size(); ++i) {
                auto row = item(y, false);
                juce::Graphics::ScopedSaveState s(g);
                if (!apps[i].playing) g.setOpacity(0.55f);
                drawAppIcon(g, apps[i].bundleID, apps[i].name, row.removeFromLeft(22).withSizeKeepingCentre(22, 22).toFloat());
                row.removeFromLeft(10);
                g.setColour(text);
                g.setFont(fonts::sans(13.f));
                String n = apps[i].name;
                if (n.endsWith(" Browser")) n = n.dropLastCharacters(8);
                g.drawText(n, row.removeFromLeft(92), juce::Justification::centredLeft, true);
                g.setColour(soft);
                g.setFont(fonts::mono(11.f));
                g.drawText(fmtGain(sliders.size() > i ? sliders[i]->getDb() : apps[i].gainDb, apps[i].muted), row.removeFromRight(52), juce::Justification::centredRight);
                y += 38;
            }
        }
        if (prefs.trayFull) drawLabel(g, tr("Escucha", "Monitor"), {r.getX() + 2, listenTop, r.getWidth(), 14});

        g.setColour(line);
        g.fillRect(r.getX(), footLine, r.getWidth(), 1);
    }

    void mouseUp(const juce::MouseEvent& e) override {
        for (auto& [name, rect] : chainRects)
            if (rect.contains(e.getPosition())) core.loadChain(name);
    }

    String latencyText() const {
        const auto info = core.deviceInfo();
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        return fmtMs(core.totalLatencySamples() + core.driverAddedFrames(), rate).upToLastOccurrenceOf(" ", false, false);
    }

    std::vector<std::string> titles() const {
        std::vector<std::string> out;
        out.push_back(core.statusLine().toStdString());
        out.push_back((tr("Latencia añadida: ", "Added latency: ") + latencyText() + " ms").toStdString());
        out.push_back(std::string(core.bypass() ? "[x] " : "[ ] ") + "BYPASS");
        for (auto& c : chains) out.push_back((c.name == current ? "(o) " : "( ) ") + c.name.toStdString());
        for (auto& s : slots) out.push_back((s.active ? "[x] " : "[ ] ") + s.name);
        return out;
    }

    bool snapshotMode = false;

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override {
        if (!isVisible()) return;
        const int before = getHeight();
        rebuild();
        if (getHeight() != before && tray) tray->reposition();
    }

    app::Core& core;
    Tray* tray;
    app::UiPrefs prefs;
    std::vector<app::ChainInfo> chains;
    std::vector<app::SlotView> slots;
    std::vector<app::AppRow> apps;
    String current;
    bool modified = false;
    juce::ToggleButton bypass;
    Seg listen;
    juce::TextButton open, about, quit;
    std::vector<std::unique_ptr<juce::ToggleButton>> slotSwitches;
    std::vector<std::unique_ptr<GainSlider>> sliders;
    std::vector<std::pair<String, juce::Rectangle<int>>> chainRects;
    juce::Rectangle<int> bypassRow;
    int chainsTop = 0, pluginsTop = 0, appsTop = 0, listenTop = 0, footLine = 0;
};

namespace {
class TitleTimer : public juce::Timer {
public:
    explicit TitleTimer(std::function<void()> f) : fn(std::move(f)) { startTimer(1000); }
    void timerCallback() override { fn(); }
    std::function<void()> fn;
};
}  // namespace

Tray::Tray(app::Core& c, std::function<void()> show, std::function<void()> ab, std::function<void()> q)
    : core(c), showWindow(std::move(show)), showAbout(std::move(ab)), quit(std::move(q)) {
    item = std::make_unique<platform::StatusItem>([this](int x, int y, int w, int h) { toggle(x, y, w, h); });
    panel = std::make_unique<Panel>(core, this);
    titleTimer = std::make_unique<TitleTimer>([this] {
        if (panel) item->setTitle(core.bypass() ? std::string("BYPASS") : panel->latencyText().toStdString());
    });
}

Tray::~Tray() {
    hide();
    panel.reset();
}

void Tray::toggle(int x, int y, int w, int h) {
    if (panel->isOnDesktop() && panel->isVisible()) { hide(); return; }
    anchor = {x, y, w, h};
    panel->rebuild();
    panel->addToDesktop(juce::ComponentPeer::windowIsTemporary);
    reposition();
    panel->setVisible(true);
    juce::Process::makeForegroundProcess();
    panel->toFront(true);
    item->watchOutsideClicks([this] { hide(); });
}

void Tray::reposition() {
    if (!panel) return;
    // Right-aligned under the item (as in the design), kept on screen.
    auto area = juce::Desktop::getInstance().getDisplays().getDisplayForPoint(anchor.getCentre().toFloat())->userBounds.toNearestInt();
    int x = anchor.getRight() + 40 - panel->getWidth();
    x = juce::jlimit(area.getX() + 4, area.getRight() - panel->getWidth() - 4, x);
    panel->setTopLeftPosition(x, anchor.getBottom() - 4);
}

void Tray::hide() {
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
        link.onClick = [] { juce::URL("https://x.com/jorge_galician").launchInDefaultBrowser(); };
        setSize(420, 560);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (e.y < 38 && getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), e.getNumberOfClicks() == 2);
    }
    void resized() override {
        const int w = buttonWidth(link) + 6;
        link.setBounds(getWidth() / 2 - w / 2, cardTop + 16 + 14 + 10 + 22 + 10, w, 32);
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
        auto card = r.removeFromTop(16 + 14 + 10 + 22 + 10 + 32 + 16);
        cardTop = card.getY();
        panelBox(g, card);
        auto in = card.reduced(16);
        drawLabel(g, tr("Creado por", "Made by"), in.removeFromTop(14), muted, juce::Justification::centred);
        in.removeFromTop(10);
        g.setColour(text);
        g.setFont(fonts::sans(16.f, 600));
        g.drawText("Jorge", in.removeFromTop(22), juce::Justification::centred);
        g.setColour(faint);
        g.setFont(fonts::sans(11.f));
        auto foot = r.removeFromBottom(36);
        g.drawText(tr("Construido con JUCE", "Built with JUCE"), foot.removeFromTop(18), juce::Justification::centred);
        g.drawText(tr("© 2026 Jorge · Todos los derechos reservados", "© 2026 Jorge · All rights reserved"), foot, juce::Justification::centred);
        if (link.getY() != cardTop + 16 + 14 + 10 + 22 + 10) resized();
    }

private:
    juce::TextButton link;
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
