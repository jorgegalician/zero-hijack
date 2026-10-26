#include "Panels.h"
#include "Views.h"

#include "platform/Platform.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {

// A selector button (".sel") that opens a menu of choices.
class Select : public juce::TextButton {
public:
    Select() {
        getProperties().set("chevron", true);
        getProperties().set("spread", true);
        onClick = [this] {
            juce::PopupMenu m;
            for (int i = 0; i < items.size(); ++i) m.addItem(i + 1, items[i], !disabled.contains(i), i == selected);
            m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMinimumWidth(getWidth()), [this](int r) {
                if (r > 0 && onPick) onPick(r - 1);
            });
        };
    }
    void set(const juce::StringArray& its, int sel, juce::Array<int> off = {}) {
        items = its;
        selected = sel;
        disabled = off;
        setButtonText(items[sel]);
    }
    std::function<void(int)> onPick;

private:
    juce::StringArray items;
    juce::Array<int> disabled;
    int selected = 0;
};

// One settings page: a column of headed sections with option rows (".opt"), laid out top to bottom.
class Page : public juce::Component {
public:
    explicit Page(app::Core& c) : core(c) {}
    virtual void sync() = 0;   // read the current values into the controls and lay out again

    int layout(int width) {
        items.clear();
        y = 26;
        w = std::min(width - 72, maxWidth);
        build();
        return y + 30;
    }
    void resized() override { layout(getWidth()); repaint(); }

    void paint(Graphics& g) override {
        for (auto& it : items) {
            switch (it.type) {
            case Item::Title:
                g.setColour(text);
                g.setFont(fonts::sans(20.f, 600));
                g.drawText(it.a, it.r, juce::Justification::centredLeft);
                break;
            case Item::Para: {
                juce::AttributedString as;
                appendTagged(as, it.a, fonts::sans(13.f), muted);
                juce::TextLayout tl;
                tl.createLayout(as, float(it.r.getWidth()));
                tl.draw(g, it.r.toFloat());
                break;
            }
            case Item::Section: drawLabel(g, it.a, it.r); break;
            case Item::Opt: {
                g.setColour(panelLine);
                g.fillRect(it.r.getX(), it.r.getY(), it.r.getWidth() + it.extra, 1);
                auto r = it.r.withTrimmedTop(12).withTrimmedLeft(it.indent);
                juce::AttributedString as;
                appendTagged(as, it.a, fonts::sans(13.f, 500), it.indent ? soft : text);
                juce::TextLayout tl;
                tl.createLayout(as, float(r.getWidth()));
                tl.draw(g, r.removeFromTop(20).toFloat());
                if (it.b.isNotEmpty()) wrapped(g, it.b, r.withTrimmedTop(1), fonts::sans(12.f), muted);
                break;
            }
            case Item::Note: wrapped(g, it.a, it.r, fonts::sans(12.f), muted); break;
            }
        }
        paintExtra(g);
    }

protected:
    struct Item {
        enum Type { Title, Para, Section, Opt, Note } type;
        String a, b;
        juce::Rectangle<int> r;
        int indent = 0, extra = 0;
    };
    virtual void build() = 0;
    virtual void paintExtra(Graphics&) {}

    // "EXPERTO" between brackets [[...]] in a text is drawn as a small tag.
    static void appendTagged(juce::AttributedString& as, const String& t, juce::Font f, juce::Colour c) {
        auto rest = t;
        while (rest.contains("[[")) {
            as.append(rest.upToFirstOccurrenceOf("[[", false, false), f, c);
            const String tag = rest.fromFirstOccurrenceOf("[[", false, false).upToFirstOccurrenceOf("]]", false, false);
            as.append(u8(" ") + tag + u8(" "), fonts::sans(10.f, 700).withExtraKerningFactor(0.06f), tagText);
            rest = rest.fromFirstOccurrenceOf("]]", false, false);
        }
        as.append(rest, f, c);
    }

    void title(const String& t, const String& sub) {
        items.push_back({Item::Title, t, {}, {x0, y, w, 26}});
        y += 32;
        if (sub.isNotEmpty()) {
            const int h = wrappedHeight(sub, std::min(w, 700), fonts::sans(13.f));
            items.push_back({Item::Para, sub, {}, {x0, y, std::min(w, 700), h}});
            y += h;
        }
        y += 22;
    }
    void section(const String& label, int width = -1) {
        items.push_back({Item::Section, label, {}, {x0, y, width < 0 ? w : width, 14}});
        y += 18;
    }
    // A row with the control on the right; returns the control's area.
    juce::Rectangle<int> opt(const String& t, const String& d, int controlW, int controlH = 32, int indent = 0, int width = -1, int x = -1) {
        const int rowW = width < 0 ? w : width, left = x < 0 ? x0 : x;
        const int textW = rowW - controlW - 16 - indent;
        const int dh = d.isEmpty() ? 0 : wrappedHeight(d, textW, fonts::sans(12.f)) + 3;
        const int h = std::max(12 + 20 + dh + 12, controlH + 22);
        items.push_back({Item::Opt, t, d, {left, y, textW + indent, h}, indent, rowW - textW - indent});
        auto c = juce::Rectangle<int>(left + rowW - controlW, y + (h - controlH) / 2 + 1, controlW, controlH);
        y += h;
        return c;
    }
    void gap(int px) { y += px; }

    app::Core& core;
    std::vector<Item> items;
    int y = 0, w = 600, x0 = 36, maxWidth = 860;
    bool updating = false;
};

juce::ToggleButton* makeSwitch(juce::Component& parent, juce::ToggleButton& t) {
    parent.addAndMakeVisible(t);
    t.setButtonText({});
    return &t;
}

// ------------------------------------------------------------------ General

class GeneralPage : public Page {
public:
    explicit GeneralPage(app::Core& c) : Page(c) {
        makeSwitch(*this, login);
        makeSwitch(*this, takeDefault);
        makeSwitch(*this, follow);
        makeSwitch(*this, updates);
        addAndMakeVisible(checkNow);
        login.onClick = [this] {
            const auto err = platform::setLaunchAtLogin(login.getToggleState());
            if (err) juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, tr("open_at_login_7849"), core.describeError(err));
            sync();
        };
        takeDefault.onClick = [this] { if (!updating) core.setTakeDefault(takeDefault.getToggleState()); };
        follow.onClick = [this] { if (!updating) core.setFollowSystemOutput(follow.getToggleState()); };
        updates.onClick = [this] { if (!updating) core.setAutoUpdateCheck(updates.getToggleState()); };
        checkNow.onClick = [this] { checked = true; core.checkForUpdate(false); sync(); };
    }
    void sync() override {
        const juce::ScopedValueSetter<bool> g(updating, true);
        login.setToggleState(platform::launchAtLogin(), juce::dontSendNotification);
        takeDefault.setToggleState(core.takeDefault(), juce::dontSendNotification);
        follow.setToggleState(core.followSystemOutput(), juce::dontSendNotification);
        follow.setEnabled(core.takeDefault());
        updates.setToggleState(core.autoUpdateCheck(), juce::dontSendNotification);
        checkNow.setButtonText(tr("check_now_7f9a"));
        resized();
    }
    void build() override {
        title("General", tr("how_zero_hijack_fits_into_9d00"));
        login.setBounds(opt(tr("open_at_login_0f2d"),
                            tr("opens_zero_hijack_in_the_2295"), 34, 20));
        takeDefault.setBounds(opt(tr("zero_hijack_as_the_system_b838"),
                                  tr("makes_it_macos_default_output_f38c"), 34, 20));
        follow.setBounds(opt(tr("follow_the_output_macos_picks_40f1"),
                             tr("if_you_pick_another_output_5790"), 34, 20, 16));
        if (!core.updateCheckConfigured()) return;
        gap(22);
        section(tr("updates_3aa2"));
        updates.setBounds(opt(tr("check_for_updates_5107"),
                              tr("once_a_day_it_asks_07ee"), 34, 20));
        const auto u = core.updateInfo();
        const int bw = buttonWidth(checkNow);
        String note = u.available ? tr("a_new_version_is_available_523b") + u.version : checked ? tr("you_re_up_to_date_00a5") : String();
        auto r = opt(tr("installed_version_55e5"), note, bw + (u.available ? 8 + 150 : 0), 32);
        if (u.available) {
            if (!download) { download = std::make_unique<juce::TextButton>(); addAndMakeVisible(*download); makePrimary(*download); }
            download->setButtonText(tr("download_8cce") + u.version);
            download->onClick = [url = u.url] { juce::URL(url).launchInDefaultBrowser(); };
            download->setBounds(r.removeFromRight(150));
            r.removeFromRight(8);
        } else if (download) {
            download.reset();
        }
        checkNow.setBounds(r.removeFromRight(bw));
    }

private:
    juce::ToggleButton login, takeDefault, follow, updates;
    juce::TextButton checkNow;
    std::unique_ptr<juce::TextButton> download;
    bool checked = false;
};

// ------------------------------------------------------------------ Audio

class AudioPage : public Page {
public:
    explicit AudioPage(app::Core& c) : Page(c) {
        maxWidth = 1100;
        for (auto* s : {&buffer, &readDelay}) { addAndMakeVisible(*s); s->setStyle(Seg::Style::Mono); s->setFontSize(12.f); }
        for (auto* s : {&mainPair, &rawPair, &device, &rawDevice}) addAndMakeVisible(*s);
        rawDevice.onPick = [this](int i) { core.setAnalyzerDevice(i == 0 ? String() : rawDevices[size_t(i - 1)]); };
        device.onPick = [this](int i) { if (i >= 0 && i < int(devices.size())) core.setOutputDevice(devices[size_t(i)]); };
        makeSwitch(*this, rawOn);
        buffer.onClick = [this](int i) { static const int v[] = {32, 64, 128, 256, 0}; core.setBuffer(uint32_t(v[i])); };
        readDelay.onClick = [this](int i) { static const int v[] = {0, 16, 32, 64, 128}; core.setReadDelay(uint32_t(v[i])); };
        mainPair.onPick = [this](int i) { auto cfg = core.engineConfig(); core.setOutputs(i * 2, cfg.analyzerEnabled, cfg.analyzerOut); };
        rawPair.onPick = [this](int i) { auto cfg = core.engineConfig(); core.setOutputs(cfg.mainOut, cfg.analyzerEnabled, i * 2); };
        rawOn.onClick = [this] { if (!updating) { auto cfg = core.engineConfig(); core.setOutputs(cfg.mainOut, rawOn.getToggleState(), cfg.analyzerOut); } };
    }
    void sync() override {
        const juce::ScopedValueSetter<bool> g(updating, true);
        cfg = core.engineConfig();
        info = core.deviceInfo();
        devices = core.outputDevices();
        {
            juce::StringArray names;
            int sel = 0;
            for (size_t i = 0; i < devices.size(); ++i) {
                names.add(devices[i]);
                if (devices[i] == core.activeDevice() || devices[i].startsWith(core.activeDevice())) sel = int(i);
            }
            if (names.isEmpty()) names.add(tr("no_output_available_95f2"));
            device.set(names, sel);
        }
        buffer.setTitle(tr("a11y_buffer"));
        readDelay.setTitle(tr("a11y_read_margin"));
        buffer.setItems({"32", "64", "128", "256", tr("leave_53fd")});
        const int bufIdx = cfg.bufferFrames == 0 ? 4 : cfg.bufferFrames == 32 ? 0 : cfg.bufferFrames == 64 ? 1 : cfg.bufferFrames == 128 ? 2 : cfg.bufferFrames == 256 ? 3 : -1;
        buffer.setSelected(bufIdx);
        readDelay.setItems({"0", "16", "32", "64", "128"});
        const int rd[] = {0, 16, 32, 64, 128};
        readDelay.setSelected(-1);
        for (int i = 0; i < 5; ++i) if (uint32_t(rd[i]) == cfg.readDelay) readDelay.setSelected(i);
        pairs.clear();
        const uint32_t n = std::max(info.outChannels, 2u);
        for (uint32_t ch = 0; ch + 1 < n; ch += 2) pairs.add(tr("outputs_0f08") + String(ch + 1) + "/" + String(ch + 2));
        // The copy can go out of another device: its pairs, and the same-pair rule only on a shared device.
        const String copyDev = core.analyzerDevice();
        shared = copyDev.isEmpty() || copyDev == core.activeDevice();
        rawPairs.clear();
        if (shared) rawPairs = pairs;
        else
            for (uint32_t ch = 0; ch + 1 < std::max(core.outputChannels(copyDev), 2u); ch += 2) rawPairs.add(tr("outputs_0f08") + String(ch + 1) + "/" + String(ch + 2));
        juce::Array<int> offMain, offRaw;
        if (cfg.analyzerEnabled && shared) offMain.add(cfg.analyzerOut / 2);
        if (shared) offRaw.add(cfg.mainOut / 2);
        mainPair.set(pairs, juce::jlimit(0, pairs.size() - 1, cfg.mainOut / 2), offMain);
        rawPair.set(rawPairs, juce::jlimit(0, rawPairs.size() - 1, cfg.analyzerOut / 2), offRaw);
        {
            juce::StringArray names;
            names.add(tr("same_as_listening_7dad"));
            rawDevices.clear();
            int sel = 0;
            // Show what is stored: "same as listening" only when that was the choice, a device by name when it was chosen
            // on purpose, even if it is the listening device right now.
            for (auto& d : devices) {
                rawDevices.push_back(d);
                names.add(d);
                if (copyDev.isNotEmpty() && (d == copyDev || d.startsWith(copyDev))) sel = names.size() - 1;
            }
            if (copyDev.isNotEmpty() && sel == 0) { rawDevices.push_back(copyDev); names.add(copyDev + tr("disconnected_c99a")); sel = names.size() - 1; }
            rawDevice.set(names, sel);
        }
        rawDevice.setEnabled(cfg.analyzerEnabled);
        rawOn.setToggleState(cfg.analyzerEnabled, juce::dontSendNotification);
        rawPair.setEnabled(cfg.analyzerEnabled);
        resized();
    }
    void build() override {
        const int asideW = 300, colW = std::max(420, w - asideW - 36);
        const int saveW = w;
        w = colW;
        title("Audio", tr("interface_outputs_and_margins_3e98"));
        asideTop = y + 46;
        section(tr("interface_b570"));
        device.setBounds(opt(tr("device_276e"),
                             tr("where_the_chain_plays_if_d5bd"), 300, 32));
        buffer.setBounds(opt("Buffer", tr("zero_hijack_holds_it_while_da20"), buffer.preferredWidth(), 34));
        readDelay.setBounds(opt(tr("extra_read_margin_f628"),
                                    tr("adds_that_much_latency_to_341c"), readDelay.preferredWidth(), 34));
        gap(22);
        section(tr("outputs_fc61"));
        mainPair.setBounds(opt(tr("what_you_hear_74c7"), tr("system_sound_after_the_chain_4f1f"), 200, 32));
        rawPair.setVisible(cfg.analyzerEnabled);
        {
            rawOn.setBounds(opt(tr("unprocessed_copy_2b35"),
                                tr("leaves_before_any_plug_in_a01b"), 34, 20));
            rawDevice.setVisible(cfg.analyzerEnabled);
            if (cfg.analyzerEnabled) {
                rawDevice.setBounds(opt(tr("copy_device_b6f7"),
                                        tr("it_can_be_another_one_4c49"), 300, 32, 16));
                rawPair.setBounds(opt(tr("copy_output_4b01"), {}, 200, 32, 16));
            }
        }
        w = saveW;
        asideArea = {x0 + colW + 36, asideTop, asideW, 0};
    }
    void paintExtra(Graphics& g) override {

        // Output map.
        if (pairs.isEmpty()) return;
        const int rowsN = (pairs.size() + 1) / 2;
        auto a = asideArea.withHeight(16 + 12 + rowsN * 38 + 14 + 40 + 16);
        panelBox(g, a);
        auto in = a.reduced(16);
        drawLabel(g, core.statusLine() + tr("outputs_e5bc"), in.removeFromTop(14));
        in.removeFromTop(12);
        const int pw = (in.getWidth() - 8) / 2;
        for (int i = 0; i < pairs.size(); ++i) {
            auto p = juce::Rectangle<int>(in.getX() + (i % 2) * (pw + 8), in.getY() + (i / 2) * 38, pw, 30);
            const bool main = i == cfg.mainOut / 2, raw = cfg.analyzerEnabled && shared && i == cfg.analyzerOut / 2;
            const juce::Colour border = main ? green : raw ? themed(juce::Colour(0xff8e7ce0)) : ctlLine;
            g.setColour(main ? themed(juce::Colour(0xff10241a)) : raw ? themed(juce::Colour(0xff1b1730)) : juce::Colours::transparentBlack);
            g.fillRoundedRectangle(p.toFloat().reduced(0.5f), 6.f);
            g.setColour(border);
            g.drawRoundedRectangle(p.toFloat().reduced(0.5f), 6.f, 1.f);
            g.setColour(main || raw ? text : muted);
            g.setFont(fonts::sans(12.f));
            String label = String(i * 2 + 1) + "/" + String(i * 2 + 2);
            if (main) label += tr("listen_6d87");
            if (raw) label += tr("copy_58a2");
            g.drawText(label, p, juce::Justification::centred);
        }
        in.removeFromTop(rowsN * 38 + 6);
        wrapped(g, tr("the_same_pair_can_t_1773"), in, fonts::sans(12.f), muted);
    }

private:
    Seg buffer, readDelay;
    Select mainPair, rawPair, device, rawDevice;
    std::vector<String> rawDevices;
    bool shared = true;
    juce::StringArray rawPairs;
    std::vector<String> devices;
    juce::ToggleButton rawOn;
    juce::StringArray pairs;
    engine::Config cfg;
    engine::DeviceInfo info;
    juce::Rectangle<int> asideArea;
    int asideTop = 0;
};

// ------------------------------------------------------------------ Isolated listening

class ListenPage : public Page {
public:
    explicit ListenPage(app::Core& c) : Page(c) {
        for (auto& e : edge) {
            addAndMakeVisible(e);
            e.setFont(fonts::mono(13.f));
            e.setJustification(juce::Justification::centred);
            e.setSelectAllWhenFocused(true);
            e.onReturnKey = [this] { apply(); };
            e.onFocusLost = [this] { apply(); };
        }
        addAndMakeVisible(reset);
        reset.onClick = [this] { core.resetMonitorEdges(); };
    }
    void sync() override {
        const auto e = core.monitorEdges();
        for (size_t i = 0; i < 4; ++i)
            if (!edge[i].hasKeyboardFocus(true)) edge[i].setText(String(juce::roundToInt(e[i])), false);
        reset.setButtonText(tr("reset_a94d"));
        resized();
    }
    void build() override {
        title(tr("isolated_listening_1227"),
              tr("what_you_hear_with_mono_15ad"));
        section(tr("bands_ffb4"));
        auto r = opt(tr("crossover_frequencies_hz_40aa"),
                     tr("between_lows_low_mids_mids_8767"),
                     4 * 70 + 3 * 6 + 10 + 110, 32);
        for (auto& e : edge) { e.setBounds(r.removeFromLeft(70)); r.removeFromLeft(6); }
        r.removeFromLeft(4);
        reset.setBounds(r);
    }

private:
    void apply() {
        std::array<double, 4> v{};
        for (size_t i = 0; i < 4; ++i) v[i] = edge[i].getText().replace(",", ".").getDoubleValue();
        core.setMonitorEdges(v);
    }
    juce::TextEditor edge[4];
    juce::TextButton reset;
};

// ------------------------------------------------------------------ Meters

class MetersPage : public Page {
public:
    explicit MetersPage(app::Core& c) : Page(c) {
        for (auto* s : {&hold, &range, &window}) addAndMakeVisible(*s);
        range.setStyle(Seg::Style::Mono);
        range.setFontSize(12.f);
        hold.onClick = [this](int i) { auto m = core.meterSettings(); m.holdSeconds = kHold[i]; core.setMeterSettings(m); };
        range.onClick = [this](int i) { auto m = core.meterSettings(); m.rangeDb = kRange[i]; core.setMeterSettings(m); };
        window.onClick = [this](int i) { auto m = core.meterSettings(); m.diffWindowSeconds = kWindow[i]; core.setMeterSettings(m); };
    }
    void sync() override {
        const auto m = core.meterSettings();
        hold.setItems({tr("none_a742"), num(0.5, 1) + " s", num(1.2, 1) + " s", "3 s", tr("until_next_peak_22c3")});
        range.setItems({"12", "18", "24", "36", "48", "60", "72", "90"});
        window.setItems({num(0.5, 1) + " s", "1 s", "2 s", "3 s"});
        auto nearest = [](const double* v, int n, double x) { int b = 0; for (int i = 1; i < n; ++i) if (std::abs(v[i] - x) < std::abs(v[b] - x)) b = i; return b; };
        hold.setSelected(nearest(kHold, 5, m.holdSeconds));
        int ri = -1;
        for (int i = 0; i < 8; ++i) if (kRange[i] == m.rangeDb) ri = i;
        range.setSelected(ri);
        window.setSelected(nearest(kWindow, 4, m.diffWindowSeconds));
        resized();
    }
    void build() override {
        title(tr("meters_679b"), tr("how_the_level_bars_and_307f"));
        section(tr("bars_8bda"));
        hold.setBounds(opt(tr("peak_marker_cab7"), tr("how_long_each_bar_s_4bf5"), hold.preferredWidth(), 34));
        range.setBounds(opt(tr("range_db_1c85"), tr("how_many_db_below_0_f68e"), range.preferredWidth(), 34));
        gap(22);
        section(tr("difference_bed9"));
        window.setBounds(opt(tr("peak_window_2706"), tr("how_much_recent_signal_the_9b6f"), window.preferredWidth(), 34));
    }

private:
    static inline const double kHold[5] = {0.0, 0.5, 1.2, 3.0, 1e6};
    static inline const int kRange[8] = {12, 18, 24, 36, 48, 60, 72, 90};
    static inline const double kWindow[4] = {0.5, 1.0, 2.0, 3.0};
    Seg hold, range, window;
};

// ------------------------------------------------------------------ Shortcuts

class ShortcutsPage : public Page {
public:
    explicit ShortcutsPage(app::Core& c) : Page(c) {
        maxWidth = 1100;
        addAndMakeVisible(openApp);
        makePrimary(openApp);
        openApp.onClick = [] { platform::openShortcutsApp(); };
        makeSwitch(*this, url);
        url.onClick = [this] { if (!updating) core.setHttpEnabled(url.getToggleState()); };
        addChildComponent(port);
        addChildComponent(newToken);
        addChildComponent(copyUrl);
        port.setFont(fonts::mono(13.f));
        port.setJustification(juce::Justification::centred);
        port.onReturnKey = [this] { core.setHttpPort(port.getText().getIntValue()); };
        port.onFocusLost = [this] { core.setHttpPort(port.getText().getIntValue()); };
        newToken.onClick = [this] { core.regenerateToken(); };
        copyUrl.onClick = [this] {
            juce::SystemClipboard::copyTextToClipboard("http://127.0.0.1:" + String(core.httpPort()) + "/status?token=" + core.token());
            copyUrl.setButtonText(tr("copied_888c"));
        };
    }
    void sync() override {
        const juce::ScopedValueSetter<bool> g(updating, true);
        openApp.setButtonText(tr("open_shortcuts_8227"));
        url.setToggleState(core.httpEnabled(), juce::dontSendNotification);
        newToken.setButtonText(tr("new_token_097e"));
        copyUrl.setButtonText(tr("copy_status_url_ece5"));
        if (!port.hasKeyboardFocus(true)) port.setText(String(core.httpPort()), false);
        chain = core.currentChain().isEmpty() ? tr("dt_990_headphones_159a") : core.currentChain();
        resized();
    }
    void build() override {
        const int top = y;
        title(tr("shortcuts_5a91"), tr("zero_hijack_adds_two_actions_f0fa"));
        const int ow = buttonWidth(openApp);
        openApp.setBounds(x0 + w - ow, top, ow, 32);
        // Two action cards.
        const int cw = (w - 20) / 2;
        cards[0] = {x0, y, cw, 0};
        cards[1] = {x0 + cw + 20, y, cw, 0};
        const int h0 = cardHeight(0, cw), h1 = cardHeight(1, cw);
        const int ch = std::max(h0, h1);
        cards[0].setHeight(ch);
        cards[1].setHeight(ch);
        y += ch + 20;
        // Three uses.
        usesTop = y;
        const int uw = (w - 2 * 28) / 3;
        int uh = 0;
        for (int i = 0; i < 3; ++i) uh = std::max(uh, 12 + 18 + wrappedHeight(useText(i).second, uw - 48, fonts::sans(12.f)) + 12);
        usesH = uh;
        y += uh + 22;
        // Control by URL.
        {
            url.setBounds(opt(tr("control_by_url_26db"),
                              tr("the_local_server_of_earlier_5e2f"), 34, 20));
            const bool on = core.httpEnabled();
            port.setVisible(on);
            newToken.setVisible(on);
            copyUrl.setVisible(on);
            if (on) {
                auto r = opt(tr("port_and_token_1cdb"),
                             core.httpError().isNotEmpty() ? tr("server_unavailable_6500") + core.httpError()
                                                           : tr("listens_on_this_mac_only_2bcb"),
                             90 + 8 + buttonWidth(newToken) + 8 + buttonWidth(copyUrl), 32, 16);
                port.setBounds(r.removeFromLeft(90));
                r.removeFromLeft(8);
                newToken.setBounds(r.removeFromLeft(buttonWidth(newToken)));
                r.removeFromLeft(8);
                copyUrl.setBounds(r);
            }
        }
    }
    void paintExtra(Graphics& g) override {
        for (int i = 0; i < 2; ++i) paintCard(g, i);
        const int uw = (w - 2 * 28) / 3;
        for (int i = 0; i < 3; ++i) {
            auto r = juce::Rectangle<int>(x0 + i * (uw + 28), usesTop, uw, usesH);
            g.setColour(panelLine);
            g.fillRect(r.getX(), r.getY(), r.getWidth(), 1);
            auto ic = juce::Rectangle<int>(r.getX(), r.getY() + 12, 36, 36);
            g.setColour(control);
            g.fillRoundedRectangle(ic.toFloat(), 9.f);
            static const char* svgs[] = {icons::grid, icons::keyboard, icons::mic};
            icon(g, svgs[i], ic.toFloat().withSizeKeepingCentre(18.f, 18.f), accentSoft, 2.f);
            auto t = r.withTrimmedLeft(48).withTrimmedTop(12);
            const auto [head, body] = useText(i);
            g.setColour(text);
            g.setFont(fonts::sans(13.f, 600));
            g.drawText(head, t.removeFromTop(18), juce::Justification::centredLeft);
            wrapped(g, body, t, fonts::sans(12.f), muted);
        }
    }

private:
    std::pair<String, String> useText(int i) const {
        if (i == 0) return {"Stream Deck", tr("with_stream_deck_s_shortcuts_35b7")};
        if (i == 1) return {tr("keyboard_shortcut_f72d"), tr("in_shortcuts_shortcut_details_ad_5c78")};
        return {tr("siri_and_spotlight_8be0"), tr("run_your_shortcuts_by_name_ba5d")};
    }
    String cardNote(int i) const {
        return i == 0 ? tr("returns_the_name_of_the_0469")
                      : tr("it_s_the_window_s_4700");
    }
    juce::StringArray cardOptions(int i) const {
        if (i == 0) return {tr("any_saved_chain_564d"), tr("next_4fa0"), tr("previous_14f4"), tr("ask_when_run_a104")};
        return {tr("turn_on_4baa"), tr("turn_off_b9cc"), tr("toggle_d749")};
    }
    int cardHeight(int i, int cw) const {
        return 18 + 14 + 14 + 58 + 14 + 18 + chipRows(i, cw - 36) * 32 + 12 + wrappedHeight(cardNote(i), cw - 36, fonts::sans(12.f)) + 18;
    }
    int chipRows(int i, int width) const {
        int rows = 1, x = 0;
        for (auto& o : cardOptions(i)) {
            const int tw = textWidth(fonts::sans(12.f), o) + 18;
            if (x > 0 && x + tw > width) { ++rows; x = 0; }
            x += tw + 8;
        }
        return rows;
    }
    void paintCard(Graphics& g, int i) {
        auto c = cards[i];
        panelBox(g, c);
        auto in = c.reduced(18);
        drawLabel(g, tr("action_4e7f") + String(i + 1), in.removeFromTop(14));
        in.removeFromTop(14);
        auto block = in.removeFromTop(58);
        panelBox(g, block, themed(juce::Colour(0xff1c2230)), themed(juce::Colour(0xff2a3346)), 12.f);
        auto b = block.reduced(14, 0);
        auto zh = b.removeFromLeft(28).withSizeKeepingCentre(28, 28);
        panelBox(g, zh, bg, themed(juce::Colour(0xff2e333b)), 7.f);
        icon(g, icons::pulse, zh.toFloat().withSizeKeepingCentre(16.f, 16.f), green, 2.2f);
        b.removeFromLeft(10);
        auto word = [&](const String& t) {
            g.setColour(text);
            g.setFont(fonts::sans(15.f, 500));
            const int tw = textWidth(fonts::sans(15.f, 500), t);
            g.drawText(t, b.removeFromLeft(tw), juce::Justification::centredLeft);
            b.removeFromLeft(8);
        };
        auto token = [&](const String& t) {
            const int tw = textWidth(fonts::sans(14.f, 600), t) + 18 + 14;
            auto r = b.removeFromLeft(tw).withSizeKeepingCentre(tw, 26);
            g.setColour(accent);
            g.fillRoundedRectangle(r.toFloat(), 6.f);
            g.setColour(onAccent);
            g.setFont(fonts::sans(14.f, 600));
            g.drawText(t, r.withTrimmedLeft(9).withTrimmedRight(18), juce::Justification::centredLeft);
            icon(g, icons::chevron, juce::Rectangle<float>(float(r.getRight() - 20), float(r.getCentreY() - 6), 12.f, 12.f), onAccent, 2.f);
            b.removeFromLeft(8);
        };
        if (i == 0) { word(tr("load_the_chain_178d")); token(chain); }
        else { token(tr("toggle_d749")); word(tr("processing_0e7f")); }
        in.removeFromTop(14);
        g.setColour(muted);
        g.setFont(fonts::sans(12.f));
        g.drawText(tr("parameter_options_02cc"), in.removeFromTop(18), juce::Justification::centredLeft);
        auto chips = in.removeFromTop(chipRows(i, in.getWidth()) * 32);
        int cx = chips.getX(), cy = chips.getY();
        for (auto& o : cardOptions(i)) {
            const int tw = textWidth(fonts::sans(12.f), o) + 18;
            if (cx > chips.getX() && cx + tw > chips.getRight()) { cx = chips.getX(); cy += 32; }
            auto r = juce::Rectangle<int>(cx, cy + 3, tw, 24);
            panelBox(g, r, control, ctlLine, 5.f);
            g.setColour(soft);
            g.setFont(fonts::sans(12.f));
            g.drawText(o, r, juce::Justification::centred);
            cx += tw + 8;
        }
        in.removeFromTop(12);
        wrapped(g, cardNote(i), in, fonts::sans(12.f), muted);
    }

    juce::TextButton openApp, newToken, copyUrl;
    juce::ToggleButton url;
    juce::TextEditor port;
    juce::Rectangle<int> cards[2];
    int usesTop = 0, usesH = 0;
    String chain;
};

// ------------------------------------------------------------------ Interface

class InterfacePage : public Page {
public:
    explicit InterfacePage(app::Core& c) : Page(c) {
        addAndMakeVisible(language);
        addAndMakeVisible(theme);
        language.onClick = [this](int i) { auto p = core.uiPrefs(); p.language = i; core.setUiPrefs(p); };
        theme.onClick = [this](int i) { auto p = core.uiPrefs(); p.theme = i; core.setUiPrefs(p); };
        for (int i = 0; i < kSwitches; ++i) {
            makeSwitch(*this, sw[i]);
            sw[i].onClick = [this, i] {
                if (updating) return;
                auto p = core.uiPrefs();
                *flag(p, i) = sw[i].getToggleState();
                core.setUiPrefs(p);
            };
        }
    }
    void sync() override {
        const juce::ScopedValueSetter<bool> g(updating, true);
        prefs = core.uiPrefs();
        {
            juce::StringArray names{tr("like_the_system_9c86")};
            int n = 0;
            const auto* langs = languages(n);
            for (int i = 0; i < n; ++i) names.add(u8(langs[i].nativeName));
            language.setItems(names);
        }
        language.setSelected(prefs.language);
        language.setTitle(tr("a11y_language"));
        theme.setTitle(tr("a11y_appearance"));
        theme.setItems({tr("like_the_system_9c86"), tr("dark_8521"), tr("light_1ac4")});
        theme.setSelected(prefs.theme);
        for (int i = 0; i < kSwitches; ++i) sw[i].setToggleState(*flag(prefs, i), juce::dontSendNotification);
        resized();
    }
    void build() override {
        title(tr("interface_b570"), tr("which_technical_information_you_c45c"));
        // Language, in its own box.
        langBox = {x0, y, w, 64};
        const int lw = language.preferredWidth();
        language.setBounds(langBox.getRight() - 16 - lw, langBox.getCentreY() - 17, lw, 34);
        y += 64 + 12;
        themeBox = {x0, y, w, 64};
        const int tw = theme.preferredWidth();
        theme.setBounds(themeBox.getRight() - 16 - tw, themeBox.getCentreY() - 17, tw, 34);
        y += 64 + 22;
        const int colW = (w - 36) / 2;
        const int top = y;
        section(tr("what_s_shown_878b"), colW);
        for (int i = 0; i < 6; ++i) sw[i].setBounds(opt(switchText(i).first, switchText(i).second, 34, 20, 0, colW));
        const int leftEnd = y;
        y = top;
        items.push_back({Item::Section, u8(" "), {}, {x0 + colW + 36, y, colW, 14}});
        y += 18;
        for (int i = 6; i < kSwitches; ++i) sw[i].setBounds(opt(switchText(i).first, switchText(i).second, 34, 20, 0, colW, x0 + colW + 36));
        y = std::max(y, leftEnd);
    }
    void paintExtra(Graphics& g) override {
        auto box = [&](juce::Rectangle<int> area, const Seg& sel, const String& head, const String& body) {
            panelBox(g, area, control, ctlLine, 10.f);
            auto l = area.reduced(16, 12).withTrimmedRight(sel.getWidth() + 16);
            g.setColour(text);
            g.setFont(fonts::sans(13.f, 500));
            g.drawText(head, l.removeFromTop(20), juce::Justification::centredLeft);
            g.setColour(muted);
            g.setFont(fonts::sans(12.f));
            g.drawText(body, l, juce::Justification::centredLeft, true);
        };
        box(langBox, language, tr("language_6951"), tr("applies_at_once_including_the_735b"));
        box(themeBox, theme, tr("appearance_08bc"), tr("dark_or_light_like_the_35bc"));
    }

private:
    static constexpr int kSwitches = 13;
    static bool* flag(app::UiPrefs& p, int i) {
        bool* f[kSwitches] = {&p.latencyBreakdown, &p.samples, &p.delta, &p.lufs, &p.outsideRows, &p.appLevel,
                              &p.driverHealth, &p.rawCopyInChain, &p.crossovers, &p.formatMaker, &p.trayFull, &p.trayMeter, &p.trayLatency};
        return f[i];
    }
    std::pair<String, String> switchText(int i) const {
        switch (i) {
        case 0: return {tr("latency_breakdown_a34e"), tr("chain_driver_buffer_output_and_4a13")};
        case 1: return {tr("latency_in_samples_b5f0"), tr("as_well_as_milliseconds_for_d30b")};
        case 2: return {tr("difference_meter_c591"), tr("how_much_the_chain_raises_921a")};
        case 3: return {tr("lufs_s_loudness_aa2c"), tr("next_to_the_input_and_29e6")};
        case 4: return {tr("apps_outside_the_chain_6c37"), tr("as_rows_in_apps_not_294a")};
        case 5: return {tr("per_app_level_e365"), tr("a_thin_meter_under_each_8f07")};
        case 6: return {tr("driver_health_dc19"), tr("minimum_margin_safety_and_cycle_0444")};
        case 7: return {tr("unprocessed_copy_in_the_chain_2c1d"), tr("shows_the_tap_to_the_9b9d")};
        case 8: return {tr("crossover_frequencies_bc48"), tr("editable_in_the_monitor_bar_d820")};
        case 9: return {tr("format_and_maker_3c13"), tr("au_vst3_and_brand_under_21b2")};
        case 10: return {tr("plug_ins_apps_and_monitoring_615a"), tr("otherwise_the_menu_only_shows_000e")};
        case 11: return {tr("animated_icon_bars_2bfd"), tr("the_menu_bar_bars_follow_af4c")};
        default: return {tr("total_latency_in_the_menu_097d"), tr("next_to_the_icon_bypass_89ed")};
        }
    }
    Seg language, theme;
    juce::ToggleButton sw[kSwitches];
    app::UiPrefs prefs;
    juce::Rectangle<int> langBox, themeBox;
};

// ------------------------------------------------------------------ Advanced

class AdvancedPage : public Page {
public:
    explicit AdvancedPage(app::Core& c) : Page(c) {
        for (auto* b : {&reinstall, &copyDiag, &crashes, &support, &uninstall}) addAndMakeVisible(*b);
        setKind(uninstall, "danger");
        reinstall.onClick = [this] {
            if (busy) return;
            busy = true;
            reinstall.setButtonText(tr("installing_f47a"));
            juce::MessageManager::callAsync([this] {
                const auto err = core.installDriver();
                busy = false;
                if (err && err.detail != "cancelled")
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, tr("driver_4d08"), core.describeError(err));
                sync();
            });
        };
        copyDiag.onClick = [this] {
            copyDiag.setButtonText(tr("collecting_dde9"));
            core.collectDiagnostics([this](juce::String text) {
                platform::copyToPasteboard(text.toStdString());
                copyDiag.setButtonText(tr("copied_to_the_clipboard_b8e9"));
            });
        };
        crashes.onClick = [] { platform::revealCrashReports(); };
        support.onClick = [] { juce::URL(ZH_SUPPORT_URL).launchInDefaultBrowser(); };
        uninstall.onClick = [this] {
            auto opts = juce::MessageBoxOptions::makeOptionsOkCancel(
                juce::MessageBoxIconType::WarningIcon, tr("uninstall_zero_hijack_75de"),
                tr("this_removes_the_driver_macos_844d"),
                tr("uninstall_9e80"), tr("cancel_463a"));
            juce::AlertWindow::showAsync(opts, [this](int r) {
                if (r != 1) return;
                const auto err = core.uninstallEverything();
                if (err && err.detail != "cancelled")
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, tr("uninstall_9e80"), core.describeError(err));
            });
        };
    }
    void sync() override {
        reinstall.setButtonText(busy ? tr("installing_f47a") : core.driverNeedsInstall() ? tr("install_the_driver_44d1") : tr("reinstall_the_driver_bbf1"));
        reinstall.setEnabled(!busy && core.bundledDriverAvailable());
        copyDiag.setButtonText(tr("copy_diagnostics_4330"));
        crashes.setButtonText(tr("open_crash_reports_e6ed"));
        support.setButtonText(tr("help_and_support_863d"));
        uninstall.setButtonText(tr("uninstall_zero_hijack_f6df"));
        installed = u8(platform::installedDriverVersion());
        resized();
    }
    void build() override {
        title(tr("advanced_729b"), tr("driver_maintenance_support_data_bf49"));
        section(tr("driver_4d08"));
        reinstall.setBounds(opt(tr("virtual_audio_driver_e7fb"),
                                tr("installed_e0d8") + installed + tr("it_s_installed_system_wide_e30c"),
                                buttonWidth(reinstall), 32));
        gap(22);
        section(tr("support_8bb7"));
        copyDiag.setBounds(opt(tr("diagnostics_fb60"),
                               tr("copies_versions_devices_driver_s_82ac"),
                               buttonWidth(copyDiag), 32));
        crashes.setBounds(opt(tr("crash_reports_7348"), tr("the_reports_macos_keeps_if_62c3"), buttonWidth(crashes), 32));
        support.setVisible(ZH_SUPPORT_URL[0] != 0);
        if (ZH_SUPPORT_URL[0]) support.setBounds(opt(tr("help_322e"), tr("questions_bugs_and_suggestions_bcad"), buttonWidth(support), 32));
        gap(22);
        section(tr("uninstall_9e80"));
        uninstall.setBounds(opt(tr("remove_zero_hijack_from_this_8a90"),
                                tr("if_you_only_drag_the_b37b"),
                                buttonWidth(uninstall), 32));
    }

private:
    juce::TextButton reinstall, copyDiag, crashes, support, uninstall;
    String installed;
    bool busy = false;
};

// ------------------------------------------------------------------ window content

class SettingsContent : public juce::Component, private juce::ChangeListener {
public:
    explicit SettingsContent(app::Core& c) : core(c) {
        pages.push_back(std::make_unique<GeneralPage>(c));
        pages.push_back(std::make_unique<AudioPage>(c));
        pages.push_back(std::make_unique<ListenPage>(c));
        pages.push_back(std::make_unique<MetersPage>(c));
        pages.push_back(std::make_unique<ShortcutsPage>(c));
        pages.push_back(std::make_unique<InterfacePage>(c));
        pages.push_back(std::make_unique<AdvancedPage>(c));
        addAndMakeVisible(view);
        view.setScrollBarsShown(true, false);
        core.addChangeListener(this);
        select(SettingsWindow::General);
        setSize(1120, 760);
    }
    ~SettingsContent() override {
        view.setViewedComponent(nullptr, false);
        core.removeChangeListener(this);
    }
    void select(int i) {
        current = juce::jlimit(0, int(pages.size()) - 1, i);
        view.setViewedComponent(pages[size_t(current)].get(), false);
        pages[size_t(current)]->sync();
        resized();
        repaint();
    }
    void paint(Graphics& g) override {
        g.fillAll(bg);
        auto t = getLocalBounds().removeFromTop(kTitle);
        g.setColour(edge);
        g.fillRect(t.removeFromBottom(1));
        g.setColour(dim);
        g.setFont(fonts::sans(13.f, 600));
        g.drawText(tr("settings_257f"), t, juce::Justification::centred);
        auto nav = navArea();
        g.setColour(bar);
        g.fillRect(nav);
        g.setColour(edge);
        g.fillRect(nav.getRight() - 1, nav.getY(), 1, nav.getHeight());
        static const char* svgs[] = {icons::sliders, icons::speaker, icons::layers, icons::pulse, icons::keyboard, icons::grid, icons::info};
        auto n = nav.reduced(10, 14);
        for (int i = 0; i < int(pages.size()); ++i) {
            auto r = n.removeFromTop(34);
            n.removeFromTop(2);
            const bool on = i == current;
            if (on) { g.setColour(navOn); g.fillRoundedRectangle(r.toFloat(), 7.f); }
            icon(g, svgs[i], r.withTrimmedLeft(10).withWidth(16).withSizeKeepingCentre(16, 16).toFloat(), muted, 1.8f);
            g.setColour(on ? strong : soft);
            g.setFont(fonts::sans(13.f, on ? 600 : 400));
            g.drawText(pageName(i), r.withTrimmedLeft(36), juce::Justification::centredLeft);
        }
    }
    void resized() override {
        auto r = getLocalBounds().withTrimmedTop(kTitle).withTrimmedLeft(220);
        view.setBounds(r);
        auto& p = *pages[size_t(current)];
        const int w = view.getMaximumVisibleWidth();
        p.setSize(w, std::max(p.layout(w), r.getHeight()));
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (e.y < kTitle && getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), e.getNumberOfClicks() == 2);
    }
    void mouseUp(const juce::MouseEvent& e) override {
        auto n = navArea().reduced(10, 14);
        for (int i = 0; i < int(pages.size()); ++i) {
            auto r = n.removeFromTop(34);
            n.removeFromTop(2);
            if (r.contains(e.getPosition())) select(i);
        }
    }
    void snapshot(const juce::File& dir) {
        juce::PNGImageFormat png;
        static const char* names[] = {"5a-settings-general", "6-settings-audio", "5c-settings-listen", "5d-settings-meters", "7-settings-shortcuts", "5-settings-interface", "8-settings-advanced"};
        for (int i = 0; i < int(pages.size()); ++i) {
            select(i);
            auto img = createComponentSnapshot(getLocalBounds(), true, 2.0f);
            juce::FileOutputStream out(dir.getChildFile(String(names[i]) + ".png"));
            if (out.openedOk()) { out.setPosition(0); out.truncate(); png.writeImageToStream(img, out); }
        }
    }

private:
    static constexpr int kTitle = 38;
    juce::Rectangle<int> navArea() const { return getLocalBounds().withTrimmedTop(kTitle).withWidth(220); }
    String pageName(int i) const {
        switch (i) {
        case 0: return "General";
        case 1: return "Audio";
        case 2: return tr("isolated_listening_1227");
        case 3: return tr("meters_679b");
        case 4: return tr("shortcuts_5a91");
        case 6: return tr("advanced_729b");
        default: return tr("interface_b570");
        }
    }
    void changeListenerCallback(juce::ChangeBroadcaster*) override {
        pages[size_t(current)]->sync();
        resized();
        repaint();
    }
    app::Core& core;
    std::vector<std::unique_ptr<Page>> pages;
    juce::Viewport view;
    int current = 0;
};

}  // namespace

SettingsWindow::SettingsWindow(app::Core& c) : juce::DocumentWindow(tr("settings_257f"), bg, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton) {
    setUsingNativeTitleBar(true);
    setContentOwned(new SettingsContent(c), true);
    setResizable(true, false);
    setResizeLimits(900, 600, 1800, 1400);
    centreWithSize(getWidth(), getHeight());
}

void SettingsWindow::show(int page) {
    if (page >= 0)
        if (auto* s = dynamic_cast<SettingsContent*>(getContentComponent())) s->select(page);
    setVisible(true);
    platform::styleWindow(getPeer() ? getPeer()->getNativeHandle() : nullptr, pal::isLight(), pal::bg.getARGB());
    toFront(true);
    juce::Process::makeForegroundProcess();
}

void SettingsWindow::snapshot(const juce::File& dir) {
    if (auto* s = dynamic_cast<SettingsContent*>(getContentComponent())) {
        s->setSize(1280, 820);
        s->snapshot(dir);
    }
}

}  // namespace zh::ui
