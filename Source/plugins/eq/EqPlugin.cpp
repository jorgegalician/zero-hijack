#include "plugins/eq/EqPlugin.h"

#include <arm_neon.h>

#include "app/Text.h"
#include "plugins/eq/EqMath.h"
#include "ui/Look.h"
#include "ui/Views.h"
#include "ui/Widgets.h"

namespace zh::plugins {

namespace {

using juce::String;
namespace m = eq;

constexpr double kMaxPreampDb = 40.0;
constexpr double kFadeSeconds = 0.016;   // old and new settings are crossfaded over this long, so a change never clicks

// What the user sees and what is saved: every band, the preamp and which definition shapes the curve.
struct Model {
    std::vector<m::Band> bands;
    double preampDb = 0.0;   // used when autoPreamp is off
    bool autoPreamp = true;
    m::Definition definition = m::Definition::Analog;

    double effectivePreampDb(double fs) const { return autoPreamp ? m::autoPreampDb(bands, fs, definition) : preampDb; }
};

Model sanitized(Model x) {
    if (x.bands.size() > size_t(m::kMaxBands)) x.bands.resize(m::kMaxBands);
    for (auto& b : x.bands) b = m::clamped(b);
    x.preampDb = std::clamp(x.preampDb, -kMaxPreampDb, kMaxPreampDb);
    return x;
}

// What the audio thread runs: the active bands as second-order sections, in order, and the preamp as a gain.
struct Design {
    int n = 0;
    int slot[m::kMaxSections] = {};   // which state each section uses (band * 4 + stage), so a band keeps its state when others come and go
    m::Coeffs c[m::kMaxSections];
    double gain = 1.0;
    bool snap = false;                // adopt at once (the engine was just prepared), without a crossfade
};

struct Cascade {
    float64x2_t z1[m::kMaxSections], z2[m::kMaxSections];   // transposed direct form II, left and right in one register
    void clear() {
        for (int i = 0; i < m::kMaxSections; ++i) z1[i] = z2[i] = vdupq_n_f64(0.0);
    }
};

inline float64x2_t run(const Design& d, Cascade& s, float64x2_t x) {
    x = vmulq_n_f64(x, d.gain);
    for (int k = 0; k < d.n; ++k) {
        const m::Coeffs& c = d.c[k];
        const int i = d.slot[k];
        const float64x2_t y = vfmaq_n_f64(s.z1[i], x, c.b0);
        s.z1[i] = vfmsq_n_f64(vfmaq_n_f64(s.z2[i], x, c.b1), y, c.a1);
        s.z2[i] = vfmsq_n_f64(vmulq_n_f64(x, c.b2), y, c.a2);
        x = y;
    }
    return x;
}

String number(double v, int decimals, bool trim = false) {
    String s = u8(formatNumber(v, decimals, decimalSeparator()));
    if (trim && s.contains(u8(decimalSeparator()))) s = s.trimCharactersAtEnd("0").trimCharactersAtEnd(u8(decimalSeparator()));
    return s;
}
double parse(String t) {
    return t.replace(juce::CharPointer_UTF8("\xe2\x88\x92"), "-").replaceCharacter(',', '.').getDoubleValue();
}

class EqProcessor : public juce::AudioPluginInstance, public juce::ChangeBroadcaster {
public:
    EqProcessor()
        : juce::AudioPluginInstance(BusesProperties()
                                        .withInput("Input", juce::AudioChannelSet::stereo())
                                        .withOutput("Output", juce::AudioChannelSet::stereo())) {
        cur_.c[0] = {};
        stCur_.clear();
        stNext_.clear();
        publish(false);
    }

    // ---- the settings (message thread)
    Model model() const {
        const juce::ScopedLock sl(lock_);
        return model_;
    }
    void setModel(Model x) {
        {
            const juce::ScopedLock sl(lock_);
            model_ = sanitized(std::move(x));
            publish(false);
        }
        sendChangeMessage();
    }
    double sampleRate() const { return fs_.load(); }

    // ---- AudioProcessor
    void fillInPluginDescription(juce::PluginDescription& d) const override { d = eqDescription(); }
    const String getName() const override { return "Equalizer"; }

    void prepareToPlay(double rate, int) override {
        fs_.store(rate);
        const juce::ScopedLock sl(lock_);
        publish(true);
    }
    void releaseResources() override {}
    // The engine calls this while the device is stopped, before it starts again: a curve changed during the pause
    // applies at once instead of fading in over the first sound.
    void reset() override {
        if (mid_.load() & 4) {
            reader_ = mid_.exchange(reader_) & 3;
            cur_ = designs_[reader_];
        } else if (fadeLeft_ > 0) {
            cur_ = next_;
        }
        fadeLeft_ = 0;
        stCur_.clear();
        stNext_.clear();
    }
    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        return l.getMainInputChannelSet() == juce::AudioChannelSet::stereo() && l.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        juce::ScopedNoDenormals noDenormals;
        if (mid_.load() & 4) {   // a new design: take it
            reader_ = mid_.exchange(reader_) & 3;
            adopt(designs_[reader_]);
        }
        if (buffer.getNumChannels() < 2) return;
        if (cur_.n == 0 && cur_.gain == 1.0 && fadeLeft_ == 0) return;   // nothing to do: flat
        float* l = buffer.getWritePointer(0);
        float* r = buffer.getWritePointer(1);
        for (int i = 0, n = buffer.getNumSamples(); i < n; ++i) {
            const float64x2_t x = {double(l[i]), double(r[i])};
            float64x2_t y = run(cur_, stCur_, x);
            if (fadeLeft_ > 0) {
                const float64x2_t yn = run(next_, stNext_, x);
                y = vfmaq_n_f64(y, vsubq_f64(yn, y), 1.0 - double(fadeLeft_) / double(fadeTotal_));
                if (--fadeLeft_ == 0) {
                    cur_ = next_;
                    stCur_ = stNext_;
                }
            }
            l[i] = float(vgetq_lane_f64(y, 0));
            r[i] = float(vgetq_lane_f64(y, 1));
        }
    }

    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}

    void getStateInformation(juce::MemoryBlock& out) override {
        const Model x = model();
        juce::ValueTree t("ZeroHijackEq");
        t.setProperty("v", 1, nullptr);
        t.setProperty("preamp", x.preampDb, nullptr);
        t.setProperty("auto", x.autoPreamp, nullptr);
        t.setProperty("definition", int(x.definition), nullptr);
        for (auto& b : x.bands) {
            juce::ValueTree v("Band");
            v.setProperty("type", int(b.type), nullptr);
            v.setProperty("on", b.on, nullptr);
            v.setProperty("hz", b.hz, nullptr);
            v.setProperty("db", b.gainDb, nullptr);
            v.setProperty("q", b.q, nullptr);
            v.setProperty("slope", b.slope, nullptr);
            t.appendChild(v, nullptr);
        }
        juce::MemoryOutputStream s(out, false);
        t.writeToStream(s);
    }
    void setStateInformation(const void* data, int size) override {
        const auto t = juce::ValueTree::readFromData(data, size_t(size));
        if (!t.hasType("ZeroHijackEq")) return;
        Model x;
        x.preampDb = double(t.getProperty("preamp", 0.0));
        x.autoPreamp = bool(t.getProperty("auto", true));
        x.definition = int(t.getProperty("definition", 0)) == 1 ? m::Definition::Cookbook : m::Definition::Analog;
        for (auto v : t) {
            const int type = int(v.getProperty("type", 0));
            m::Band b;
            b.type = type == 1 ? m::Type::LowShelf : type == 2 ? m::Type::HighShelf : type == 3 ? m::Type::HighPass : type == 4 ? m::Type::LowPass : m::Type::Peak;
            b.on = bool(v.getProperty("on", true));
            b.hz = double(v.getProperty("hz", 1000.0));
            b.gainDb = double(v.getProperty("db", 0.0));
            b.q = double(v.getProperty("q", 0.71));
            b.slope = int(v.getProperty("slope", 12));
            x.bands.push_back(b);
        }
        setModel(std::move(x));
    }

private:
    // Message thread, with `lock_` held: designs the sections for the current settings and hands them to the audio thread
    // through a triple buffer (the writer fills the free buffer and swaps it with the middle one; the reader swaps back).
    void publish(bool snap) {
        const double fs = fs_.load();
        Design d;
        d.snap = snap;
        d.gain = juce::Decibels::decibelsToGain(model_.effectivePreampDb(fs));
        for (size_t i = 0; i < model_.bands.size(); ++i) {
            if (!m::isActive(model_.bands[i])) continue;
            const auto stages = m::sections(model_.bands[i], fs, model_.definition);
            for (size_t j = 0; j < stages.size(); ++j) {
                d.slot[d.n] = int(i) * m::kMaxSectionsPerBand + int(j);
                d.c[d.n++] = stages[j];
            }
        }
        designs_[writer_] = d;
        writer_ = mid_.exchange(writer_ | 4) & 3;
    }

    // Audio thread.
    void adopt(const Design& d) {
        const double fs = fs_.load();
        if (d.snap) {
            cur_ = d;
            stCur_.clear();
            fadeLeft_ = 0;
            return;
        }
        if (fadeLeft_ > 0) {   // a change while another is still fading: finish that one first
            cur_ = next_;
            stCur_ = stNext_;
        }
        bool wasActive[m::kMaxSections] = {}, willBe[m::kMaxSections] = {};
        for (int k = 0; k < cur_.n; ++k) wasActive[cur_.slot[k]] = true;
        for (int k = 0; k < d.n; ++k) willBe[d.slot[k]] = true;
        next_ = d;
        stNext_ = stCur_;   // the new sections carry on from where the old ones are
        for (int i = 0; i < m::kMaxSections; ++i)
            if (!wasActive[i] || !willBe[i]) stNext_.z1[i] = stNext_.z2[i] = vdupq_n_f64(0.0);   // a band that was off starts clean
        fadeTotal_ = fadeLeft_ = std::max(1, int(kFadeSeconds * fs));
    }

    juce::CriticalSection lock_;
    Model model_;
    std::atomic<double> fs_{48000.0};

    Design designs_[3];
    std::atomic<int> mid_{1};
    int writer_ = 0;   // message thread, under lock_
    int reader_ = 2;   // audio thread

    Design cur_, next_;
    Cascade stCur_, stNext_;
    int fadeLeft_ = 0, fadeTotal_ = 1;
};

// ---------------------------------------------------------------- editor
constexpr double kGraphDb = 15.0;   // the graph shows +-15 dB
constexpr int kRowH = 28;

String typeName(m::Type t) {
    if (t == m::Type::Peak) return tr("eq_type_peak");
    if (t == m::Type::LowShelf) return tr("eq_type_low_shelf");
    if (t == m::Type::HighShelf) return tr("eq_type_high_shelf");
    if (t == m::Type::HighPass) return tr("eq_type_high_pass");
    return tr("eq_type_low_pass");
}
constexpr m::Type kTypes[] = {m::Type::Peak, m::Type::LowShelf, m::Type::HighShelf, m::Type::HighPass, m::Type::LowPass};   // the Type menu, in order
int typeId(m::Type t) { return int(std::find(std::begin(kTypes), std::end(kTypes), t) - std::begin(kTypes)) + 1; }
m::Type typeOf(int id) { return kTypes[std::clamp(id, 1, 5) - 1]; }

// The curve, with a node per band: drag a node for frequency and gain, scroll over it for Q, double-click empty space to add
// a band and a node to remove it.
class Graph : public juce::Component {
public:
    std::function<Model()> getModel;
    std::function<void(Model)> setModel;
    std::function<void(int)> onSelect;
    std::function<double()> sampleRate;
    int selected = -1;

    void rebuild() {
        const Model x = getModel();
        const double fs = sampleRate();
        total.clear();
        own.clear();
        const auto sections = m::sectionsOf(x.bands, fs, x.definition);
        const int w = std::max(2, int(plot().getWidth() / 2));
        std::vector<m::Coeffs> one;
        if (selected >= 0 && selected < int(x.bands.size()) && m::isActive(x.bands[size_t(selected)]))
            one = m::sections(x.bands[size_t(selected)], fs, x.definition);
        definition = x.definition;
        for (int i = 0; i <= w; ++i) {
            const double hz = hzOf(plot().getX() + plot().getWidth() * float(i) / float(w));
            total.push_back(float(hz < 0.5 * fs ? m::curveDb(sections, hz, fs) : m::curveDb(sections, 0.5 * fs, fs)));
            if (!one.empty()) own.push_back(float(hz < 0.5 * fs ? m::curveDb(one, hz, fs) : m::curveDb(one, 0.5 * fs, fs)));
        }
        bands = x.bands;
        repaint();
    }

    void paint(juce::Graphics& g) override {
        using namespace ui;
        g.setColour(pal::well);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.f);
        const auto p = plot();
        g.setFont(fonts::mono(10.f, 500));
        // Faint grid: a line every decade step, brighter at the labelled frequencies, 0 dB brightest.
        for (int db = -int(kGraphDb); db <= int(kGraphDb); db += 5) {
            g.setColour(db == 0 ? pal::handle : pal::line.withAlpha(0.6f));
            g.drawHorizontalLine(int(yOf(db)), p.getX(), p.getRight());
            g.setColour(db == 0 ? pal::muted : pal::fainter);
            g.drawText((db > 0 ? "+" : "") + String(db), 0, int(yOf(db)) - 6, int(p.getX()) - 8, 12, juce::Justification::centredRight);
        }
        for (double hz : {20., 30., 40., 50., 60., 70., 80., 90., 100., 200., 300., 400., 500., 600., 700., 800., 900., 1000., 2000., 3000.,
                          4000., 5000., 6000., 7000., 8000., 9000., 10000., 20000.}) {
            const bool major = hz == 20 || hz == 50 || hz == 100 || hz == 200 || hz == 500 || hz == 1000 || hz == 2000 || hz == 5000 || hz == 10000 || hz == 20000;
            g.setColour(major ? pal::line : pal::line.withAlpha(0.35f));
            g.drawVerticalLine(int(xOf(hz)), p.getY(), p.getBottom());
            if (major) {
                g.setColour(pal::fainter);
                const int w = 36, x = std::clamp(int(xOf(hz)) - w / 2, 2, getWidth() - w - 2);   // the end labels stay inside
                g.drawText(hz >= 1000 ? String(int(hz / 1000)) + "k" : String(int(hz)), x, int(p.getBottom()) + 7, w, 12, juce::Justification::centred);
            }
        }
        auto curve = [&](const std::vector<float>& v, bool close) {
            juce::Path path;
            for (size_t i = 0; i < v.size(); ++i) {
                const float x = p.getX() + p.getWidth() * float(i) / float(v.size() - 1), y = yOf(v[i]);
                if (i == 0) path.startNewSubPath(x, y);
                else path.lineTo(x, y);
            }
            if (close) {
                path.lineTo(p.getRight(), yOf(0));
                path.lineTo(p.getX(), yOf(0));
                path.closeSubPath();
            }
            return path;
        };
        {
            juce::Graphics::ScopedSaveState s(g);
            g.reduceClipRegion(p.toNearestInt());
            if (own.size() > 1) {
                g.setColour(pal::accent.withAlpha(0.14f));
                g.fillPath(curve(own, true));
            }
            if (total.size() > 1) {
                g.setColour(pal::accent);
                g.strokePath(curve(total, false), juce::PathStrokeType(2.f, juce::PathStrokeType::curved));
            }
        }
        for (int i = 0; i < int(bands.size()); ++i) {
            const auto c = nodeCentre(bands[size_t(i)]);
            const bool sel = i == selected;
            g.setColour(juce::Colours::black.withAlpha(0.5f));
            g.fillEllipse(c.x - 6.f, c.y - 5.f, 12.f, 12.f);
            g.setColour(!bands[size_t(i)].on ? pal::handle : sel ? pal::accentSoft : pal::accent);
            g.fillEllipse(c.x - (sel ? 7.f : 5.f), c.y - (sel ? 7.f : 5.f), sel ? 14.f : 10.f, sel ? 14.f : 10.f);
            g.setColour(pal::bg);
            g.setFont(fonts::mono(8.f, 700));
            if (sel) g.drawText(String(i + 1), int(c.x) - 7, int(c.y) - 7, 14, 14, juce::Justification::centred);
        }
    }
    void resized() override { rebuild(); }

    void mouseDown(const juce::MouseEvent& e) override {
        dragging = hit(e.position);
        selected = dragging;
        if (onSelect) onSelect(selected);
        rebuild();
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (dragging < 0) return;
        Model x = getModel();
        if (dragging >= int(x.bands.size())) return;
        auto& b = x.bands[size_t(dragging)];
        b.hz = std::round(hzOf(e.position.x) * 10.0) / 10.0;
        if (!m::isCut(b.type)) b.gainDb = std::round(dbOf(e.position.y) * 10.0) / 10.0;   // a cut has no gain: its point only slides along the curve
        b = m::clamped(b);
        setModel(std::move(x));
    }
    void mouseUp(const juce::MouseEvent&) override { dragging = -1; }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        Model x = getModel();
        const int i = hit(e.position);
        if (i >= 0) {
            x.bands.erase(x.bands.begin() + i);
            selected = -1;
        } else if (int(x.bands.size()) < m::kMaxBands && plot().contains(e.position)) {
            m::Band b;
            b.hz = std::round(hzOf(e.position.x));
            b.gainDb = std::round(dbOf(e.position.y) * 10.0) / 10.0;
            b.q = 1.0;
            x.bands.push_back(m::clamped(b));
            selected = int(x.bands.size()) - 1;
        } else {
            return;
        }
        setModel(std::move(x));
        if (onSelect) onSelect(selected);
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        int i = hit(e.position);
        if (i < 0) i = selected;
        Model x = getModel();
        if (i < 0 || i >= int(x.bands.size())) return;
        auto& b = x.bands[size_t(i)];
        if (m::isCut(b.type) && b.slope != 12) return;   // Q shapes only the 12 dB/oct cut
        b.q = std::round(b.q * std::exp(std::clamp(double(w.deltaY), -0.5, 0.5)) * 100.0) / 100.0;
        b = m::clamped(b);
        setModel(std::move(x));
    }

private:
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedLeft(44.f).withTrimmedRight(18.f).withTrimmedTop(14.f).withTrimmedBottom(28.f); }
    float xOf(double hz) const { return plot().getX() + plot().getWidth() * float(std::log(hz / 20.0) / std::log(1000.0)); }
    double hzOf(float x) const { return 20.0 * std::pow(1000.0, double((x - plot().getX()) / plot().getWidth())); }
    float yOf(double db) const { return plot().getY() + plot().getHeight() * float((kGraphDb - std::clamp(db, -kGraphDb, kGraphDb)) / (2 * kGraphDb)); }
    double dbOf(float y) const { return kGraphDb - double((y - plot().getY()) / plot().getHeight()) * 2 * kGraphDb; }
    juce::Point<float> nodeCentre(const m::Band& b) const {
        double db = b.gainDb;
        if (m::isCut(b.type)) db = m::curveDb(m::sections(b, sampleRate(), definition), b.hz, sampleRate());   // on the curve, at the corner
        return {xOf(std::clamp(b.hz, 20.0, 20000.0)), yOf(db)};
    }
    int hit(juce::Point<float> p) const {
        int best = -1;
        float bestD = 11.f;
        for (int i = 0; i < int(bands.size()); ++i) {
            const float d = nodeCentre(bands[size_t(i)]).getDistanceFrom(p);
            if (d <= bestD) { bestD = d; best = i; }
        }
        return best;
    }

    std::vector<float> total, own;
    std::vector<m::Band> bands;
    m::Definition definition = m::Definition::Analog;
    int dragging = -1;
};

// One line of the band table.
class Row : public juce::Component {
public:
    std::function<void(int, std::function<void(m::Band&)>)> edit;
    std::function<void(int)> onSelect;
    std::function<void(int)> remove;
    bool selected = false;

    explicit Row(int i) : index(i) {
        addAndMakeVisible(on);
        on.setTitle("On");
        on.diameter = 22.f;
        on.onClick = [this] { const bool v = !last.on; edit(index, [v](m::Band& b) { b.on = v; }); };
        addAndMakeVisible(type);
        for (auto t : kTypes) type.addItem(typeName(t), typeId(t));
        type.onChange = [this] {
            const auto t = typeOf(type.getSelectedId());
            edit(index, [t](m::Band& b) { b.type = t; });
        };
        addChildComponent(slope);   // takes the place of the gain on a high or low pass
        slope.setTitle("dB/oct");
        for (int i = 0; i < int(std::size(m::kSlopes)); ++i) slope.addItem(String(m::kSlopes[i]) + " dB/oct", i + 1);
        slope.onChange = [this] {
            const int v = m::kSlopes[std::clamp(slope.getSelectedId(), 1, int(std::size(m::kSlopes))) - 1];
            edit(index, [v](m::Band& b) { b.slope = v; });
        };
        field(hz, "Hz", [](m::Band& b, double v) { b.hz = v; });
        field(gain, "dB", [](m::Band& b, double v) { b.gainDb = v; });
        field(q, "Q", [](m::Band& b, double v) { b.q = v; });
        addAndMakeVisible(del);
        ui::makeIconButton(del, ui::icons::close);
        del.onClick = [this] { remove(index); };
    }

    void show(const m::Band& b) {
        on.setState(b.on ? ui::PowerButton::State::On : ui::PowerButton::State::Off);
        for (juce::Component* c : {static_cast<juce::Component*>(&type), static_cast<juce::Component*>(&hz), static_cast<juce::Component*>(&gain), static_cast<juce::Component*>(&q)})
            c->setAlpha(b.on ? 1.f : 0.5f);   // an off band reads as off
        type.setSelectedId(typeId(b.type), juce::dontSendNotification);
        const bool cut = m::isCut(b.type);
        gain.setVisible(!cut);
        slope.setVisible(cut);
        slope.setSelectedId(int(std::find(std::begin(m::kSlopes), std::end(m::kSlopes), b.slope) - std::begin(m::kSlopes)) + 1, juce::dontSendNotification);
        q.setEnabled(!cut || b.slope == 12);   // Q shapes only the 12 dB/oct cut
        q.setAlpha(b.on && q.isEnabled() ? 1.f : 0.5f);
        slope.setAlpha(b.on ? 1.f : 0.5f);
        set(hz, number(b.hz, 2, true));
        set(gain, number(b.gainDb, 1));
        set(q, number(b.q, 2));
        last = b;
    }

    void paint(juce::Graphics& g) override {
        using namespace ui;
        if (selected) {
            g.setColour(pal::navOn);
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(0.f, 1.f), 6.f);
        }
        g.setColour(selected ? pal::accent : pal::muted);
        g.setFont(fonts::mono(11.f, 600));
        g.drawText(String(index + 1), cols(getLocalBounds()).num, juce::Justification::centred);
    }
    // The columns, shared with the table's header so the two line up.
    struct Cols {
        juce::Rectangle<int> on, num, type, hz, gain, q, del;
    };
    static Cols cols(juce::Rectangle<int> r) {
        r = r.reduced(8, 2);
        Cols c;
        c.on = r.removeFromLeft(28);
        c.num = r.removeFromLeft(32);
        c.type = r.removeFromLeft(170);
        r.removeFromLeft(12);
        c.hz = r.removeFromLeft(110);
        r.removeFromLeft(12);
        c.gain = r.removeFromLeft(110);
        r.removeFromLeft(12);
        c.q = r.removeFromLeft(110);
        r.removeFromLeft(12);
        c.del = r.removeFromLeft(24);
        return c;
    }
    void resized() override {
        const auto c = cols(getLocalBounds());
        on.setBounds(c.on);
        type.setBounds(c.type);
        hz.setBounds(c.hz);
        gain.setBounds(c.gain);
        slope.setBounds(c.gain);
        q.setBounds(c.q);
        del.setBounds(c.del);
    }
    void mouseDown(const juce::MouseEvent&) override { if (onSelect) onSelect(index); }

private:
    void field(juce::TextEditor& e, const char* title, std::function<void(m::Band&, double)> apply) {
        addAndMakeVisible(e);
        e.setTitle(title);
        e.setJustification(juce::Justification::centredRight);
        e.setFont(ui::fonts::mono(12.f, 500));
        e.setSelectAllWhenFocused(true);
        auto commit = [this, &e, apply] {
            const double v = parse(e.getText());
            edit(index, [&](m::Band& b) { apply(b, v); });
            show(last);   // shows the clamped value if the edit did not change the model
        };
        e.onReturnKey = commit;
        e.onFocusLost = commit;
        e.onEscapeKey = [this, &e] { show(last); e.giveAwayKeyboardFocus(); };
    }
    static void set(juce::TextEditor& e, const String& t) {
        if (!e.hasKeyboardFocus(true) && e.getText() != t) e.setText(t, false);
    }

    int index;
    m::Band last;
    ui::PowerButton on;
    juce::ComboBox type, slope;
    juce::TextEditor hz, gain, q;
    juce::TextButton del;
};

class EqEditor : public juce::AudioProcessorEditor, private juce::ChangeListener {
public:
    explicit EqEditor(EqProcessor& p) : juce::AudioProcessorEditor(p), proc(p) {
        setWantsKeyboardFocus(true);

        graph.getModel = [this] { return proc.model(); };
        graph.setModel = [this](Model x) { proc.setModel(std::move(x)); };
        graph.sampleRate = [this] { return proc.sampleRate(); };
        graph.onSelect = [this](int i) { select(i, true); };
        addAndMakeVisible(graph);

        for (auto* b : {&paste, &copy, &reset, &add}) addAndMakeVisible(*b);
        paste.setButtonText(tr("eq_paste"));
        copy.setButtonText(tr("eq_copy"));
        reset.setButtonText(tr("eq_reset"));
        add.setButtonText(tr("eq_add"));
        paste.onClick = [this] { pasteFilters(); };
        copy.onClick = [this] {
            const Model x = proc.model();
            juce::SystemClipboard::copyTextToClipboard(String(m::formatApo(x.effectivePreampDb(proc.sampleRate()), x.bands)));
        };
        reset.onClick = [this] { proc.setModel({}); select(-1, false); };
        add.onClick = [this] {
            Model x = proc.model();
            if (int(x.bands.size()) >= m::kMaxBands) return;
            m::Band b;
            b.q = 1.0;
            x.bands.push_back(b);
            const int last = int(x.bands.size()) - 1;
            proc.setModel(std::move(x));
            select(last, true);
        };

        addAndMakeVisible(outputGain);
        outputGain.setTitle(tr("eq_output_gain"));
        outputGain.minDb = -40.f;
        outputGain.maxDb = 12.f;
        outputGain.thumbPx = 16.f;
        outputGain.setWantsKeyboardFocus(true);
        outputGain.onChange = [this](float db) {   // moving it by hand takes it off Auto
            Model x = proc.model();
            x.preampDb = db;
            x.autoPreamp = false;
            proc.setModel(std::move(x));
        };
        addAndMakeVisible(autoPreamp);
        autoPreamp.setButtonText(tr("eq_auto"));
        autoPreamp.onClick = [this] {
            Model x = proc.model();
            x.autoPreamp = autoPreamp.getToggleState();
            if (!x.autoPreamp) x.preampDb = x.effectivePreampDb(proc.sampleRate());   // keep what it is now
            proc.setModel(std::move(x));
        };

        addAndMakeVisible(definition);
        definition.setTitle(tr("eq_definition"));
        definition.addItem(tr("eq_analog"), 1);
        definition.addItem(tr("eq_cookbook"), 2);
        definition.onChange = [this] {
            Model x = proc.model();
            x.definition = definition.getSelectedId() == 2 ? m::Definition::Cookbook : m::Definition::Analog;
            proc.setModel(std::move(x));
        };

        addAndMakeVisible(viewport);
        viewport.setViewedComponent(&holder, false);
        viewport.setScrollBarsShown(true, false);

        setSize(760, 604);
        proc.addChangeListener(this);
        refresh();
    }
    // Hosted AU / VST3 wrappers do this themselves; without it the processor keeps a dangling active editor and
    // refuses to create another one, so the window could not be opened again.
    ~EqEditor() override {
        proc.removeChangeListener(this);
        proc.editorBeingDeleted(this);
    }

    void paint(juce::Graphics& g) override {
        using namespace ui;
        g.fillAll(pal::bg);
        ui::drawLabel(g, "EQ", {20, 10, 60, 32}, pal::muted);
        ui::drawLabel(g, tr("eq_output_gain").toUpperCase(), {20, outputGain.getY(), 110, outputGain.getHeight()}, pal::muted);
        g.setColour(pal::strong);
        g.setFont(ui::fonts::mono(13.f, 600));
        g.drawText(ui::fmtGain(float(shownGainDb), false), outputGain.getRight() + 8, outputGain.getY(), 76, outputGain.getHeight(), juce::Justification::centredRight);
        ui::drawLabel(g, tr("eq_definition").toUpperCase(), {definition.getX() - 106, definition.getY(), 100, definition.getHeight()}, pal::muted, juce::Justification::centredRight);
        const auto area = viewport.getBounds();
        if (rows.isEmpty()) {   // nothing to list: say how to start
            ui::wrapped(g, tr("eq_hint"), area.withTrimmedTop(24).reduced(110, 0), ui::fonts::sans(13.f), pal::faint, juce::Justification::centredTop);
            return;
        }
        // table header, on the same columns as the rows
        const auto c = Row::cols({area.getX(), area.getY() - 24, area.getWidth(), 24});
        const auto right = juce::Justification::centredRight;
        ui::drawLabel(g, "#", c.num, pal::muted, juce::Justification::centred);
        ui::drawLabel(g, tr("eq_col_type").toUpperCase(), c.type.withTrimmedLeft(8), pal::muted);
        ui::drawLabel(g, "HZ", c.hz.withTrimmedRight(8), pal::muted, right);
        ui::drawLabel(g, "DB", c.gain.withTrimmedRight(8), pal::muted, right);
        ui::drawLabel(g, "Q", c.q.withTrimmedRight(8), pal::muted, right);
    }
    void resized() override {
        auto r = getLocalBounds().reduced(20, 10);
        auto head = r.removeFromTop(32);
        head.removeFromLeft(40);
        add.setBounds(head.removeFromRight(ui::buttonWidth(add)));
        head.removeFromRight(8);
        reset.setBounds(head.removeFromRight(ui::buttonWidth(reset)));
        head.removeFromRight(8);
        copy.setBounds(head.removeFromRight(ui::buttonWidth(copy)));
        head.removeFromRight(8);
        paste.setBounds(head.removeFromRight(ui::buttonWidth(paste)));
        r.removeFromTop(8);
        auto row2 = r.removeFromTop(28);
        row2.removeFromLeft(120);
        outputGain.setBounds(row2.removeFromLeft(200));
        row2.removeFromLeft(96);   // the figure
        autoPreamp.setBounds(row2.removeFromLeft(100));
        definition.setBounds(row2.removeFromRight(130));
        r.removeFromTop(8);
        graph.setBounds(r.removeFromTop(264));
        r.removeFromTop(30);
        viewport.setBounds(r);
        layoutRows();
    }
    bool keyPressed(const juce::KeyPress& k) override {
        if (k == juce::KeyPress('v', juce::ModifierKeys::commandModifier, 0)) { pasteFilters(); return true; }
        if ((k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) && selectedBand >= 0) { removeBand(selectedBand); return true; }
        return false;
    }

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override { refresh(); }

    void edit(int i, const std::function<void(m::Band&)>& f) {
        Model x = proc.model();
        if (i < 0 || i >= int(x.bands.size())) return;
        f(x.bands[size_t(i)]);
        proc.setModel(std::move(x));
    }
    void removeBand(int i) {
        Model x = proc.model();
        if (i < 0 || i >= int(x.bands.size())) return;
        x.bands.erase(x.bands.begin() + i);
        selectedBand = -1;
        proc.setModel(std::move(x));
    }
    void select(int i, bool scroll) {
        selectedBand = i;
        graph.selected = i;
        for (int k = 0; k < rows.size(); ++k) rows[k]->selected = k == i, rows[k]->repaint();
        if (scroll && i >= 0 && i < rows.size()) {
            const int top = i * kRowH, view = viewport.getViewHeight();
            auto pos = viewport.getViewPosition();
            if (top < pos.y) viewport.setViewPosition(0, top);
            else if (top + kRowH > pos.y + view) viewport.setViewPosition(0, top + kRowH - view);
        }
        graph.rebuild();
    }

    void pasteFilters() {
        const auto in = m::parseApo(juce::SystemClipboard::getTextFromClipboard().toStdString());
        if (in.bands.empty()) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("eq_paste_empty_title"), tr("eq_paste_empty_body"));
            return;
        }
        Model x;
        x.bands = in.bands;
        const double automatic = m::autoPreampDb(x.bands, proc.sampleRate(), x.definition);
        x.autoPreamp = !in.hasPreamp || std::abs(automatic - in.preampDb) < 0.15;   // the file's preamp is the automatic one, or its own
        x.preampDb = in.hasPreamp ? in.preampDb : automatic;
        proc.setModel(std::move(x));
        select(-1, false);
        if (in.skipped > 0)
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, tr("eq_paste_skipped_title"), tr("eq_paste_skipped_body"));
    }

    // Brings the controls up to date with the processor's settings.
    void refresh() {
        const Model x = proc.model();
        if (rows.size() != int(x.bands.size())) {
            rows.clear();
            for (int i = 0; i < int(x.bands.size()); ++i) {
                auto* row = rows.add(new Row(i));
                row->edit = [this](int k, std::function<void(m::Band&)> f) { edit(k, f); };
                row->remove = [this](int k) { removeBand(k); };
                row->onSelect = [this](int k) { select(k, false); };
                holder.addAndMakeVisible(row);
            }
            if (selectedBand >= int(x.bands.size())) selectedBand = -1;
            layoutRows();
            repaint();   // the header and the empty-state hint depend on whether there are rows
        }
        for (int i = 0; i < rows.size(); ++i) {
            rows[i]->show(x.bands[size_t(i)]);
            rows[i]->selected = i == selectedBand;
            rows[i]->repaint();
        }
        const double auto_ = x.effectivePreampDb(proc.sampleRate());
        shownGainDb = auto_;
        outputGain.setDb(float(auto_));
        outputGain.dimmed = x.autoPreamp;   // set by the EQ, not by hand
        outputGain.repaint();
        repaint(outputGain.getRight(), outputGain.getY(), 90, outputGain.getHeight());
        autoPreamp.setToggleState(x.autoPreamp, juce::dontSendNotification);
        definition.setSelectedId(x.definition == m::Definition::Cookbook ? 2 : 1, juce::dontSendNotification);
        add.setEnabled(int(x.bands.size()) < m::kMaxBands);
        graph.selected = selectedBand;
        graph.rebuild();
    }
    void layoutRows() {
        const int w = viewport.getMaximumVisibleWidth();
        holder.setSize(w, std::max(1, rows.size() * kRowH));
        for (int i = 0; i < rows.size(); ++i) rows[i]->setBounds(0, i * kRowH, w, kRowH);
    }

    EqProcessor& proc;
    Graph graph;
    juce::TextButton paste, copy, reset, add;
    ui::GainSlider outputGain;
    double shownGainDb = 0.0;
    juce::ToggleButton autoPreamp;
    juce::ComboBox definition;
    juce::Viewport viewport;
    juce::Component holder;
    juce::OwnedArray<Row> rows;
    int selectedBand = -1;
};

juce::AudioProcessorEditor* EqProcessor::createEditor() { return new EqEditor(*this); }

}  // namespace

juce::PluginDescription eqDescription() {
    juce::PluginDescription d;
    d.name = d.descriptiveName = "Equalizer";
    d.pluginFormatName = "Built-in";
    d.category = "EQ";
    d.manufacturerName = "Zero Hijack";
    d.version = JUCE_APPLICATION_VERSION_STRING;
    d.fileOrIdentifier = kEqId;
    d.uniqueId = d.deprecatedUid = String(kEqId).hashCode();
    d.numInputChannels = d.numOutputChannels = 2;
    return d;
}

std::unique_ptr<juce::AudioPluginInstance> createEq() { return std::make_unique<EqProcessor>(); }

}  // namespace zh::plugins
