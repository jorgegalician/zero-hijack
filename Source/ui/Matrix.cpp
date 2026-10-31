#include "Panels.h"
#include "Views.h"

#include "platform/Platform.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {

constexpr int kBar = 44, kRowH = 52, kColW = 124, kNameW = 190, kHead = 70, kPad = 24;

// Every input against every output: a lit square where sound goes, with its level. A click connects or cuts it, the wheel
// moves the level. The same routes as the From and To rows of the drawers, seen all at once.
class MatrixView : public juce::Component, private juce::Timer {
public:
    explicit MatrixView(app::Core& c) : core(c) {
        setTitle(tr("matrix_title"));
        reload();
        startTimerHz(6);
    }

    juce::Point<int> preferredSize() const {
        return {kNameW + int(cols.size()) * kColW + kPad, kBar + kHead + int(rows.size()) * kRowH + kPad};
    }

    void paint(Graphics& g) override {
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

    void mouseMove(const juce::MouseEvent& e) override {
        const auto cell = cellAt(e.getPosition());
        if (cell != hover) { hover = cell; repaint(); }
        setMouseCursor(hover.x >= 0 && available(hover.y, hover.x) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }
    void mouseExit(const juce::MouseEvent&) override { hover = {-1, -1}; repaint(); }
    void mouseDown(const juce::MouseEvent& e) override {
        if (e.y < kBar) { if (getPeer()) platform::dragWindow(getPeer()->getNativeHandle(), e.getNumberOfClicks() == 2); return; }
        const auto cell = cellAt(e.getPosition());
        if (cell.x < 0 || !available(cell.y, cell.x)) return;
        toggle(cell.y, cell.x);
        repaint();
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        const auto cell = cellAt(e.getPosition());
        float db = 0.f;
        if (cell.x < 0 || !available(cell.y, cell.x) || !connected(cell.y, cell.x, db)) return;
        const float step = e.mods.isShiftDown() ? 0.1f : 0.5f;
        setLevel(cell.y, cell.x, juce::jlimit(-60.f, 6.f, db + (w.deltaY > 0 ? step : -step)));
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
        core.broadcast();
    }

    void setLevel(int r, int c, float db) {
        const auto& row = rows[size_t(r)];
        const auto& dest = cols[size_t(c)].dest;
        if (row.system) core.setSystemSendDb(dest, db);
        else core.setRouteDb(row.key, dest, db);
        core.broadcast();
    }

    juce::Rectangle<int> cellRect(int r, int c) const {
        return {kNameW + c * kColW + 1, kBar + kHead + r * kRowH + 1, kColW - 1, kRowH - 1};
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
        const String level = on ? (db <= -99.f ? u8("−∞") : (db < -0.04f ? u8("−") + num(-db, 1) : (db > 0.04f ? "+" + num(db, 1) : num(0.0, 1)))) : String();
        g.setFont(fonts::mono(13.f));
        const int tw = on ? textWidth(g.getCurrentFont(), level) : 0;
        const int groupW = 8 + (on ? 10 + tw : 0);
        const int x0 = b.getCentreX() - groupW / 2, cy = b.getCentreY();
        const juce::Rectangle<float> sq(float(x0), float(cy - 4), 8.f, 8.f);
        if (on) {
            lamp(g, sq, green);
            g.setColour(text);
            g.drawText(level, x0 + 18, cy - 8, tw + 2, 16, juce::Justification::centredLeft);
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
