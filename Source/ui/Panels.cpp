#include "Panels.h"

#include <cmath>

#include "app/Text.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {

juce::Font font(float size, bool bold = false) {
    return juce::Font(juce::FontOptions(size, bold ? juce::Font::bold : juce::Font::plain));
}

String number(double v, int decimals) { return String(v, decimals).replace(".", ","); }

// Word-wrapped text that keeps its size (drawFittedText squeezes glyphs horizontally instead).
void wrapped(Graphics& g, const String& t, juce::Rectangle<int> r, juce::Font f, juce::Colour c,
             juce::Justification j = juce::Justification::topLeft) {
    juce::AttributedString as;
    as.setJustification(j);
    as.setWordWrap(juce::AttributedString::byWord);
    as.append(t, f, c);
    juce::TextLayout tl;
    tl.createLayout(as, float(r.getWidth()));
    tl.draw(g, r.toFloat());
}

void card(Graphics& g, juce::Rectangle<int> r, bool highlighted = false) {
    g.setColour(highlighted ? accent.withAlpha(0.10f) : surface);
    g.fillRoundedRectangle(r.toFloat(), 10.f);
    g.setColour(highlighted ? accent.withAlpha(0.45f) : line);
    g.drawRoundedRectangle(r.toFloat().reduced(0.5f), 10.f, 1.f);
}

void emptyState(Graphics& g, juce::Rectangle<int> area, const String& title, const String& sub) {
    auto c = area.withSizeKeepingCentre(std::min(area.getWidth() - 40, 460), 90);
    g.setColour(text);
    g.setFont(font(17.f, true));
    g.drawText(title, c.removeFromTop(30), juce::Justification::centred);
    wrapped(g, sub, c, font(13.5f), muted, juce::Justification::centredTop);
}

float dbPos(float lin, int range = 60) {
    if (lin <= 0.f) return 0.f;
    return juce::jlimit(0.f, 1.f, (20.f * std::log10(lin) + float(range)) / float(range));
}

}  // namespace

String fmtMs(double samples, double rate) {
    if (rate <= 0) return u8("—");
    const double ms = 1000.0 * samples / rate;
    return number(ms, ms < 10 ? 2 : 1) + " ms";
}

// ================================================================== meters

Meters::Meters(app::Core& c) : core(c) { startTimerHz(30); }

void Meters::timerCallback() {
    auto& m = core.engine().meters();
    const auto ms = core.meterSettings();
    rangeDb = ms.rangeDb;
    const int holdTicks = int(std::min(1e6, ms.holdSeconds * 30.0));
    const int win = juce::jlimit(1, kMaxWin, int(std::lround(ms.diffWindowSeconds * 30.0)));
    const float now[4] = {m.inL.exchange(0.f), m.inR.exchange(0.f), m.outL.exchange(0.f), m.outR.exchange(0.f)};
    for (int i = 0; i < 4; ++i) {
        level[i] = std::max(now[i], level[i] * 0.86f);
        if (now[i] >= hold[i]) { hold[i] = now[i]; holdAge[i] = 0; }
        else if (++holdAge[i] > holdTicks) hold[i] *= 0.93f;
    }
    for (int grp = 0; grp < 2; ++grp) peakMax[grp] = std::max({peakMax[grp], now[grp * 2], now[grp * 2 + 1]});
    histPos = (histPos + 1) % kMaxWin;
    for (int grp = 0; grp < 2; ++grp) {
        peakHist[grp][histPos] = std::max(now[grp * 2], now[grp * 2 + 1]);
        float mx = 0.f;
        for (int k = 0; k < win; ++k) mx = std::max(mx, peakHist[grp][(histPos - k + kMaxWin) % kMaxWin]);
        peakRecent[grp] = mx;
    }
    lufs[0] = m.lufsIn.load(std::memory_order_relaxed);
    lufs[1] = m.lufsOut.load(std::memory_order_relaxed);
    repaint();
}

void Meters::mouseDown(const juce::MouseEvent&) {
    peakMax[0] = peakMax[1] = 0.f;
}

namespace {
// "-3,2" with a typographic minus; "—" for silence.
String dbText(float db, bool silent) {
    if (silent) return u8("—");
    return number(db, 1).replace("-", u8("−"));
}
}  // namespace

void Meters::paint(Graphics& g) {
    auto area = getLocalBounds();
    const char* names[2] = {"ENTRADA", "SALIDA"};
    const int groupH = area.getHeight() / 3;
    for (int grp = 0; grp < 2; ++grp) {
        auto row = area.removeFromTop(groupH).reduced(0, 1);
        g.setColour(muted);
        g.setFont(font(10.5f, true));
        g.drawText(names[grp], row.removeFromLeft(62), juce::Justification::centredLeft);

        // Readouts on the right: peak (max since click) and short-term loudness.
        auto readout = row.removeFromRight(112);
        row.removeFromRight(8);
        const bool noPeak = peakMax[grp] <= 0.f;
        const float peakDb = noPeak ? 0.f : 20.f * std::log10(peakMax[grp]);
        const bool noLufs = lufs[grp] <= -150.f;
        auto line1 = readout.removeFromTop(readout.getHeight() / 2);
        g.setFont(font(10.5f, true));
        g.setColour(muted);
        g.drawText("PICO", line1.removeFromLeft(48), juce::Justification::centredLeft);
        g.setColour(peakDb >= -0.1f && !noPeak ? danger : text);
        g.setFont(font(12.5f, true));
        g.drawText(dbText(peakDb, noPeak) + u8(" dBFS"), line1, juce::Justification::centredRight);
        g.setFont(font(10.5f, true));
        g.setColour(muted);
        g.drawText("LUFS-S", readout.removeFromLeft(48), juce::Justification::centredLeft);
        g.setColour(text);
        g.setFont(font(12.5f, true));
        g.drawText(dbText(lufs[grp], noLufs), readout, juce::Justification::centredRight);
        for (int ch = 0; ch < 2; ++ch) {
            auto bar = row.removeFromTop(row.getHeight() / (2 - ch)).reduced(0, 2).toFloat();
            g.setColour(line);
            g.fillRoundedRectangle(bar, 2.f);
            const float v = dbPos(level[grp * 2 + ch], rangeDb);
            if (v > 0.f) {
                auto fill = bar.withWidth(std::max(2.f, bar.getWidth() * v));
                g.setGradientFill(juce::ColourGradient(accent, bar.getX(), 0.f, danger, bar.getRight(), 0.f, false));
                g.fillRoundedRectangle(fill, 2.f);
            }
            const float h = dbPos(hold[grp * 2 + ch], rangeDb);
            if (h > 0.02f) {
                g.setColour(h > 0.95f ? danger : text.withAlpha(0.7f));
                g.fillRect(bar.getX() + bar.getWidth() * h - 1.5f, bar.getY(), 1.5f, bar.getHeight());
            }
        }
    }

    // Difference out - in: sample peak (last second, live) and short-term loudness.
    auto row = area.reduced(0, 1);
    g.setColour(muted);
    g.setFont(font(10.5f, true));
    g.drawText("DIFERENCIA", row.removeFromLeft(62), juce::Justification::centredLeft);
    auto readout = row.removeFromRight(112);
    row.removeFromRight(8);
    const bool havePeak = peakRecent[0] > 0.f && peakRecent[1] > 0.f;
    const bool haveLufs = lufs[0] > -150.f && lufs[1] > -150.f;
    const float dPeak = havePeak ? 20.f * std::log10(peakRecent[1] / peakRecent[0]) : 0.f;
    const float dLufs = haveLufs ? lufs[1] - lufs[0] : 0.f;
    auto signedDb = [](float v, bool have) {
        if (!have) return u8("—");
        return (v > 0.05f ? String("+") : String()) + number(v, 1).replace("-", u8("−")) + u8(" dB");
    };
    auto line1 = readout.removeFromTop(readout.getHeight() / 2);
    g.setFont(font(10.5f, true));
    g.setColour(muted);
    g.drawText("PICO", line1.removeFromLeft(48), juce::Justification::centredLeft);
    g.setColour(text);
    g.setFont(font(12.5f, true));
    g.drawText(signedDb(dPeak, havePeak), line1, juce::Justification::centredRight);
    g.setFont(font(10.5f, true));
    g.setColour(muted);
    g.drawText("LUFS-S", readout.removeFromLeft(48), juce::Justification::centredLeft);
    g.setColour(text);
    g.setFont(font(12.5f, true));
    g.drawText(signedDb(dLufs, haveLufs), readout, juce::Justification::centredRight);

    // Two centred bars like the meters above: peak on top, short-term loudness below (each spans -12 .. +12 dB).
    const float diffs[2] = {dPeak, dLufs};
    const bool have[2] = {havePeak, haveLufs};
    for (int i = 0; i < 2; ++i) {
        auto bar = row.removeFromTop(row.getHeight() / (2 - i)).reduced(0, 2).toFloat();
        g.setColour(line);
        g.fillRoundedRectangle(bar, 2.f);
        const float mid = bar.getCentreX();
        if (have[i]) {
            const float frac = juce::jlimit(-1.f, 1.f, diffs[i] / 12.f);
            const float w = std::max(2.f, std::abs(frac) * bar.getWidth() * 0.5f);
            g.setColour(accent);
            g.fillRoundedRectangle(frac >= 0 ? mid : mid - w, bar.getY(), w, bar.getHeight(), 2.f);
        }
        g.setColour(text.withAlpha(0.7f));
        g.fillRect(mid - 0.75f, bar.getY(), 1.5f, bar.getHeight());
    }
}

// ================================================================== settings

class SettingsPanel::Page : public juce::Component, private juce::ChangeListener {
public:
    explicit Page(app::Core& c) : core(c) {
        for (auto* t : {&port, &edge[0], &edge[1], &edge[2], &edge[3]}) {
            addAndMakeVisible(*t);
            t->setFont(font(14.f));
            t->setIndents(10, 7);
            t->setSelectAllWhenFocused(true);
        }
        for (auto* b : {&mainPair, &analyzerPair, &bufferBox, &readDelay, &hold, &window, &range}) addAndMakeVisible(*b);
        addAndMakeVisible(analyzerOn);
        for (auto* b : {&login, &takeDefault}) addAndMakeVisible(*b);
        login.onClick = [this] {
            auto err = platform::setLaunchAtLogin(login.getToggleState());
            if (!err.empty()) juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, u8("Arranque con el sistema"), u8(err));
            changeListenerCallback(nullptr);
        };
        takeDefault.onClick = [this] { if (!updating) core.setTakeDefault(takeDefault.getToggleState()); };
        for (auto* b : {&resetEdges, &newToken}) addAndMakeVisible(*b);
        for (auto& e : edge) e.setJustification(juce::Justification::centred);

        for (int n : {0, 16, 32, 64, 128}) readDelay.addItem(n == 0 ? u8("Ninguno (mínima latencia)") : String(n) + " muestras", n + 1);
        const std::pair<double, const char*> holds[] = {{0.0, "Sin hold"}, {0.5, "0,5 s"}, {1.2, "1,2 s"}, {3.0, "3 s"}, {1e6, "Hasta el siguiente pico"}};
        for (size_t i = 0; i < 5; ++i) hold.addItem(u8(holds[i].second), int(i) + 1);
        const std::pair<double, const char*> windows[] = {{0.5, "0,5 s"}, {1.0, "1 s"}, {2.0, "2 s"}, {3.0, "3 s"}};
        for (size_t i = 0; i < 4; ++i) window.addItem(u8(windows[i].second), int(i) + 1);
        for (int db : {12, 18, 24, 36, 48, 60, 72, 90}) range.addItem(String(db) + " dB", db);

        bufferBox.addItem(u8("Dejar como está"), 1);
        for (int n : {32, 64, 128, 256, 512}) bufferBox.addItem(String(n) + " muestras", n);
        bufferBox.onChange = [this] {
            if (updating) return;
            const int id = bufferBox.getSelectedId();
            core.setBuffer(id == 1 ? 0u : uint32_t(id));
        };
        mainPair.onChange = [this] { if (!updating) applyOutputs(); };
        analyzerPair.onChange = [this] { if (!updating) applyOutputs(); };
        analyzerOn.onClick = [this] { if (!updating) applyOutputs(); };

        readDelay.onChange = [this] { if (!updating) core.setReadDelay(uint32_t(readDelay.getSelectedId() - 1)); };
        hold.onChange = [this] { if (!updating) { auto m = core.meterSettings(); m.holdSeconds = holdValues[hold.getSelectedId() - 1]; core.setMeterSettings(m); } };
        window.onChange = [this] { if (!updating) { auto m = core.meterSettings(); m.diffWindowSeconds = windowValues[window.getSelectedId() - 1]; core.setMeterSettings(m); } };
        range.onChange = [this] { if (!updating) { auto m = core.meterSettings(); m.rangeDb = range.getSelectedId(); core.setMeterSettings(m); } };

        auto applyPort = [this] { core.setHttpPort(port.getText().getIntValue()); };
        port.onReturnKey = applyPort;
        port.onFocusLost = applyPort;
        auto applyEdges = [this] {
            core.setMonitorEdges({edge[0].getText().replace(",", ".").getDoubleValue(), edge[1].getText().replace(",", ".").getDoubleValue(),
                                  edge[2].getText().replace(",", ".").getDoubleValue(), edge[3].getText().replace(",", ".").getDoubleValue()});
        };
        for (auto& e : edge) { e.onReturnKey = applyEdges; e.onFocusLost = applyEdges; }

        resetEdges.setButtonText("Restablecer");
        resetEdges.onClick = [this] { core.resetMonitorEdges(); };
        newToken.setButtonText("Regenerar token");
        newToken.onClick = [this] { core.regenerateToken(); };

        core.addChangeListener(this);
        changeListenerCallback(nullptr);
    }
    ~Page() override { core.removeChangeListener(this); }

    int layoutFor(int width) {
        width = std::max(width, 420);
        cards.clear();
        rows.clear();
        const int w = std::min(width, 760);
        int y = 0;
        auto beginCard = [&](const String& title, const String& sub) {
            cards.push_back({title, sub, {0, y, w, 0}});
            y += 62;
        };
        auto endCard = [&] {
            cards.back().area.setHeight(y - cards.back().area.getY() + 8);
            y += 8 + 14;
        };
        auto row = [&](const String& label, const String& hint, int controlW) {
            juce::Rectangle<int> r(20, y, w - 40, 62);
            rows.push_back({label, hint, r.withTrimmedRight(controlW + 16)});
            y += 62;
            return r.removeFromRight(controlW).withSizeKeepingCentre(controlW, 34);
        };

        beginCard(u8("Sistema"), u8("Cómo se integra Zero Hijack con macOS."));
        login.setBounds(row(u8("Arrancar con el sistema"), u8("Abre Zero Hijack al iniciar sesión, en la barra de menús."), 40).withSizeKeepingCentre(40, 24));
        takeDefault.setBounds(row(u8("Zero Hijack como salida de sonido del sistema"), u8("Lo pone como salida predeterminada de macOS para que todo el audio pase por la cadena, y devuelve la anterior al desactivarlo o al cerrar la app."), 40).withSizeKeepingCentre(40, 24));
        endCard();

        beginCard(u8("Salidas"), u8("A qué par de salidas de la interfaz va el audio."));
        mainPair.setBounds(row(u8("Escucha procesada"), u8("La salida que oyes: el audio del sistema después de pasar por la cadena de plugins."), 240));
        analyzerOn.setBounds(row(u8("Enviar una copia sin procesar"), u8("Sale antes de cualquier plugin, por ejemplo para un analizador. Si un plugin activo añade latencia, esta copia va por delante de lo que oyes."), 40).withSizeKeepingCentre(40, 24));
        analyzerPair.setBounds(row(u8("Salida de la copia"), u8("El par de salidas por el que sale la copia sin procesar."), 240));
        endCard();

        beginCard(u8("Interfaz de audio"), u8("Buffer de la interfaz y margen contra cortes."));
        bufferBox.setBounds(row(u8("Buffer"), u8("Zero Hijack lo fija mientras está abierta. Menos muestras es menos latencia y más carga de CPU."), 240));
        readDelay.setBounds(row(u8("Margen extra de lectura"), u8("Retiene la lectura unas muestras más: añade esa latencia pero evita cortes con buffers muy pequeños. Déjalo en «Ninguno» si no los oyes."), 240));
        endCard();

        beginCard(u8("Escucha aislada"), u8("Frecuencias de corte entre Lows, Low mids, Mids, Highs y Very highs (Hz)."));
        {
            auto r = row(u8("Cortes entre bandas"), u8("Cuatro frecuencias crecientes entre 30 Hz y 18 kHz, separadas al menos 1/3 de octava. Se aplican al momento."), 4 * 72 + 3 * 6 + 14 + 110);
            for (auto& e : edge) {
                e.setBounds(r.removeFromLeft(72));
                r.removeFromLeft(6);
            }
            r.removeFromLeft(8);
            resetEdges.setBounds(r.withSizeKeepingCentre(r.getWidth(), 34));
        }
        endCard();

        beginCard(u8("Medidores"), u8("Cómo se comportan las barras y la diferencia entre entrada y salida."));
        hold.setBounds(row(u8("Marca del pico"), u8("Cuánto se queda la marca del pico máximo en cada barra antes de caer."), 240));
        range.setBounds(row(u8("Rango de las barras"), u8("Cuántos dB por debajo de 0 dBFS abarcan las barras. Un rango corto (12–24 dB) da más detalle cerca de 0 dBFS."), 240));
        window.setBounds(row(u8("Ventana del pico de diferencia"), u8("Cuánto señal reciente mira la diferencia de pico entre salida y entrada. Más corta reacciona antes al tocar la ganancia."), 240));
        endCard();

        beginCard(u8("Control remoto"), u8("El servidor local que usa el Stream Deck. Solo escucha en este ordenador."));
        port.setBounds(row(u8("Puerto"), u8("Entre 1024 y 65535. Se guarda al momento y se aplica al reiniciar Zero Hijack; las URLs del Stream Deck cambian con él."), 140));
        newToken.setBounds(row(u8("Token de acceso"), u8("Invalida las URLs actuales del Stream Deck: tendrás que copiarlas de nuevo. Se aplica al momento."), 160));
        endCard();
        return y;
    }

    void resized() override { layoutFor(getWidth()); repaint(); }

    void paint(Graphics& g) override {
        for (auto& c : cards) {
            card(g, c.area);
            g.setColour(text);
            g.setFont(font(15.5f, true));
            g.drawText(c.title, c.area.getX() + 20, c.area.getY() + 14, c.area.getWidth() - 40, 24, juce::Justification::centredLeft);
            g.setColour(muted);
            g.setFont(font(13.f));
            g.drawText(c.sub, c.area.getX() + 20, c.area.getY() + 38, c.area.getWidth() - 40, 20, juce::Justification::centredLeft, true);
        }
        for (auto& r : rows) {
            g.setColour(text);
            g.setFont(font(14.f, true));
            g.drawText(r.label, r.area.getX(), r.area.getY() + 4, r.area.getWidth(), 20, juce::Justification::centredLeft, true);
            wrapped(g, r.hint, r.area.withTrimmedTop(25).withHeight(36), font(12.5f), muted);
        }
    }

private:
    struct Card { String title, sub; juce::Rectangle<int> area; };
    struct Row { String label, hint; juce::Rectangle<int> area; };

    void changeListenerCallback(juce::ChangeBroadcaster*) override {
        const juce::ScopedValueSetter<bool> guard(updating, true);
        const auto cfg = core.engineConfig();
        fillPairs();
        mainPair.setSelectedId(cfg.mainOut / 2 + 1, juce::dontSendNotification);
        analyzerPair.setSelectedId(cfg.analyzerOut / 2 + 1, juce::dontSendNotification);
        analyzerOn.setToggleState(cfg.analyzerEnabled, juce::dontSendNotification);
        analyzerPair.setEnabled(cfg.analyzerEnabled);
        bufferBox.setSelectedId(cfg.bufferFrames == 0 ? 1 : int(cfg.bufferFrames), juce::dontSendNotification);
        login.setToggleState(platform::launchAtLogin(), juce::dontSendNotification);
        takeDefault.setToggleState(core.takeDefault(), juce::dontSendNotification);
        if (!port.hasKeyboardFocus(true)) port.setText(String(core.httpPort()), false);
        readDelay.setSelectedId(int(cfg.readDelay) + 1, juce::dontSendNotification);
        if (readDelay.getSelectedId() == 0) readDelay.setText(String(int(cfg.readDelay)) + " muestras", juce::dontSendNotification);
        const auto edges = core.monitorEdges();
        for (size_t i = 0; i < 4; ++i)
            if (!edge[i].hasKeyboardFocus(true)) edge[i].setText(String(int(std::lround(edges[i]))), false);
        const auto m = core.meterSettings();
        auto nearest = [](const double* v, int n, double x) {
            int best = 0;
            for (int i = 1; i < n; ++i) if (std::abs(v[i] - x) < std::abs(v[best] - x)) best = i;
            return best + 1;
        };
        hold.setSelectedId(nearest(holdValues, 5, m.holdSeconds), juce::dontSendNotification);
        window.setSelectedId(nearest(windowValues, 4, m.diffWindowSeconds), juce::dontSendNotification);
        range.setSelectedId(m.rangeDb, juce::dontSendNotification);
    }

    void fillPairs() {
        const uint32_t n = core.deviceInfo().outChannels;
        if (n == filledFor) return;
        filledFor = n;
        mainPair.clear(juce::dontSendNotification);
        analyzerPair.clear(juce::dontSendNotification);
        for (uint32_t ch = 0; ch + 1 < std::max(n, 2u); ch += 2) {
            const String label = "Salidas " + String(ch + 1) + "/" + String(ch + 2);
            mainPair.addItem(label, int(ch / 2) + 1);
            analyzerPair.addItem(label, int(ch / 2) + 1);
        }
    }
    void applyOutputs() {
        core.setOutputs((std::max(1, mainPair.getSelectedId()) - 1) * 2, analyzerOn.getToggleState(),
                        (std::max(1, analyzerPair.getSelectedId()) - 1) * 2);
    }

    static inline const double holdValues[5] = {0.0, 0.5, 1.2, 3.0, 1e6};
    static inline const double windowValues[4] = {0.5, 1.0, 2.0, 3.0};

    app::Core& core;
    juce::TextEditor port, edge[4];
    juce::ComboBox mainPair, analyzerPair, bufferBox, readDelay, hold, window, range;
    uint32_t filledFor = 0;
    juce::TextButton resetEdges, newToken;
    juce::ToggleButton login, takeDefault, analyzerOn;
    std::vector<Card> cards;
    std::vector<Row> rows;
    bool updating = false;
};

SettingsPanel::SettingsPanel(app::Core& c) : page(std::make_unique<Page>(c)) {
    view.setViewedComponent(page.get(), false);
    view.setScrollBarsShown(true, false);
    addAndMakeVisible(view);
}

SettingsPanel::~SettingsPanel() { view.setViewedComponent(nullptr, false); }

void SettingsPanel::resized() {
    view.setBounds(getLocalBounds());
    const int w = view.getMaximumVisibleWidth();
    page->setSize(w, page->layoutFor(w));
}

// ================================================================== listen

ListenBar::ListenBar(app::Core& c) : core(c) {
    struct Def { const char* label; const char* key; bool channel; const char* tip; };
    static const Def defs[] = {
        {"Mono", "mono", true, "Suma L+R: lo que oye quien escucha en un solo altavoz"},
        {"L", "left", true, "Solo el canal izquierdo, en los dos altavoces"},
        {"R", "right", true, "Solo el canal derecho, en los dos altavoces"},
        {"Side", "side", true, "Solo la diferencia L−R (lo que no está en el centro)"},
        {"Lows", "lows", false, "Graves: por debajo de 150 Hz"},
        {"Low mids", "lowmids", false, "Medios graves: 150 Hz – 600 Hz"},
        {"Mids", "mids", false, "Medios: 600 Hz – 2,5 kHz"},
        {"Highs", "highs", false, "Agudos: 2,5 kHz – 8 kHz"},
        {"Very highs", "veryhighs", false, "Muy agudos: por encima de 8 kHz"},
    };
    for (auto& d : defs) {
        auto it = std::make_unique<Item>();
        it->key = d.key;
        it->isChannel = d.channel;
        it->button.setButtonText(u8(d.label));
        it->button.setTooltip(u8(d.tip) + u8(". Pulsa otra vez para quitarlo. Se puede combinar un canal con una banda."));
        it->button.onClick = [this, key = it->key] { core.toggleMonitor(key); };
        addAndMakeVisible(it->button);
        items.push_back(std::move(it));
    }
    normal.setButtonText("Normal");
    normal.setTooltip(u8("Vuelve a escuchar todo el estéreo y todo el rango de frecuencias"));
    makeGhost(normal);
    normal.onClick = [this] { core.toggleMonitor("off"); };
    addAndMakeVisible(normal);
    core.addChangeListener(this);
    changeListenerCallback(nullptr);
}

ListenBar::~ListenBar() { core.removeChangeListener(this); }

void ListenBar::changeListenerCallback(juce::ChangeBroadcaster*) {
    const auto ch = core.monitorChannel(), band = core.monitorBand();
    active = ch.isNotEmpty() || band.isNotEmpty();
    for (auto& it : items) {
        const bool on = it->key == (it->isChannel ? ch : band);
        it->button.getProperties().set("primary", on);
        it->button.repaint();
    }
    normal.setEnabled(active);
    repaint();
}

void ListenBar::resized() {
    auto r = getLocalBounds().reduced(14, 0);
    r.removeFromLeft(112);   // caption
    normal.setBounds(r.removeFromRight(84).withSizeKeepingCentre(84, 30));
    r.removeFromRight(10);
    for (size_t i = 0; i < items.size(); ++i) {
        if (i == 4) r.removeFromLeft(18);   // gap between the channel and the band group
        const int w = items[i]->isChannel ? (i == 0 || i == 3 ? 62 : 44) : (i == 5 || i == 8 ? 92 : 66);
        items[i]->button.setBounds(r.removeFromLeft(w).withSizeKeepingCentre(w, 30));
        r.removeFromLeft(6);
    }
}

void ListenBar::paint(Graphics& g) {
    auto r = getLocalBounds().reduced(0, 2);
    card(g, r, false);
    if (active) {
        g.setColour(amber.withAlpha(0.7f));
        g.drawRoundedRectangle(r.toFloat().reduced(0.5f), 10.f, 1.2f);
    }
    g.setColour(active ? amber : muted);
    g.setFont(font(10.5f, true));
    g.drawText(active ? u8("ESCUCHA AISLADA") : u8("ESCUCHA"), r.reduced(14, 0).removeFromLeft(112), juce::Justification::centredLeft);
}

// ================================================================== banner

void Banner::setMessages(std::vector<Message> m) {
    messages = std::move(m);
    repaint();
}

void Banner::paint(Graphics& g) {
    if (messages.empty()) return;
    auto r = getLocalBounds();
    g.setColour(surface);
    g.fillRoundedRectangle(r.toFloat(), 9.f);
    g.setColour(line);
    g.drawRoundedRectangle(r.toFloat().reduced(0.5f), 9.f, 1.f);
    auto inner = r.reduced(14, 8);
    for (auto& m : messages) {
        auto row = inner.removeFromTop(24);
        const auto c = m.level == Level::Error ? danger : m.level == Level::Warn ? warn : blue;
        g.setColour(c);
        g.fillEllipse(float(row.getX()), float(row.getCentreY()) - 4.f, 8.f, 8.f);
        g.setColour(m.level == Level::Info ? muted : text);
        g.setFont(font(13.5f));
        g.drawText(m.text, row.withTrimmedLeft(18), juce::Justification::centredLeft, true);
    }
}

// ================================================================== chain

class ChainPanel::Row : public juce::Component {
public:
    explicit Row(app::Core& c) : core(c) {
        addAndMakeVisible(on);
        for (auto* b : {&rename, &edit, &up, &down, &remove}) addAndMakeVisible(*b);
        edit.setButtonText("Editar");
        rename.setButtonText("Renombrar");
        rename.setTooltip(u8("Ponle un nombre propio a este plugin, por ejemplo «Corrección Sennheiser HD 650». Déjalo vacío para volver al original."));
        up.setButtonText(juce::CharPointer_UTF8("\xe2\x86\x91"));
        down.setButtonText(juce::CharPointer_UTF8("\xe2\x86\x93"));
        remove.setButtonText(juce::CharPointer_UTF8("\xe2\x9c\x95"));
        for (auto* b : {&up, &down, &remove}) makeGhost(*b);
        up.setTooltip(u8("Subir en la cadena"));
        down.setTooltip(u8("Bajar en la cadena"));
        remove.setTooltip(u8("Quitar de la cadena"));
        on.setTooltip(u8("Activar o desactivar este plugin (desactivado no añade latencia)"));
        on.onClick = [this] { core.setActive(id, on.getToggleState()); };
        edit.onClick = [this] { core.openEditor(id); };
        rename.onClick = [this] { askAlias(); };
        up.onClick = [this] { core.moveSlot(id, -1); };
        down.onClick = [this] { core.moveSlot(id, +1); };
        remove.onClick = [this] { const int sid = id; juce::MessageManager::callAsync([c = &core, sid] { c->removeSlot(sid); }); };
    }

    void update(const app::SlotView& s, double rate) {
        id = s.id;
        view = s;
        sampleRate = rate;
        on.setToggleState(s.active, juce::dontSendNotification);
        on.setEnabled(!s.failed);
        edit.setEnabled(!s.failed);
        repaint();
    }

    void resized() override {
        auto r = getLocalBounds().reduced(14, 0);
        on.setBounds(r.removeFromLeft(40).withSizeKeepingCentre(40, 24));
        remove.setBounds(r.removeFromRight(32).withSizeKeepingCentre(32, 30));
        down.setBounds(r.removeFromRight(32).withSizeKeepingCentre(32, 30));
        up.setBounds(r.removeFromRight(32).withSizeKeepingCentre(32, 30));
        r.removeFromRight(6);
        edit.setBounds(r.removeFromRight(70).withSizeKeepingCentre(70, 30));
        r.removeFromRight(6);
        rename.setBounds(r.removeFromRight(92).withSizeKeepingCentre(92, 30));
    }

    // Modal text prompt; an empty answer clears the alias.
    void askAlias() {
        auto* w = new juce::AlertWindow(u8("Renombrar plugin"), u8(view.pluginName) + u8(": el nombre solo cambia en Zero Hijack."), juce::MessageBoxIconType::NoIcon);
        w->addTextEditor("alias", u8(view.name == view.pluginName ? std::string() : view.name), u8("Nombre"));
        w->addButton(u8("Guardar"), 1, juce::KeyPress(juce::KeyPress::returnKey));
        w->addButton(u8("Cancelar"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
        const int sid = id;
        w->enterModalState(true, juce::ModalCallbackFunction::create([c = &core, w, sid](int result) {
            if (result == 1) c->setAlias(sid, w->getTextEditorContents("alias"));
        }), true);
    }

    void paint(Graphics& g) override {
        auto r = getLocalBounds().reduced(0, 3);
        card(g, r);
        const bool active = view.active && !view.failed;
        auto content = r.reduced(14, 0);
        content.removeFromLeft(52);
        content.removeFromRight(32 * 3 + 6 + 70 + 6 + 92 + 8);

        // Latency pill on the right of the text block.
        String pill;
        juce::Colour pillColour = muted;
        if (view.failed) { pill = u8("no se pudo cargar"); pillColour = danger; }
        else if (view.latency <= 0) pill = u8("sin latencia");
        else {
            pill = String(view.latency) + u8(" muestras · ") + fmtMs(view.latency, sampleRate);
            pillColour = active ? amber : muted;
        }
        const int pillW = textWidth(font(12.5f), pill) + 22;
        auto pillRect = content.removeFromRight(pillW).withSizeKeepingCentre(pillW, 24);
        g.setColour(pillColour.withAlpha(0.14f));
        g.fillRoundedRectangle(pillRect.toFloat(), 12.f);
        g.setColour(pillColour);
        g.setFont(font(12.5f));
        g.drawText(pill, pillRect, juce::Justification::centred);

        content.removeFromRight(12);
        g.setColour(view.failed ? danger : active ? juce::Colour(text) : muted);
        g.setFont(font(15.f, true));
        g.drawText(u8(view.name), content.removeFromTop(content.getHeight() / 2 + 6).withTrimmedTop(6), juce::Justification::bottomLeft, true);
        g.setColour(muted);
        g.setFont(font(12.5f));
        const String sub = u8(view.maker) + u8(" · ") + u8(view.format);
        g.drawText(view.name == view.pluginName ? sub : u8(view.pluginName) + u8(" · ") + sub, content, juce::Justification::topLeft, true);
    }

    int id = 0;
    app::Core& core;
    app::SlotView view{};
    double sampleRate = 48000;
    juce::ToggleButton on;
    juce::TextButton rename, edit, up, down, remove;
};

ChainPanel::ChainPanel(app::Core& c) : core(c) {
    list.setModel(this);
    list.setRowHeight(66);
    list.setOutlineThickness(0);
    addAndMakeVisible(list);
    for (auto* b : {&add, &refreshList, &scanVst3}) addAndMakeVisible(*b);
    addAndMakeVisible(scanStatus);
    add.setButtonText(u8("Añadir plugin…"));
    makePrimary(add);
    refreshList.setButtonText("Actualizar lista");
    scanVst3.setButtonText(u8("Escanear VST3…"));
    scanStatus.setColour(juce::Label::textColourId, muted);
    scanStatus.setFont(font(12.5f));
    add.onClick = [this] { showAddMenu(); };
    refreshList.setTooltip(u8("Vuelve a leer los Audio Units instalados (instantáneo)"));
    refreshList.onClick = [this] {
        const int n = core.plugins().quickListAudioUnits();
        scanStatus.setText(String(n) + u8(" Audio Units nuevos · ") + String(core.plugins().known().getNumTypes()) + " en total", juce::dontSendNotification);
        changeListenerCallback(nullptr);
    };
    scanVst3.setTooltip(u8("Carga cada VST3 instalado en procesos aparte para leer su descripción. Puede tardar bastante."));
    scanVst3.onClick = [this] {
        core.plugins().scanAsync(false, "VST3", [this](const String& m) { scanStatus.setText(m, juce::dontSendNotification); },
                                 [this] { scanStatus.setText(u8("Escaneo de VST3 terminado"), juce::dontSendNotification); });
        scanStatus.setText(u8("Escaneando VST3 en segundo plano…"), juce::dontSendNotification);
    };
    core.addChangeListener(this);
    changeListenerCallback(nullptr);
}

ChainPanel::~ChainPanel() { core.removeChangeListener(this); }

void ChainPanel::resized() {
    auto r = getLocalBounds();
    auto top = r.removeFromTop(36);
    add.setBounds(top.removeFromRight(150).withSizeKeepingCentre(150, 34));
    top.removeFromRight(8);
    scanVst3.setBounds(top.removeFromRight(140).withSizeKeepingCentre(140, 34));
    top.removeFromRight(8);
    refreshList.setBounds(top.removeFromRight(132).withSizeKeepingCentre(132, 34));
    titleArea = top;
    r.removeFromTop(34);   // subtitle
    scanStatus.setBounds(r.removeFromBottom(24));
    list.setBounds(r);
    emptyArea = r;
}

void ChainPanel::paint(Graphics& g) {
    g.setColour(text);
    g.setFont(font(18.f, true));
    g.drawText(u8("Cadena de plugins"), titleArea, juce::Justification::centredLeft);
    g.setColour(muted);
    g.setFont(font(13.f));
    g.drawText(u8("El audio pasa de arriba abajo. Un plugin desactivado se salta y no añade latencia."),
               getLocalBounds().withTrimmedTop(38).withHeight(26), juce::Justification::centredLeft, true);
    if (rows.empty())
        emptyState(g, emptyArea, u8("Todavía no hay plugins"), u8("Pulsa «Añadir plugin…» para elegir un Audio Unit o VST3 instalado. Mientras tanto el audio pasa directo."));
}

void ChainPanel::changeListenerCallback(juce::ChangeBroadcaster*) {
    rows = core.slots();
    list.updateContent();
    list.repaint();
    repaint();
    if (core.plugins().scanning() && scanStatus.getText().isEmpty()) scanStatus.setText(u8("Escaneando plugins…"), juce::dontSendNotification);
    else if (!core.plugins().scanning() && scanStatus.getText().startsWith("Escaneando"))
        scanStatus.setText(String(core.plugins().known().getNumTypes()) + " plugins conocidos", juce::dontSendNotification);
}

juce::Component* ChainPanel::refreshComponentForRow(int row, bool, juce::Component* existing) {
    if (row < 0 || row >= int(rows.size())) {
        delete existing;
        return nullptr;
    }
    auto* r = dynamic_cast<Row*>(existing);
    if (!r) {
        delete existing;
        r = new Row(core);
    }
    const auto info = core.deviceInfo();
    r->update(rows[size_t(row)], info.sampleRate > 0 ? info.sampleRate : 48000.0);
    return r;
}

void ChainPanel::showAddMenu() {
    auto effects = core.plugins().effects();
    if (effects.isEmpty()) {
        juce::PopupMenu m;
        m.addItem(u8("Aún no hay plugins: pulsa «Actualizar lista»"), false, false, nullptr);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&add));
        return;
    }
    std::map<String, juce::PopupMenu> byMaker;
    for (int i = 0; i < effects.size(); ++i) {
        auto& d = effects.getReference(i);
        byMaker[d.manufacturerName.isEmpty() ? String("Otros") : d.manufacturerName].addItem(
            i + 1, d.name + "  (" + d.pluginFormatName + ")");
    }
    juce::PopupMenu root;
    for (auto& [maker, sub] : byMaker) root.addSubMenu(maker, sub);
    root.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&add), [this, effects](int result) {
        if (result > 0) core.addPlugin(effects[result - 1]);
    });
}

// ================================================================== presets

class PresetsPanel::Row : public juce::Component {
public:
    explicit Row(app::Core& c) : core(c) {
        addAndMakeVisible(apply);
        addAndMakeVisible(remove);
        apply.setButtonText("Aplicar");
        remove.setButtonText("Borrar");
        makeGhost(remove);
        apply.onClick = [this] { core.applyPreset(name); };
        remove.onClick = [this] { const String n = name; juce::MessageManager::callAsync([c = &core, n] { c->deletePreset(n); c->sendChangeMessage(); }); };
    }
    void update(const String& n, bool current) {
        name = n;
        isCurrent = current;
        repaint();
    }
    void resized() override {
        auto r = getLocalBounds().reduced(14, 0);
        remove.setBounds(r.removeFromRight(76).withSizeKeepingCentre(76, 30));
        r.removeFromRight(6);
        apply.setBounds(r.removeFromRight(84).withSizeKeepingCentre(84, 30));
    }
    void paint(Graphics& g) override {
        auto r = getLocalBounds().reduced(0, 3);
        card(g, r, isCurrent);
        auto c = r.reduced(18, 0);
        c.removeFromRight(180);
        if (isCurrent) {
            auto tag = c.removeFromRight(64).withSizeKeepingCentre(60, 22);
            g.setColour(accent.withAlpha(0.18f));
            g.fillRoundedRectangle(tag.toFloat(), 11.f);
            g.setColour(accent);
            g.setFont(font(11.5f, true));
            g.drawText("ACTIVO", tag, juce::Justification::centred);
        }
        g.setColour(text);
        g.setFont(font(15.f, true));
        g.drawText(name, c, juce::Justification::centredLeft, true);
    }
    app::Core& core;
    String name;
    bool isCurrent = false;
    juce::TextButton apply, remove;
};

PresetsPanel::PresetsPanel(app::Core& c) : core(c) {
    list.setModel(this);
    list.setRowHeight(58);
    list.setOutlineThickness(0);
    addAndMakeVisible(list);
    addAndMakeVisible(nameField);
    addAndMakeVisible(save);
    nameField.setTextToShowWhenEmpty("Nombre del preset", faint);
    nameField.setFont(font(14.f));
    nameField.setIndents(10, 7);
    save.setButtonText("Guardar estado actual");
    makePrimary(save);
    save.onClick = [this] { core.savePreset(nameField.getText()); nameField.clear(); };
    nameField.onReturnKey = [this] { save.triggerClick(); };
    core.addChangeListener(this);
    changeListenerCallback(nullptr);
}

PresetsPanel::~PresetsPanel() { core.removeChangeListener(this); }

void PresetsPanel::resized() {
    auto r = getLocalBounds();
    r.removeFromTop(64);   // title and description
    auto row = r.removeFromTop(38);
    save.setBounds(row.removeFromRight(190).withSizeKeepingCentre(190, 36));
    row.removeFromRight(8);
    nameField.setBounds(row.withSizeKeepingCentre(row.getWidth(), 36));
    r.removeFromTop(12);
    list.setBounds(r);
    emptyArea = r;
}

void PresetsPanel::paint(Graphics& g) {
    g.setColour(text);
    g.setFont(font(18.f, true));
    g.drawText(u8("Presets de escucha de la cadena actual"), getLocalBounds().removeFromTop(32), juce::Justification::centredLeft);
    g.setColour(muted);
    g.setFont(font(13.f));
    g.drawText(u8("Un preset recuerda qué plugins de esta cadena están activos. Se guardan con la cadena. Cambiar de preset es instantáneo."),
               getLocalBounds().withTrimmedTop(34).withHeight(24), juce::Justification::centredLeft, true);
    if (names.isEmpty())
        emptyState(g, emptyArea, u8("Aún no hay presets"), u8("Activa los plugins que quieras, ponle un nombre arriba y pulsa «Guardar estado actual»."));
}

void PresetsPanel::changeListenerCallback(juce::ChangeBroadcaster*) {
    names = core.presetNames();
    list.updateContent();
    list.repaint();
    repaint();
}

juce::Component* PresetsPanel::refreshComponentForRow(int row, bool, juce::Component* existing) {
    if (row < 0 || row >= names.size()) {
        delete existing;
        return nullptr;
    }
    auto* r = dynamic_cast<Row*>(existing);
    if (!r) {
        delete existing;
        r = new Row(core);
    }
    r->update(names[row], names[row] == core.currentPreset());
    return r;
}

// ================================================================== saved chains

class ChainsPanel::Row : public juce::Component {
public:
    explicit Row(app::Core& c) : core(c) {
        addAndMakeVisible(load);
        addAndMakeVisible(remove);
        addChildComponent(saveChanges);   // only while the active chain differs from its file
        load.setButtonText("Cargar");
        remove.setButtonText("Borrar");
        saveChanges.setButtonText("Guardar cambios");
        saveChanges.setTooltip(u8("Sobrescribe esta cadena guardada con los plugins y ajustes actuales"));
        makePrimary(saveChanges);
        makeGhost(remove);
        saveChanges.onClick = [this] { const String n = name; juce::MessageManager::callAsync([c = &core, n] { c->saveChain(n); }); };
        load.onClick = [this] { core.loadChain(name); };
        remove.onClick = [this] { const String n = name; juce::MessageManager::callAsync([c = &core, n] { c->deleteChain(n); }); };
    }
    void update(const app::ChainInfo& info, bool isCurrent, bool isModified) {
        name = info.name;
        summary = info.summary;
        plugins = info.plugins;
        current = isCurrent;
        modified = isCurrent && isModified;
        load.setEnabled(!current || modified);
        load.setButtonText(modified ? u8("Restaurar") : String("Cargar"));
        saveChanges.setVisible(modified);
        resized();
        repaint();
    }
    void resized() override {
        auto r = getLocalBounds().reduced(14, 0);
        remove.setBounds(r.removeFromRight(76).withSizeKeepingCentre(76, 30));
        r.removeFromRight(6);
        load.setBounds(r.removeFromRight(92).withSizeKeepingCentre(92, 30));
        r.removeFromRight(6);
        saveChanges.setBounds(r.removeFromRight(132).withSizeKeepingCentre(132, 30));
    }
    void paint(Graphics& g) override {
        auto r = getLocalBounds().reduced(0, 3);
        card(g, r, current);
        auto c = r.reduced(18, 0);
        c.removeFromRight(192 + (modified ? 138 : 0));
        auto tag = [&](const String& label, juce::Colour colour) {
            const int w = textWidth(font(11.5f, true), label) + 20;
            auto t = c.removeFromRight(w).withSizeKeepingCentre(w, 22);
            g.setColour(colour.withAlpha(0.18f));
            g.fillRoundedRectangle(t.toFloat(), 11.f);
            g.setColour(colour);
            g.setFont(font(11.5f, true));
            g.drawText(label, t, juce::Justification::centred);
            c.removeFromRight(8);
        };
        if (modified) tag("MODIFICADA", warn);
        if (current) tag("ACTIVA", accent);
        g.setColour(text);
        g.setFont(font(15.f, true));
        g.drawText(name, c.removeFromTop(c.getHeight() / 2 + 4).withTrimmedTop(6), juce::Justification::bottomLeft, true);
        g.setColour(muted);
        g.setFont(font(12.5f));
        g.drawText(plugins == 0 ? u8("Sin plugins (audio directo)") : (plugins == 1 ? String("1 plugin: ") : String(plugins) + " plugins: ") + summary, c, juce::Justification::topLeft, true);
    }
    app::Core& core;
    String name, summary;
    int plugins = 0;
    bool current = false, modified = false;
    juce::TextButton load, remove, saveChanges;
};

ChainsPanel::ChainsPanel(app::Core& c) : core(c) {
    list.setModel(this);
    list.setRowHeight(66);
    list.setOutlineThickness(0);
    addAndMakeVisible(list);
    addAndMakeVisible(nameField);
    addAndMakeVisible(save);
    nameField.setTextToShowWhenEmpty(u8("Nombre de la cadena (p. ej. «Auriculares DT 990»)"), faint);
    nameField.setFont(font(14.f));
    nameField.setIndents(10, 7);
    save.setButtonText("Guardar cadena actual");
    makePrimary(save);
    save.onClick = [this] { core.saveChain(nameField.getText()); nameField.clear(); };
    nameField.onReturnKey = [this] { save.triggerClick(); };
    core.addChangeListener(this);
    changeListenerCallback(nullptr);
}

ChainsPanel::~ChainsPanel() { core.removeChangeListener(this); }

void ChainsPanel::resized() {
    auto r = getLocalBounds();
    r.removeFromTop(64);   // title and description
    auto row = r.removeFromTop(38);
    save.setBounds(row.removeFromRight(200).withSizeKeepingCentre(200, 36));
    row.removeFromRight(8);
    nameField.setBounds(row.withSizeKeepingCentre(row.getWidth(), 36));
    r.removeFromTop(12);
    list.setBounds(r);
    emptyArea = r;
}

void ChainsPanel::paint(Graphics& g) {
    g.setColour(text);
    g.setFont(font(18.f, true));
    g.drawText(u8("Cadenas guardadas"), getLocalBounds().removeFromTop(32), juce::Justification::centredLeft);
    g.setColour(muted);
    g.setFont(font(13.f));
    auto sub = getLocalBounds().withTrimmedTop(34).withHeight(24);
    if (loadStatus.isNotEmpty()) {
        g.setColour(amber);
        g.drawText(loadStatus, sub, juce::Justification::centredLeft, true);
    } else {
        g.drawText(u8("Una cadena guarda los plugins, su orden y su configuración exacta. Cámbiala desde aquí o desde el Stream Deck."),
                   sub, juce::Justification::centredLeft, true);
    }
    if (infos.empty())
        emptyState(g, emptyArea, u8("Aún no hay cadenas guardadas"),
                   u8("Monta la cadena en la pestaña «Cadena», ponle un nombre arriba y pulsa «Guardar cadena actual». Por ejemplo, una por cada par de auriculares o de altavoces."));
}

void ChainsPanel::changeListenerCallback(juce::ChangeBroadcaster*) {
    infos = core.chainInfos();
    loadStatus = core.chainLoadStatus();
    current = core.currentChain();
    modified = core.chainModified();
    list.updateContent();
    list.repaint();
    repaint();
}

juce::Component* ChainsPanel::refreshComponentForRow(int row, bool, juce::Component* existing) {
    if (row < 0 || row >= int(infos.size())) {
        delete existing;
        return nullptr;
    }
    auto* r = dynamic_cast<Row*>(existing);
    if (!r) {
        delete existing;
        r = new Row(core);
    }
    r->update(infos[size_t(row)], infos[size_t(row)].name == current, modified);
    return r;
}

// ================================================================== stream deck

class StreamDeckPanel::Row : public juce::Component {
public:
    Row() {
        addAndMakeVisible(copy);
        copy.setButtonText("Copiar URL");
        copy.onClick = [this] {
            juce::SystemClipboard::copyTextToClipboard(url);
            copy.setButtonText("Copiada");
            juce::Timer::callAfterDelay(1200, [safe = juce::Component::SafePointer<Row>(this)] { if (safe) safe->copy.setButtonText("Copiar URL"); });
        };
    }
    void update(const String& l, const String& u) {
        label = l;
        url = u;
        repaint();
    }
    void resized() override { copy.setBounds(getLocalBounds().reduced(14, 0).removeFromRight(104).withSizeKeepingCentre(104, 30)); }
    void paint(Graphics& g) override {
        auto r = getLocalBounds().reduced(0, 3);
        card(g, r);
        auto c = r.reduced(18, 8);
        c.removeFromRight(116);
        g.setColour(text);
        g.setFont(font(14.f, true));
        g.drawText(label, c.removeFromTop(c.getHeight() / 2), juce::Justification::bottomLeft, true);
        g.setColour(muted);
        g.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain)));
        g.drawText(url, c, juce::Justification::topLeft, true);
    }
    String label, url;
    juce::TextButton copy;
};

StreamDeckPanel::StreamDeckPanel(app::Core& c) : core(c) {
    list.setModel(this);
    list.setRowHeight(62);
    list.setOutlineThickness(0);
    addAndMakeVisible(list);
    addAndMakeVisible(regenerate);
    regenerate.setButtonText("Regenerar token");
    regenerate.setTooltip(u8("Invalida las URLs actuales: tendrás que volver a pegarlas en el Stream Deck"));
    regenerate.onClick = [this] { core.regenerateToken(); };
    core.addChangeListener(this);
    changeListenerCallback(nullptr);
}

StreamDeckPanel::~StreamDeckPanel() { core.removeChangeListener(this); }

void StreamDeckPanel::resized() {
    auto r = getLocalBounds();
    infoArea = r.removeFromTop(130);
    regenerate.setBounds(infoArea.reduced(16).removeFromTop(32).removeFromRight(140));
    r.removeFromTop(12);
    list.setBounds(r);
}

void StreamDeckPanel::paint(Graphics& g) {
    card(g, infoArea);
    auto r = infoArea.reduced(20, 14);
    g.setColour(text);
    g.setFont(font(15.5f, true));
    g.drawText(u8("Cómo conectarlo"), r.removeFromTop(24), juce::Justification::centredLeft);
    wrapped(g, u8("1. En el Stream Deck arrastra la acción «Website» (System → Website).\n"
                  "2. Pega la URL de la acción que quieras y marca «Access in background».\n"
                  "3. Al pulsar el botón el cambio es instantáneo y no se abre ninguna ventana."),
            r.removeFromTop(62), font(13.f), muted);
    g.setColour(serverOk ? accent : danger);
    g.fillEllipse(float(r.getX()), float(r.getBottom()) - 15.f, 8.f, 8.f);
    g.setColour(serverOk ? text : danger);
    g.setFont(font(12.5f));
    g.drawText(serverText, r.withTrimmedLeft(16), juce::Justification::bottomLeft, true);
}

void StreamDeckPanel::rebuild() {
    entries.clear();
    const String base = "http://127.0.0.1:" + String(core.httpPort());
    const String tail = "?token=" + core.token();
    auto url = [&](const String& path) { return base + path + tail; };
    for (auto& s : core.slots()) {
        const String n = u8(s.name);
        const String p = "/plugin/" + String(s.id);
        entries.push_back({n + u8(" — alternar"), url(p + "/toggle")});
        entries.push_back({n + u8(" — activar"), url(p + "/on")});
        entries.push_back({n + u8(" — desactivar"), url(p + "/off")});
    }
    for (auto& c : core.chainInfos()) entries.push_back({u8("Cadena: ") + c.name, url("/chain/" + juce::URL::addEscapeChars(c.name, false))});
    if (!core.chainInfos().empty()) {
        entries.push_back({"Cadena siguiente", url("/chain/next")});
        entries.push_back({"Cadena anterior", url("/chain/prev")});
    }
    for (auto& n : core.presetNames()) entries.push_back({"Preset: " + n, url("/preset/" + juce::URL::addEscapeChars(n, false))});
    entries.push_back({"Preset siguiente", url("/preset/next")});
    entries.push_back({"Preset anterior", url("/preset/prev")});
    entries.push_back({"Activar todos los plugins", url("/all/on")});
    entries.push_back({"Desactivar todos (audio directo)", url("/all/off")});
    entries.push_back({"Estado (JSON)", url("/status")});
}

void StreamDeckPanel::changeListenerCallback(juce::ChangeBroadcaster*) {
    serverOk = core.httpError().isEmpty();
    serverText = serverOk ? u8("Servidor activo en 127.0.0.1:") + String(core.httpPort()) + u8(" · solo accesible desde este Mac")
                          : u8("Servidor no disponible: ") + core.httpError();
    rebuild();
    list.updateContent();
    list.repaint();
    repaint();
}

juce::Component* StreamDeckPanel::refreshComponentForRow(int row, bool, juce::Component* existing) {
    if (row < 0 || row >= int(entries.size())) {
        delete existing;
        return nullptr;
    }
    auto* r = dynamic_cast<Row*>(existing);
    if (!r) {
        delete existing;
        r = new Row();
    }
    r->update(entries[size_t(row)].first, entries[size_t(row)].second);
    return r;
}

// ================================================================== graph

class GraphPanel::Canvas : public juce::Component {
public:
    explicit Canvas(app::Core& c) : core(c) {}

    static constexpr int kNodeMaxW = 178, kNodeMinW = 132, kNodeH = 78, kGap = 40, kMargin = 8, kTop = 44;

    int nodeCount() const { return 3 + int(core.slots().size()); }   // apps, driver, plugins..., output
    // Smallest width that still shows every node at its minimum size; below it the viewport scrolls.
    int preferredWidth() const { return kMargin * 2 + nodeCount() * (kNodeMinW + kGap) - kGap; }
    // Nodes grow up to a maximum when there is room, so a short chain does not look lost.
    int nodeW() const {
        const int avail = getWidth() - 2 * kMargin;
        return juce::jlimit(kNodeMinW, kNodeMaxW, (avail + kGap) / nodeCount() - kGap);
    }

    void paint(Graphics& g) override { paintAll(g); }

    // Height the content needs at the current width: a dry run of the drawing code on a throw-away image.
    int contentHeight() {
        juce::Image scratch(juce::Image::ARGB, 1, 1, false);
        Graphics g(scratch);
        return paintAll(g) + 24;
    }

    int paintAll(Graphics& g) {
        const int W = nodeW();
        const auto info = core.deviceInfo();
        const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        const auto cfg = core.engineConfig();
        const auto apps = core.audioApps();
        const auto slots = core.slots();
        const double driverFrames = core.driverAddedFrames();

        g.setColour(text);
        g.setFont(font(18.f, true));
        g.drawText(u8("Recorrido del audio"), kMargin, 0, 400, 30, juce::Justification::centredLeft);

        String deviceShort = info.name.empty() ? String("interfaz") : u8(info.name);
        if (deviceShort.contains(" (")) deviceShort = deviceShort.upToFirstOccurrenceOf(" (", false, false);

        int viaDriver = 0;
        for (auto& a : apps) viaDriver += a.viaDriver ? 1 : 0;

        auto nodeRect = [&](int i) { return juce::Rectangle<int>(kMargin + i * (W + kGap), kTop, W, kNodeH); };
        auto drawNode = [&](juce::Rectangle<int> r, const String& title, const String& sub, juce::Colour c, bool dim) {
            g.setColour(c.withAlpha(dim ? 0.07f : 0.16f));
            g.fillRoundedRectangle(r.toFloat(), 10.f);
            g.setColour(c.withAlpha(dim ? 0.35f : 0.9f));
            g.drawRoundedRectangle(r.toFloat().reduced(0.75f), 10.f, 1.5f);
            auto in = r.reduced(12, 9);
            wrapped(g, title, in.removeFromTop(36), font(14.f, true), dim ? muted : juce::Colour(text));
            g.setColour(dim ? faint : muted);
            g.setFont(font(12.f));
            g.drawText(sub, in, juce::Justification::bottomLeft, true);
        };
        auto arrow = [&](juce::Point<float> a, juce::Point<float> b) {
            g.setColour(faint);
            g.drawArrow(juce::Line<float>(a, b), 1.5f, 8.f, 8.f);
        };

        double cumulative = 0;
        int index = 0;
        drawNode(nodeRect(index), "Apps", viaDriver ? String(viaDriver) + (viaDriver == 1 ? " app suena" : " apps suenan") : u8("ninguna sonando"), violet, viaDriver == 0);
        ++index;

        auto driver = nodeRect(index);
        cumulative += driverFrames;
        drawNode(driver, "Zero Hijack", u8("driver · +") + String(int(driverFrames)) + " muestras", blue, false);
        arrow({float(nodeRect(0).getRight() + 4), float(driver.getCentreY())}, {float(driver.getX() - 4), float(driver.getCentreY())});
        // Under each node: what it adds (when it adds anything) and the running total up to that point.
        auto caption = [&](juce::Rectangle<int> r, double total, double added) {
            int y0 = r.getBottom() + 5;
            if (added > 0) {
                g.setColour(amber);
                g.setFont(font(11.5f, true));
                g.drawText("+" + fmtMs(added, rate), r.getX(), y0, r.getWidth(), 16, juce::Justification::centredLeft);
                y0 += 15;
            }
            g.setColour(faint);
            g.setFont(font(11.5f));
            g.drawText("Total " + fmtMs(total, rate), r.getX(), y0, r.getWidth(), 16, juce::Justification::centredLeft);
        };
        caption(driver, cumulative, driverFrames);
        ++index;

        for (auto& s : slots) {
            auto r = nodeRect(index);
            const bool dim = !s.active || s.failed;
            if (!dim) cumulative += s.latency;
            drawNode(r, u8(s.name), s.failed ? u8("no disponible") : s.active ? (s.latency ? String(s.latency) + " muestras" : u8("sin latencia")) : u8("desactivado"),
                     s.failed ? danger : accent, dim);
            arrow({float(nodeRect(index - 1).getRight() + 4), float(r.getCentreY())}, {float(r.getX() - 4), float(r.getCentreY())});
            caption(r, cumulative, dim ? 0 : s.latency);
            ++index;
        }

        auto out = nodeRect(index);
        drawNode(out, "Salidas " + String(cfg.mainOut + 1) + "/" + String(cfg.mainOut + 2), deviceShort, amber, false);
        arrow({float(nodeRect(index - 1).getRight() + 4), float(out.getCentreY())}, {float(out.getX() - 4), float(out.getCentreY())});
        caption(out, cumulative, 0);

        int y = kTop + kNodeH + 56;
        if (cfg.analyzerEnabled) {
            const int rawY = kTop + kNodeH + 54;
            auto raw = juce::Rectangle<int>(driver.getX(), rawY, W, kNodeH);
            const float bx = float(driver.getRight() - 28);
            g.setColour(faint);
            g.drawLine(bx, float(driver.getBottom()), bx, float(rawY) - 6.f, 1.5f);
            arrow({bx, float(rawY) - 14.f}, {bx, float(rawY) - 2.f});
            drawNode(raw, "Copia sin procesar", u8("sin plugins"), violet, false);
            auto rawOut = juce::Rectangle<int>(driver.getRight() + kGap, rawY, W, kNodeH);
            drawNode(rawOut, "Salidas " + String(cfg.analyzerOut + 1) + "/" + String(cfg.analyzerOut + 2), deviceShort, amber, false);
            arrow({float(raw.getRight() + 4), float(raw.getCentreY())}, {float(rawOut.getX() - 4), float(rawOut.getCentreY())});
            y = rawY + kNodeH + 28;
        }

        // Which apps reach the chain, which do not.
        auto chipRow = [&](const String& title, juce::Colour c, std::vector<String> chips) {
            if (chips.empty()) return;
            g.setColour(muted);
            g.setFont(font(12.5f, true));
            g.drawText(title, kMargin, y, getWidth() - 2 * kMargin, 20, juce::Justification::centredLeft);
            y += 24;
            int x = kMargin;
            g.setFont(font(13.f));
            for (auto& chip : chips) {
                const int w = textWidth(font(13.f), chip) + 24;
                if (x + w > getWidth() - kMargin) { x = kMargin; y += 32; }
                auto rr = juce::Rectangle<int>(x, y, w, 26);
                g.setColour(c.withAlpha(0.14f));
                g.fillRoundedRectangle(rr.toFloat(), 13.f);
                g.setColour(c);
                g.drawText(chip, rr, juce::Justification::centred);
                x += w + 8;
            }
            y += 42;
        };
        std::vector<String> inChain, outside;
        for (auto& a : apps) {
            if (a.viaDriver) inChain.push_back(u8(a.name));
            else outside.push_back(u8(a.name) + (a.viaInterface ? u8(" · directo a la interfaz") : a.otherDevice.empty() ? String() : u8(" · ") + u8(a.otherDevice)));
        }
        chipRow(u8("Pasan por la cadena"), accent, inChain);
        chipRow(u8("Fuera de la cadena (eligen otra salida)"), warn, outside);

        const double total = driverFrames + core.totalLatencySamples();
        g.setColour(text);
        g.setFont(font(16.f, true));
        g.drawText(u8("Latencia total añadida: ") + String(int(total)) + u8(" muestras · ") + fmtMs(total, rate), kMargin, y, getWidth() - 2 * kMargin, 24, juce::Justification::centredLeft);
    }

    app::Core& core;
};

GraphPanel::GraphPanel(app::Core& c) : core(c), canvas(std::make_unique<Canvas>(c)) {
    addAndMakeVisible(viewport);
    viewport.setViewedComponent(canvas.get(), false);
    viewport.setScrollBarsShown(true, true);
    core.addChangeListener(this);
}

GraphPanel::~GraphPanel() { core.removeChangeListener(this); }

void GraphPanel::resized() {
    viewport.setBounds(getLocalBounds());
    canvas->setSize(std::max(canvas->preferredWidth(), viewport.getMaximumVisibleWidth()), canvas->contentHeight());
}

void GraphPanel::changeListenerCallback(juce::ChangeBroadcaster*) {
    canvas->setSize(std::max(canvas->preferredWidth(), viewport.getMaximumVisibleWidth()), canvas->contentHeight());
    canvas->repaint();
}

// ================================================================== main component

namespace {
// Gives a tab's content room under the tab bar's divider line.
class Padded : public juce::Component {
public:
    explicit Padded(juce::Component* content) : inner(content) { addAndMakeVisible(*inner); }
    void resized() override { inner->setBounds(getLocalBounds().withTrimmedTop(18)); }
    std::unique_ptr<juce::Component> inner;
};
}  // namespace


MainComponent::MainComponent(app::Core& c) : core(c), meters(c), listen(c) {
    setLookAndFeel(&look);
    addAndMakeVisible(meters);
    addAndMakeVisible(listen);
    addAndMakeVisible(banner);
    addAndMakeVisible(tabs);
    addAndMakeVisible(useDriver);
    addAndMakeVisible(driverHit);
    driverHit.setTooltip(u8("Retraso que añade el driver al audio que pasa por Zero Hijack. No afecta a las apps que usan la interfaz directamente (por ejemplo Ableton si tiene la Babyface como salida)."));
    addAndMakeVisible(cutsHit);
    cutsHit.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    cutsHit.setTooltip(u8("Cortes: veces que el audio llegó tarde a la interfaz. Pulsa para ponerlo a cero y medir de nuevo."));
    cutsHit.addMouseListener(this, false);
    useDriver.setButtonText("Usar Zero Hijack ahora");
    makePrimary(useDriver);

    const auto bg0 = juce::Colours::transparentBlack;
    tabs.setTabBarDepth(42);
    tabs.addTab("Cadena", bg0, new Padded(new ChainPanel(core)), true);
    tabs.addTab("Cadenas", bg0, new Padded(new ChainsPanel(core)), true);
    tabs.addTab("Presets", bg0, new Padded(new PresetsPanel(core)), true);
    tabs.addTab("Stream Deck", bg0, new Padded(new StreamDeckPanel(core)), true);
    tabs.addTab("Grafo", bg0, new Padded(new GraphPanel(core)), true);
    tabs.addTab("Ajustes", bg0, new Padded(new SettingsPanel(core)), true);
    tabs.setOutline(0);
    tabs.setIndent(0);

    useDriver.onClick = [this] { core.takeDefaultNow(); };
    core.addChangeListener(this);
    setSize(980, 720);
    refresh();
}

MainComponent::~MainComponent() {
    core.removeChangeListener(this);
    setLookAndFeel(nullptr);
}

void MainComponent::paint(Graphics& g) {
    g.fillAll(bg);
    // Status line.
    auto h = headerArea;
    auto top = h.removeFromTop(32);
    g.setColour(statusColour);
    g.fillEllipse(float(top.getX()), float(top.getCentreY()) - 5.f, 10.f, 10.f);
    g.setColour(text);
    g.setFont(font(21.f, true));
    g.drawText(statusText, top.withTrimmedLeft(22), juce::Justification::centredLeft, true);
    // Latency figures.
    h.removeFromTop(8);
    int x = h.getX();
    for (auto& s : stats) {
        g.setColour(muted);
        g.setFont(font(10.5f, true));
        g.drawText(s.caption, x, h.getY(), kStatWidth, 14, juce::Justification::centredLeft);
        g.setColour(s.colour);
        g.setFont(font(20.f, true));
        g.drawText(s.value, x, h.getY() + 14, kStatWidth, 26, juce::Justification::centredLeft);
        x += kStatWidth;
    }
}

void MainComponent::resized() {
    auto r = getLocalBounds().reduced(24, 18);
    headerArea = r.removeFromTop(84);
    meters.setBounds(headerArea.removeFromRight(400).withHeight(80));
    headerArea.removeFromRight(16);
    r.removeFromTop(8);
    if (const int bh = banner.preferredHeight()) {
        banner.setVisible(true);
        banner.setBounds(r.removeFromTop(bh));
        r.removeFromTop(10);
    } else {
        banner.setVisible(false);
    }
    listen.setBounds(r.removeFromTop(46));
    r.removeFromTop(10);
    if (useDriver.isVisible()) {
        auto foot = r.removeFromBottom(46);
        foot.removeFromTop(10);
        useDriver.setBounds(foot.removeFromRight(190).withSizeKeepingCentre(190, 34));
    }
    tabs.setBounds(r);
    cutsHit.setBounds(headerArea.getX() + 3 * kStatWidth, headerArea.getY() + 40, kStatWidth, 42);
    driverHit.setBounds(headerArea.getX() + 1 * kStatWidth, headerArea.getY() + 40, kStatWidth, 42);
}

void MainComponent::mouseUp(const juce::MouseEvent& e) {
    if (e.eventComponent == &cutsHit && cutsHit.contains(e.getPosition())) core.resetCounters();
}

void MainComponent::snapshotTabs(const juce::File& dir) {
    dir.createDirectory();
    juce::PNGImageFormat png;
    for (int i = 0; i < tabs.getNumTabs(); ++i) {
        tabs.setCurrentTabIndex(i);
        refresh();
        auto img = createComponentSnapshot(getLocalBounds(), true, 2.0f);
        juce::FileOutputStream out(dir.getChildFile(String(i) + "-" + tabs.getTabNames()[i].toLowerCase().replaceCharacter(' ', '-') + ".png"));
        if (out.openedOk()) { out.setPosition(0); out.truncate(); png.writeImageToStream(img, out); }
    }
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster*) { refresh(); }

void MainComponent::refresh() {
    const auto info = core.deviceInfo();
    const double rate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
    statusText = core.statusLine();
    statusColour = core.running() ? accent : warn;
    if (!core.running() && core.statusLine().containsIgnoreCase("desconectada")) statusColour = danger;

    const double chainSamples = core.totalLatencySamples();
    const double driverSamples = core.driverAddedFrames();
    const double total = chainSamples + driverSamples;
    stats.clear();
    stats.push_back({"CADENA", fmtMs(chainSamples, rate), chainSamples > 0 ? amber : juce::Colour(text)});
    stats.push_back({"DRIVER", fmtMs(driverSamples, rate), text});
    stats.push_back({u8("TOTAL AÑADIDO"), fmtMs(total, rate), total * 1000.0 / rate <= 3.0 ? accent : amber});
    const auto late = core.engine().health().late.load();
    stats.push_back({"CORTES", String(late), late > 0 ? danger : juce::Colour(muted)});

    std::vector<Banner::Message> msgs;
    if (core.lastError().isNotEmpty()) msgs.push_back({Banner::Level::Error, core.lastError()});
    for (auto& c : core.conflicts()) msgs.push_back({Banner::Level::Warn, u8("Cierra ") + u8(c) + u8(": captura el mismo audio y se pisaría con Zero Hijack.")});
    if (!core.driverIsDefault() && core.running())
        msgs.push_back({Banner::Level::Warn, u8("El sonido del sistema no sale por Zero Hijack, así que no pasa por la cadena.")});
    String outside;
    for (auto& a : core.audioApps())
        if (!a.viaDriver) outside += (outside.isEmpty() ? "" : ", ") + u8(a.name);
    if (outside.isNotEmpty()) msgs.push_back({Banner::Level::Info, u8("Fuera de la cadena: ") + outside + u8(". Elige «Zero Hijack» como salida en esas apps.")});
    const int before = banner.preferredHeight();
    banner.setMessages(std::move(msgs));
    if (banner.preferredHeight() != before) resized();

    const bool needDriver = !core.driverIsDefault();
    if (needDriver != useDriver.isVisible()) {
        useDriver.setVisible(needDriver);
        resized();   // the footer only takes space while the button is there
    }
    repaint(headerArea);
}

// ================================================================== window and tray

MainWindow::MainWindow(app::Core& c) : juce::DocumentWindow("Zero Hijack", bg, juce::DocumentWindow::allButtons) {
    setUsingNativeTitleBar(true);
    setContentOwned(new MainComponent(c), true);
    setResizable(true, false);
    setResizeLimits(880, 600, 1600, 1200);
    centreWithSize(getWidth(), getHeight());
}

void MainWindow::show() {
    setVisible(true);
    toFront(true);
    juce::Process::makeForegroundProcess();
}

Tray::Tray(app::Core& c, std::function<void()> show, std::function<void()> q) : core(c), showWindow(std::move(show)), quit(std::move(q)) {
    item = std::make_unique<platform::StatusItem>([this] { return buildMenu(); });
}

std::vector<platform::MenuEntry> Tray::buildMenu() {
    using platform::MenuEntry;
    std::vector<MenuEntry> menu;
    auto info = [](const String& t) { MenuEntry e; e.title = t.toStdString(); e.enabled = false; return e; };
    auto separator = [] { MenuEntry e; e.separator = true; return e; };

    const auto dev = core.deviceInfo();
    const double rate = dev.sampleRate > 0 ? dev.sampleRate : 48000.0;
    const double total = core.totalLatencySamples() + core.driverAddedFrames();
    menu.push_back(info(core.statusLine()));
    menu.push_back(info(u8("Latencia añadida: ") + fmtMs(total, rate)));
    menu.push_back(separator());

    auto slots = core.slots();
    if (slots.empty()) {
        menu.push_back(info(u8("Sin plugins en la cadena")));
    } else {
        for (auto& s : slots) {
            const int id = s.id;
            MenuEntry e;
            e.title = (u8(s.name) + (s.latency > 0 ? "   " + String(s.latency) + " muestras" : String())).toStdString();
            e.checked = s.active;
            e.action = [this, id] { core.toggleActive(id); };
            menu.push_back(std::move(e));
        }
    }

    auto chains = core.chainInfos();
    if (!chains.empty()) {
        menu.push_back(separator());
        MenuEntry sub;
        sub.title = (u8("Cadenas") + (core.currentChain().isEmpty() ? String() : u8(": ") + core.currentChain())).toStdString();
        const auto cur = core.currentChain();
        for (auto& c : chains) {
            MenuEntry e;
            e.title = c.name.toStdString();
            e.checked = c.name == cur;
            const auto n = c.name;
            e.action = [this, n] { core.loadChain(n); };
            sub.children.push_back(std::move(e));
        }
        menu.push_back(std::move(sub));
    }

    auto presets = core.presetNames();
    if (!presets.isEmpty()) {
        MenuEntry sub;
        sub.title = (u8("Presets de escucha") + (core.currentPreset().isEmpty() ? String() : u8(": ") + core.currentPreset())).toStdString();
        for (auto& p : presets) {
            MenuEntry e;
            e.title = p.toStdString();
            e.checked = p == core.currentPreset();
            e.action = [this, p] { core.applyPreset(p); };
            sub.children.push_back(std::move(e));
        }
        menu.push_back(std::move(sub));
    }

    menu.push_back(separator());
    MenuEntry open;
    open.title = u8("Mostrar ventana").toStdString();
    open.action = showWindow;
    menu.push_back(std::move(open));
    MenuEntry exit;
    exit.title = u8("Salir de Zero Hijack").toStdString();
    exit.action = quit;
    menu.push_back(std::move(exit));
    return menu;
}

}  // namespace zh::ui
