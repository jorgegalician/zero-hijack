#include "Panels.h"
#include "Views.h"

#include "platform/Platform.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {

constexpr int kBar = 44, kRowH = 60, kColW = 124, kNameW = 190, kHead = 70, kPad = 24;

// Every input against every output: a lit square where sound goes, with its level and a send fader under it. A click on the
// square connects or cuts the route; the fader (or the wheel) moves the level. The same routes as the From and To rows of the
// drawers, seen all at once.
class MatrixView : public juce::Component, private juce::Timer {
public:
    explicit MatrixView(app::Core& c) : core(c) {
        setTitle(tr("matrix_title"));
        setFocusContainerType(juce::Component::FocusContainerType::focusContainer);
        reload();
        addChildComponent(entry);
        startTimerHz(6);
    }

    juce::Point<int> preferredSize() const {
        return {kNameW + int(cols.size()) * kColW + kPad, kBar + kHead + int(rows.size()) * kRowH + kPad};
    }

    ~MatrixView() override { entry.onFocusLost = nullptr; }

    void paint(Graphics& g) override {
        levels.clear();
        g.fillAll(bg);
        g.setColour(bar);
        g.fillRect(0, 0, getWidth(), kBar);
        g.setColour(panelLine);
        g.fillRect(0, kBar - 1, getWidth(), 1);
        g.setFont(fonts::sans(14.f, 600));
        g.setColour(text);
        g.drawText(tr("matrix_title"), 84, 0, 240, kBar, juce::Justification::centredLeft);

        const int top = kBar + kHead, gridW = int(cols.size()) * kColW, gridH = int(rows.size()) * kRowH;
        g.setFont(fonts::label());
        g.setColour(faint);
        g.drawText(tr("outputs_3a9e"), kNameW, kBar + 14, 200, 16, juce::Justification::centredLeft);
        g.drawText(tr("inputs_5c71"), kPad, top - 24, 160, 16, juce::Justification::centredLeft);
        // Column heads.
        for (size_t c = 0; c < cols.size(); ++c) {
            const int x = kNameW + int(c) * kColW;
            g.setFont(fonts::sans(13.f, 600));
            g.setColour(cols[c].muted ? dim : text);
            g.drawFittedText(cols[c].name, x + 8, top - 40, kColW - 16, 32, juce::Justification::centred, 2, 0.9f);
        }
        // Grid.
        g.setColour(panelLine);
        for (size_t r = 0; r <= rows.size(); ++r) g.fillRect(kPad, top + int(r) * kRowH, kNameW - kPad + gridW, 1);
        for (size_t c = 0; c <= cols.size(); ++c) g.fillRect(kNameW + int(c) * kColW, top - 8, 1, gridH + 8);
        for (size_t r = 0; r < rows.size(); ++r) {
            g.setFont(fonts::sans(14.f, 500));
            g.setColour(text);
            g.drawFittedText(rows[r].name, kPad, top + int(r) * kRowH, kNameW - kPad - 10, kRowH, juce::Justification::centredLeft, 1, 0.9f);
            for (size_t c = 0; c < cols.size(); ++c) paintCell(g, int(r), int(c));
        }
    }

    void resized() override { syncA11y(); }

    void mouseMove(const juce::MouseEvent& e) override {
        const auto cell = cellAt(e.getPosition());
        if (cell != hover) { hover = cell; repaint(); }
        const bool onLevel = std::any_of(levels.begin(), levels.end(), [&](const DbEntry::Field& f) { return f.r.contains(e.getPosition()); });
        setMouseCursor(onLevel ? juce::MouseCursor::IBeamCursor
                               : hover.x >= 0 && available(hover.y, hover.x) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }
    void mouseExit(const juce::MouseEvent&) override { if (drag.x < 0) { hover = {-1, -1}; repaint(); } }
    void mouseDown(const juce::MouseEvent& e) override {
        if (e.y < kBar) { if (getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), e.getNumberOfClicks() == 2); return; }
        const auto cell = cellAt(e.getPosition());
        if (cell.x < 0 || !available(cell.y, cell.x)) return;
        for (auto& f : levels)
            if (f.r.contains(e.getPosition())) { entry.begin(f); return; }
        float db = 0.f;
        if (connected(cell.y, cell.x, db) && faderHit(cell.y, cell.x).contains(e.getPosition())) {
            if (e.getNumberOfClicks() == 2) { setLevel(cell.y, cell.x, 0.f); core.broadcast(); repaint(); return; }
            drag = cell;
            mouseDrag(e);
            return;
        }
        toggle(cell.y, cell.x);
        core.broadcast();
        repaint();
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (drag.x < 0) return;
        const auto f = faderRect(drag.y, drag.x);
        const float pos = juce::jlimit(0.f, 1.f, float(e.x - f.getX()) / float(std::max(1, f.getWidth())));
        setLevel(drag.y, drag.x, snapUnity(kSendLaw.db(pos), e.mods));
        repaint();
    }
    void mouseUp(const juce::MouseEvent&) override {
        if (drag.x < 0) return;
        drag = {-1, -1};
        atUnity = false;
        core.broadcast();
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        const auto cell = cellAt(e.getPosition());
        float db = 0.f;
        if (cell.x < 0 || !available(cell.y, cell.x) || !connected(cell.y, cell.x, db)) return;
        const float step = e.mods.isShiftDown() ? 0.1f : 0.5f;
        setLevel(cell.y, cell.x, juce::jlimit(-60.f, 6.f, db + (w.deltaY > 0 ? step : -step)));
        core.broadcast();
        repaint();
    }

private:
    struct Row { String name, key; bool system = false; };
    struct Col { String name, dest; bool muted = false; };

    void timerCallback() override {
        if (!isShowing()) return;
        const auto before = rows.size() * 1000 + cols.size();
        reload();
        if (before != rows.size() * 1000 + cols.size() && onShape) onShape();
        syncA11y();
        repaint();
    }

    void reload() {
        rows.clear();
        cols.clear();
        rows.push_back({tr("system_5f1a"), {}, true});
        for (auto& in : core.inputPaths()) rows.push_back({in.name, in.name, false});
        cols.push_back({core.isPreview() ? String("Monitors A") : core.mainStripName(), "main", false});
        for (auto& o : core.outputPaths()) cols.push_back({o.name, o.name, o.muted});
        cols.push_back({"ZH Mic", "zh-mic", false});
    }

    // System cannot go to the virtual mic: it is what the apps there listen to, not a destination for the Mac's sound.
    bool available(int r, int c) const { return !(rows[size_t(r)].system && cols[size_t(c)].dest == "zh-mic"); }

    bool connected(int r, int c, float& db) const {
        const auto& row = rows[size_t(r)];
        const auto& dest = cols[size_t(c)].dest;
        if (row.system) { db = core.systemSendDb(dest); return db > -99.f; }
        db = core.routeDb(row.key, dest);
        return core.routeOn(row.key, dest);
    }

    void toggle(int r, int c) {
        const auto& row = rows[size_t(r)];
        const auto& dest = cols[size_t(c)].dest;
        float db = 0.f;
        const bool on = connected(r, c, db);
        if (row.system) core.setSystemSendDb(dest, on ? -100.f : 0.f);
        else core.setRouteOn(row.key, dest, !on);
    }

    void setLevel(int r, int c, float db) {
        const auto& row = rows[size_t(r)];
        const auto& dest = cols[size_t(c)].dest;
        if (row.system) core.setSystemSendDb(dest, db);
        else core.setRouteDb(row.key, dest, db);
    }

    // Faders catch on 0 dB, as in the drawer: within half a dB the value holds there and the trackpad ticks once.
    float snapUnity(float db, const juce::ModifierKeys& mods) {
        if (mods.isAltDown() || std::abs(db) >= 0.5f) { atUnity = false; return db; }
        if (!atUnity) { atUnity = true; platform::hapticTick(); }
        return 0.f;
    }

    juce::Rectangle<int> cellRect(int r, int c) const {
        return {kNameW + c * kColW + 1, kBar + kHead + r * kRowH + 1, kColW - 1, kRowH - 1};
    }

    // A connected cell: the lamp and level on top, the send fader under them.
    juce::Rectangle<int> faderRect(int r, int c) const {
        const auto b = cellRect(r, c);
        return {b.getX() + 14, b.getBottom() - 21, b.getWidth() - 28, 14};
    }
    juce::Rectangle<int> faderHit(int r, int c) const { return faderRect(r, c).expanded(4, 6); }
    juce::Rectangle<int> lampHit(int r, int c) const {
        float db = 0.f;
        const auto b = cellRect(r, c);
        return connected(r, c, db) ? b.withBottom(faderHit(r, c).getY()) : b;
    }

    juce::Point<int> cellAt(juce::Point<int> p) const {
        const int x = p.x - kNameW, y = p.y - (kBar + kHead);
        if (x < 0 || y < 0) return {-1, -1};
        const int c = x / kColW, r = y / kRowH;
        return c < int(cols.size()) && r < int(rows.size()) ? juce::Point<int>(c, r) : juce::Point<int>(-1, -1);
    }

    void paintCell(Graphics& g, int r, int c) {
        const auto b = cellRect(r, c);
        if (!available(r, c)) {
            g.setFont(fonts::sans(12.f));
            g.setColour(fainter);
            g.drawText(u8("—"), b, juce::Justification::centred);
            return;
        }
        if (hover.x == c && hover.y == r) { g.setColour(control); g.fillRect(b); }
        float db = 0.f;
        const bool on = connected(r, c, db);
        const String level = on ? dbText(db) : String();
        g.setFont(fonts::mono(13.f));
        const int tw = on ? textWidth(g.getCurrentFont(), level) : 0;
        const int groupW = 8 + (on ? 10 + tw : 0);
        const int x0 = b.getCentreX() - groupW / 2, cy = on ? b.getY() + 17 : b.getCentreY();
        const juce::Rectangle<float> sq(float(x0), float(cy - 4), 8.f, 8.f);
        if (on) {
            lamp(g, sq, green);
            g.setColour(text);
            g.drawText(level, x0 + 18, cy - 8, tw + 2, 16, juce::Justification::centredLeft);
            levels.push_back({{x0 + 14, cy - 10, tw + 10, 20}, -60.f, 6.f, true,
                              [this, r, c] { float v = 0.f; return size_t(r) < rows.size() && size_t(c) < cols.size() && connected(r, c, v) ? v : 0.f; },
                              [this, r, c](float v) { if (size_t(r) < rows.size() && size_t(c) < cols.size()) { setLevel(r, c, v); core.broadcast(); repaint(); } },
                              13.f});
            hFader(g, faderRect(r, c), kSendLaw.pos(db), text);
        } else {
            g.setColour(ctlEdge);
            g.drawRect(sq, 1.5f);
        }
    }

    static void lamp(Graphics& g, juce::Rectangle<float> r, juce::Colour c) { g.setColour(c); g.fillRect(r); }

    app::Core& core;
    std::vector<Row> rows;
    std::vector<Col> cols;
    juce::Point<int> hover{-1, -1};
    juce::Point<int> drag{-1, -1};
    DbEntry entry;
    std::vector<DbEntry::Field> levels;   // each connected cell's dB number, from the last paint: a click types a level   // the cell whose fader is being dragged
    bool atUnity = false;

    // VoiceOver and the keyboard: each cell is a toggle, and a connected one also a send slider.
    void syncA11y() {
        size_t n = 0;
        auto item = [&]() -> A11yItem& {
            if (n == a11yItems.size()) { a11yItems.push_back(std::make_unique<A11yItem>()); addAndMakeVisible(*a11yItems.back()); }
            return *a11yItems[n++];
        };
        auto fill = [&](A11yItem& it, int kind, const String& name, juce::Rectangle<int> r) {
            const bool rebuild = it.kind != kind || it.getTitle() != name;
            it.kind = kind;
            it.setTitle(name);
            it.setExplicitFocusOrder(int(n));
            it.setBounds(r);
            if (rebuild) it.invalidateAccessibilityHandler();
        };
        for (size_t r = 0; r < rows.size(); ++r)
            for (size_t c = 0; c < cols.size(); ++c) {
                const int ri = int(r), ci = int(c);
                if (!available(ri, ci)) continue;
                const String route = rows[r].name + u8(" → ") + cols[c].name;
                float db = 0.f;
                const bool on = connected(ri, ci, db);
                auto& t = item();
                t.on = on;
                t.press = [this, ri, ci] { if (size_t(ri) < rows.size() && size_t(ci) < cols.size()) { toggle(ri, ci); core.broadcast(); syncA11y(); repaint(); } };
                fill(t, 1, route, lampHit(ri, ci));
                if (!on) continue;
                auto& s = item();
                s.lo = -60.0;
                s.hi = 6.0;
                s.get = [this, ri, ci]() -> double { float v = 0.f; return size_t(ri) < rows.size() && size_t(ci) < cols.size() && connected(ri, ci, v) ? double(v) : -100.0; };
                s.set = [this, ri, ci](double v) { if (size_t(ri) < rows.size() && size_t(ci) < cols.size()) { setLevel(ri, ci, float(v)); core.broadcast(); repaint(); } };
                fill(s, 2, tr("a11y_send") + ": " + route, faderHit(ri, ci));
            }
        a11yItems.resize(n);
    }
    std::vector<std::unique_ptr<A11yItem>> a11yItems;

public:
    std::function<void()> onShape;   // the number of inputs or outputs changed: the window may want another size
};

}  // namespace

MatrixWindow::MatrixWindow(app::Core& c) : juce::DocumentWindow(tr("matrix_title"), bg, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton) {
    setUsingNativeTitleBar(true);
    auto* view = new MatrixView(c);
    const auto size = view->preferredSize();
    setContentOwned(view, true);
    view->setSize(std::max(560, size.x), std::max(300, size.y));
    setResizable(true, false);
    setResizeLimits(480, 260, 2200, 1400);
    centreWithSize(std::max(560, size.x), std::max(300, size.y));
    view->onShape = [this, view] {
        const auto s = view->preferredSize();
        setSize(std::max(560, s.x), std::max(300, s.y));
    };
}

void MatrixWindow::show() {
    if (!isOnDesktop()) addToDesktop(getDesktopWindowStyleFlags());
    setVisible(true);
    platform::styleWindow(getPeer() ? getPeer()->getNativeHandle() : nullptr, pal::bg.getARGB(), 44);
    toFront(true);
    juce::Process::makeForegroundProcess();
}

void MatrixWindow::snapshot(const juce::File& dir) {
    auto* v = dynamic_cast<MatrixView*>(getContentComponent());
    if (!v) return;
    const auto s = v->preferredSize();
    v->setSize(std::max(560, s.x), std::max(300, s.y));
    juce::PNGImageFormat png;
    auto img = v->createComponentSnapshot(v->getLocalBounds(), true, 2.0f);
    juce::FileOutputStream out(dir.getChildFile("9-matrix.png"));
    if (out.openedOk()) { out.setPosition(0); out.truncate(); png.writeImageToStream(img, out); }
}

}  // namespace zh::ui
