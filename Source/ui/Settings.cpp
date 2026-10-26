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
        login.onClick = [this] {
            auto err = platform::setLaunchAtLogin(login.getToggleState());
            if (!err.empty()) juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, tr("Arranque con el sistema", "Open at login"), u8(err));
            sync();
        };
        takeDefault.onClick = [this] { if (!updating) core.setTakeDefault(takeDefault.getToggleState()); };
    }
    void sync() override {
        const juce::ScopedValueSetter<bool> g(updating, true);
        login.setToggleState(platform::launchAtLogin(), juce::dontSendNotification);
        takeDefault.setToggleState(core.takeDefault(), juce::dontSendNotification);
        resized();
    }
    void build() override {
        title("General", tr("Cómo se integra Zero Hijack con macOS.", "How Zero Hijack fits into macOS."));
        login.setBounds(opt(tr("Arrancar con el sistema", "Open at login"), tr("Abre Zero Hijack al iniciar sesión, en la barra de menús.", "Opens Zero Hijack in the menu bar when you log in."), 34, 20));
        takeDefault.setBounds(opt(tr("Zero Hijack como salida de sonido del sistema", "Zero Hijack as the system sound output"),
                                  tr("Lo pone como salida predeterminada de macOS para que todo el audio pase por la cadena, y devuelve la anterior al desactivarlo o al cerrar la app.",
                                     "Makes it macOS' default output so all audio goes through the chain, and restores the previous one when turned off or when the app quits."), 34, 20));
    }

private:
    juce::ToggleButton login, takeDefault;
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
            if (names.isEmpty()) names.add(tr("Ninguna salida disponible", "No output available"));
            device.set(names, sel);
        }
        buffer.setItems({"32", "64", "128", "256", tr("No tocar", "Leave")});
        const int bufIdx = cfg.bufferFrames == 0 ? 4 : cfg.bufferFrames == 32 ? 0 : cfg.bufferFrames == 64 ? 1 : cfg.bufferFrames == 128 ? 2 : cfg.bufferFrames == 256 ? 3 : -1;
        buffer.setSelected(bufIdx);
        readDelay.setItems({"0", "16", "32", "64", "128"});
        const int rd[] = {0, 16, 32, 64, 128};
        readDelay.setSelected(-1);
        for (int i = 0; i < 5; ++i) if (uint32_t(rd[i]) == cfg.readDelay) readDelay.setSelected(i);
        pairs.clear();
        const uint32_t n = std::max(info.outChannels, 2u);
        for (uint32_t ch = 0; ch + 1 < n; ch += 2) pairs.add(tr("Salidas ", "Outputs ") + String(ch + 1) + "/" + String(ch + 2));
        // The copy can go out of another device: its pairs, and the same-pair rule only on a shared device.
        const String copyDev = core.analyzerDevice();
        shared = copyDev.isEmpty() || copyDev == core.activeDevice();
        rawPairs.clear();
        if (shared) rawPairs = pairs;
        else
            for (uint32_t ch = 0; ch + 1 < std::max(core.outputChannels(copyDev), 2u); ch += 2) rawPairs.add(tr("Salidas ", "Outputs ") + String(ch + 1) + "/" + String(ch + 2));
        juce::Array<int> offMain, offRaw;
        if (cfg.analyzerEnabled && shared) offMain.add(cfg.analyzerOut / 2);
        if (shared) offRaw.add(cfg.mainOut / 2);
        mainPair.set(pairs, juce::jlimit(0, pairs.size() - 1, cfg.mainOut / 2), offMain);
        rawPair.set(rawPairs, juce::jlimit(0, rawPairs.size() - 1, cfg.analyzerOut / 2), offRaw);
        {
            juce::StringArray names;
            names.add(tr("La misma que la escucha", "Same as listening"));
            rawDevices.clear();
            int sel = 0;
            // Show what is stored: "same as listening" only when that was the choice, a device by name when it was chosen
            // on purpose, even if it is the listening device right now.
            for (auto& d : devices) {
                rawDevices.push_back(d);
                names.add(d);
                if (copyDev.isNotEmpty() && (d == copyDev || d.startsWith(copyDev))) sel = names.size() - 1;
            }
            if (copyDev.isNotEmpty() && sel == 0) { rawDevices.push_back(copyDev); names.add(copyDev + tr(" (desconectada)", " (disconnected)")); sel = names.size() - 1; }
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
        title("Audio", tr("Interfaz, salidas y márgenes.", "Interface, outputs and margins."));
        asideTop = y + 46;
        section(tr("Interfaz", "Interface"));
        device.setBounds(opt(tr("Dispositivo", "Device"),
                             tr("Por dónde suena la cadena. Si se desconecta (por ejemplo unos AirPods), vuelve a la salida anterior hasta que regrese.",
                                "Where the chain plays. If it disconnects (AirPods, say), audio goes back to the previous output until it returns."), 300, 32));
        buffer.setBounds(opt("Buffer", tr("Zero Hijack lo fija mientras está abierto. Menos muestras: menos latencia, más CPU.",
                                         "Zero Hijack holds it while open. Fewer samples: less latency, more CPU."), buffer.preferredWidth(), 34));
        readDelay.setBounds(opt(tr("Margen extra de lectura", "Extra read margin"),
                                    tr("Añade esa latencia a cambio de evitar cortes con buffers muy pequeños. Normalmente, ninguno.",
                                       "Adds that much latency to avoid dropouts with very small buffers. Usually none."), readDelay.preferredWidth(), 34));
        gap(22);
        section(tr("Salidas", "Outputs"));
        mainPair.setBounds(opt(tr("Lo que oyes", "What you hear"), tr("El sonido del sistema después de la cadena", "System sound after the chain"), 200, 32));
        rawPair.setVisible(cfg.analyzerEnabled);
        {
            rawOn.setBounds(opt(tr("Copia sin procesar", "Unprocessed copy"),
                                tr("Sale antes de cualquier plugin, para un analizador. Va por delante de lo que oyes si la cadena tiene latencia.",
                                   "Leaves before any plug-in, for an analyser. It runs ahead of what you hear when the chain has latency."), 34, 20));
            rawDevice.setVisible(cfg.analyzerEnabled);
            if (cfg.analyzerEnabled) {
                rawDevice.setBounds(opt(tr("Dispositivo de la copia", "Copy device"),
                                        tr("Puede ser otro: por ejemplo, escuchar en unos AirPods y mandar la copia al analizador por la interfaz.",
                                           "It can be another one: listen on AirPods, say, and send the copy to the analyser through the interface."), 300, 32, 16));
                rawPair.setBounds(opt(tr("Salida de la copia", "Copy output"), {}, 200, 32, 16));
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
        drawLabel(g, core.statusLine() + tr(" · salidas", " · outputs"), in.removeFromTop(14));
        in.removeFromTop(12);
        const int pw = (in.getWidth() - 8) / 2;
        for (int i = 0; i < pairs.size(); ++i) {
            auto p = juce::Rectangle<int>(in.getX() + (i % 2) * (pw + 8), in.getY() + (i / 2) * 38, pw, 30);
            const bool main = i == cfg.mainOut / 2, raw = cfg.analyzerEnabled && shared && i == cfg.analyzerOut / 2;
            const juce::Colour border = main ? green : raw ? juce::Colour(0xff8e7ce0) : ctlLine;
            g.setColour(main ? juce::Colour(0xff10241a) : raw ? juce::Colour(0xff1b1730) : juce::Colours::transparentBlack);
            g.fillRoundedRectangle(p.toFloat().reduced(0.5f), 6.f);
            g.setColour(border);
            g.drawRoundedRectangle(p.toFloat().reduced(0.5f), 6.f, 1.f);
            g.setColour(main || raw ? text : muted);
            g.setFont(fonts::sans(12.f));
            String label = String(i * 2 + 1) + "/" + String(i * 2 + 2);
            if (main) label += tr(" · escucha", " · listen");
            if (raw) label += tr(" · copia", " · copy");
            g.drawText(label, p, juce::Justification::centred);
        }
        in.removeFromTop(rowsN * 38 + 6);
        wrapped(g, tr("No se puede elegir el mismo par para las dos salidas.", "The same pair can't be used for both outputs."), in, fonts::sans(12.f), muted);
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
        reset.setButtonText(tr("Restablecer", "Reset"));
        resized();
    }
    void build() override {
        title(tr("Escucha aislada", "Isolated listening"),
              tr("Lo que oyes con Mono, L, R, Side y las bandas de la barra de escucha. Se aplica después de toda la cadena y nunca se guarda: al abrir la app siempre se escucha normal.",
                 "What you hear with Mono, L, R, Side and the bands of the monitor bar. It's applied after the whole chain and never saved: the app always opens listening normally."));
        section(tr("Bandas", "Bands"));
        auto r = opt(tr("Frecuencias de corte (Hz)", "Crossover frequencies (Hz)"),
                     tr("Entre Graves, Medios-graves, Medios, Agudos y Muy agudos. Cuatro valores crecientes entre 30 Hz y 18 kHz, separados al menos 1/3 de octava.",
                        "Between Lows, Low mids, Mids, Highs and Very highs. Four rising values between 30 Hz and 18 kHz, at least 1/3 octave apart."),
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
        hold.setItems({tr("Sin marca", "None"), num(0.5, 1) + " s", num(1.2, 1) + " s", "3 s", tr("Hasta el siguiente pico", "Until next peak")});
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
        title(tr("Medidores", "Meters"), tr("Cómo se comportan las barras de Niveles y la diferencia entre entrada y salida.", "How the level bars and the input/output difference behave."));
        section(tr("Barras", "Bars"));
        hold.setBounds(opt(tr("Marca del pico", "Peak marker"), tr("Cuánto se queda la marca del pico en cada barra antes de caer.", "How long each bar's peak marker stays before falling."), hold.preferredWidth(), 34));
        range.setBounds(opt(tr("Rango (dB)", "Range (dB)"), tr("Cuántos dB por debajo de 0 dBFS abarcan las barras. Un rango corto da más detalle cerca de 0 dBFS.",
                                                             "How many dB below 0 dBFS the bars span. A short range gives more detail near 0 dBFS."), range.preferredWidth(), 34));
        gap(22);
        section(tr("Diferencia (Δ)", "Difference (Δ)"));
        window.setBounds(opt(tr("Ventana del pico", "Peak window"), tr("Cuánta señal reciente mira la diferencia de pico entre salida y entrada. Más corta reacciona antes al tocar la ganancia.",
                                                                       "How much recent signal the output/input peak difference looks at. Shorter reacts sooner when you change gain."), window.preferredWidth(), 34));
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
            copyUrl.setButtonText(tr("Copiada", "Copied"));
        };
    }
    void sync() override {
        const juce::ScopedValueSetter<bool> g(updating, true);
        openApp.setButtonText(tr("Abrir Atajos", "Open Shortcuts"));
        url.setToggleState(core.httpEnabled(), juce::dontSendNotification);
        newToken.setButtonText(tr("Regenerar token", "New token"));
        copyUrl.setButtonText(tr("Copiar URL de estado", "Copy status URL"));
        if (!port.hasKeyboardFocus(true)) port.setText(String(core.httpPort()), false);
        chain = core.currentChain().isEmpty() ? tr("Auriculares DT 990", "DT 990 Headphones") : core.currentChain();
        resized();
    }
    void build() override {
        const int top = y;
        title(tr("Atajos", "Shortcuts"), tr("Zero Hijack añade dos acciones a la app Atajos de macOS. No hay nada que configurar aquí: búscalas en Atajos como «Zero Hijack» y combínalas con lo que quieras.",
                                            "Zero Hijack adds two actions to the macOS Shortcuts app. There's nothing to set up here: find them in Shortcuts as “Zero Hijack” and combine them with anything you like."));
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
            url.setBounds(opt(tr("Control por URL", "Control by URL"),
                              tr("El servidor local de versiones anteriores. Apagado por defecto; solo para integraciones que no puedan usar Atajos.",
                                 "The local server of earlier versions. Off by default; only for integrations that can't use Shortcuts."), 34, 20));
            const bool on = core.httpEnabled();
            port.setVisible(on);
            newToken.setVisible(on);
            copyUrl.setVisible(on);
            if (on) {
                auto r = opt(tr("Puerto y token", "Port and token"),
                             core.httpError().isNotEmpty() ? tr("Servidor no disponible: ", "Server unavailable: ") + core.httpError()
                                                           : tr("Escucha solo en este Mac (127.0.0.1). El puerto se aplica al reiniciar la app; un token nuevo invalida las URLs que ya tengas.",
                                                                "Listens on this Mac only (127.0.0.1). The port applies after restarting the app; a new token invalidates the URLs you have."),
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
        if (i == 0) return {"Stream Deck", tr("Con la acción de Atajos de Stream Deck, un botón por cadena y otro para el procesamiento.", "With Stream Deck's Shortcuts action: one button per chain and one for processing.")};
        if (i == 1) return {tr("Atajo de teclado", "Keyboard shortcut"), tr("En Atajos, Detalles del atajo › Añadir atajo de teclado. Funciona desde cualquier app.", "In Shortcuts, Shortcut Details › Add Keyboard Shortcut. Works from any app.")};
        return {tr("Siri y Spotlight", "Siri and Spotlight"), tr("Ejecuta tus atajos por su nombre, por ejemplo «Cadena NS10».", "Run your shortcuts by name, for example “NS10 chain”.")};
    }
    String cardNote(int i) const {
        return i == 0 ? tr("Devuelve el nombre de la cadena cargada. Si tenía cambios sin guardar, se descartan, igual que al elegirla en el menú.",
                           "Returns the name of the loaded chain. Unsaved changes are discarded, just as when choosing it from the menu.")
                      : tr("Es el mismo botón BYPASS de la ventana: desactivado, el audio pasa sin plugins y sin su latencia. Devuelve si queda activado o no.",
                           "It's the window's BYPASS button: when off, audio passes without plug-ins and their latency. Returns whether it ends up on.");
    }
    juce::StringArray cardOptions(int i) const {
        if (i == 0) return {tr("Cualquier cadena guardada", "Any saved chain"), tr("Siguiente", "Next"), tr("Anterior", "Previous"), tr("Preguntar al ejecutar", "Ask when run")};
        return {tr("Activar", "Turn on"), tr("Desactivar", "Turn off"), tr("Alternar", "Toggle")};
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
        drawLabel(g, tr("Acción ", "Action ") + String(i + 1), in.removeFromTop(14));
        in.removeFromTop(14);
        auto block = in.removeFromTop(58);
        panelBox(g, block, juce::Colour(0xff1c2230), juce::Colour(0xff2a3346), 12.f);
        auto b = block.reduced(14, 0);
        auto zh = b.removeFromLeft(28).withSizeKeepingCentre(28, 28);
        panelBox(g, zh, bg, juce::Colour(0xff2e333b), 7.f);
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
        if (i == 0) { word(tr("Cargar la cadena", "Load the chain")); token(chain); }
        else { token(tr("Alternar", "Toggle")); word(tr("el procesamiento", "processing")); }
        in.removeFromTop(14);
        g.setColour(muted);
        g.setFont(fonts::sans(12.f));
        g.drawText(tr("Opciones del parámetro", "Parameter options"), in.removeFromTop(18), juce::Justification::centredLeft);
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
        language.onClick = [this](int i) { auto p = core.uiPrefs(); p.language = i; core.setUiPrefs(p); };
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
        language.setItems({tr("Como el sistema", "Like the system"), u8("Español"), "English"});
        language.setSelected(prefs.language);
        for (int i = 0; i < kSwitches; ++i) sw[i].setToggleState(*flag(prefs, i), juce::dontSendNotification);
        resized();
    }
    void build() override {
        title(tr("Interfaz", "Interface"), tr("Qué información técnica ves. Todo se muestra por defecto; ocultar algo no lo desactiva: Zero Hijack sigue midiendo y aplicándolo.",
                                              "Which technical information you see. Everything is shown by default; hiding something doesn't turn it off: Zero Hijack keeps measuring and applying it."));
        // Language, in its own box.
        langBox = {x0, y, w, 64};
        const int lw = language.preferredWidth();
        language.setBounds(langBox.getRight() - 16 - lw, langBox.getCentreY() - 17, lw, 34);
        y += 64 + 22;
        const int colW = (w - 36) / 2;
        const int top = y;
        section(tr("Qué se muestra", "What's shown"), colW);
        for (int i = 0; i < 6; ++i) sw[i].setBounds(opt(switchText(i).first, switchText(i).second, 34, 20, 0, colW));
        const int leftEnd = y;
        y = top;
        items.push_back({Item::Section, u8(" "), {}, {x0 + colW + 36, y, colW, 14}});
        y += 18;
        for (int i = 6; i < kSwitches; ++i) sw[i].setBounds(opt(switchText(i).first, switchText(i).second, 34, 20, 0, colW, x0 + colW + 36));
        y = std::max(y, leftEnd);
    }
    void paintExtra(Graphics& g) override {
        panelBox(g, langBox, juce::Colour(0xff15181c), ctlLine, 10.f);
        auto l = langBox.reduced(16, 12).withTrimmedRight(language.getWidth() + 16);
        g.setColour(text);
        g.setFont(fonts::sans(13.f, 500));
        g.drawText(tr("Idioma", "Language"), l.removeFromTop(20), juce::Justification::centredLeft);
        g.setColour(muted);
        g.setFont(fonts::sans(12.f));
        g.drawText(tr("Se aplica al momento, también al menú de la barra y a las acciones de Atajos.", "Applies at once, including the menu bar and the Shortcuts actions."),
                   l, juce::Justification::centredLeft, true);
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
        case 0: return {tr("Desglose de latencia", "Latency breakdown"), tr("Cadena, driver, buffer, salida y cortes por separado, no solo el total", "Chain, driver, buffer, output and dropouts separately, not just the total")};
        case 1: return {tr("Latencia en muestras", "Latency in samples"), tr("Además de en milisegundos, en cada plugin", "As well as milliseconds, for each plug-in")};
        case 2: return {tr("Medidor de diferencia (Δ)", "Difference meter (Δ)"), tr("Cuánto sube o baja la cadena el pico y la sonoridad", "How much the chain raises or lowers peak and loudness")};
        case 3: return {tr("Sonoridad LUFS-S", "LUFS-S loudness"), tr("Junto a los picos de entrada y salida", "Next to the input and output peaks")};
        case 4: return {tr("Apps fuera de la cadena", "Apps outside the chain"), tr("Como filas en Aplicaciones, no solo en el aviso", "As rows in Apps, not just in the notice")};
        case 5: return {tr("Nivel por aplicación", "Per-app level"), tr("Un medidor fino bajo cada deslizador de app", "A thin meter under each app slider")};
        case 6: return {tr("Salud del driver", "Driver health"), tr("Margen mínimo, seguridad y ciclo, en muestras", "Minimum margin, safety and cycle, in samples")};
        case 7: return {tr("Copia sin procesar en la cadena", "Unprocessed copy in the chain"), tr("Muestra la derivación al analizador", "Shows the tap to the analyser")};
        case 8: return {tr("Frecuencias de corte", "Crossover frequencies"), tr("Editables en la barra de escucha", "Editable in the monitor bar")};
        case 9: return {tr("Formato y fabricante", "Format and maker"), tr("AU / VST3 y marca bajo cada plugin", "AU / VST3 and brand under each plug-in")};
        case 10: return {tr("Plugins, apps y escucha en el menú de la barra", "Plug-ins, apps and monitoring in the menu bar"), tr("Si no, el menú solo enseña estado y cadenas", "Otherwise the menu only shows status and chains")};
        case 11: return {tr("Barras animadas en el icono", "Animated icon bars"), tr("Las barras del menú de la barra siguen el nivel de salida", "The menu-bar bars follow the output level")};
        default: return {tr("Latencia total en la barra de menús", "Total latency in the menu bar"), tr("Junto al icono; el bypass se sigue mostrando", "Next to the icon; bypass is still shown")};
        }
    }
    Seg language;
    juce::ToggleButton sw[kSwitches];
    app::UiPrefs prefs;
    juce::Rectangle<int> langBox;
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
        g.drawText(tr("Ajustes", "Settings"), t, juce::Justification::centred);
        auto nav = navArea();
        g.setColour(bar);
        g.fillRect(nav);
        g.setColour(edge);
        g.fillRect(nav.getRight() - 1, nav.getY(), 1, nav.getHeight());
        static const char* svgs[] = {icons::sliders, icons::speaker, icons::layers, icons::pulse, icons::keyboard, icons::grid};
        auto n = nav.reduced(10, 14);
        for (int i = 0; i < int(pages.size()); ++i) {
            auto r = n.removeFromTop(34);
            n.removeFromTop(2);
            const bool on = i == current;
            if (on) { g.setColour(navOn); g.fillRoundedRectangle(r.toFloat(), 7.f); }
            icon(g, svgs[i], r.withTrimmedLeft(10).withWidth(16).withSizeKeepingCentre(16, 16).toFloat(), muted, 1.8f);
            g.setColour(on ? juce::Colours::white : soft);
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
        static const char* names[] = {"5a-settings-general", "6-settings-audio", "5c-settings-listen", "5d-settings-meters", "7-settings-shortcuts", "5-settings-interface"};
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
        case 2: return tr("Escucha aislada", "Isolated listening");
        case 3: return tr("Medidores", "Meters");
        case 4: return tr("Atajos", "Shortcuts");
        default: return tr("Interfaz", "Interface");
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

SettingsWindow::SettingsWindow(app::Core& c) : juce::DocumentWindow(tr("Ajustes", "Settings"), bg, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton) {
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
    platform::styleWindow(getPeer() ? getPeer()->getNativeHandle() : nullptr);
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
