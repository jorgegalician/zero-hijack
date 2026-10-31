#pragma once

#include "ui/Look.h"

#include <functional>

namespace zh::ui {

// ---- accessibility (VoiceOver): the custom controls draw themselves, so they describe themselves here.
namespace a11y {
// A numeric value shown as a slider.
struct NumericValue : public juce::AccessibilityValueInterface {
    std::function<double()> get;
    std::function<void(double)> set;
    std::function<juce::String(double)> text;
    juce::Range<double> range;
    NumericValue(juce::Range<double> r, std::function<double()> g, std::function<void(double)> s, std::function<juce::String(double)> t)
        : get(std::move(g)), set(std::move(s)), text(std::move(t)), range(r) {}
    bool isReadOnly() const override { return false; }
    double getCurrentValue() const override { return get(); }
    void setValue(double v) override { set(juce::jlimit(range.getStart(), range.getEnd(), v)); }
    juce::String getCurrentValueAsString() const override { return text(get()); }
    void setValueAsString(const juce::String& s) override { set(juce::jlimit(range.getStart(), range.getEnd(), s.getDoubleValue())); }
    AccessibleValueRange getRange() const override { return {{range.getStart(), range.getEnd()}, 0.5}; }
};
// A choice among labelled items.
struct ChoiceValue : public juce::AccessibilityTextValueInterface {
    std::function<juce::StringArray()> items;
    std::function<int()> selected;
    std::function<void(int)> choose;
    ChoiceValue(std::function<juce::StringArray()> i, std::function<int()> s, std::function<void(int)> c) : items(std::move(i)), selected(std::move(s)), choose(std::move(c)) {}
    bool isReadOnly() const override { return false; }
    juce::String getCurrentValueAsString() const override { auto a = items(); const int i = selected(); return i >= 0 && i < a.size() ? a[i] : juce::String(); }
    void setValueAsString(const juce::String& v) override { const int i = items().indexOf(v); if (i >= 0) choose(i); }
};
}  // namespace a11y

// Segmented control (".seg"): a dark well with buttons; the selected one is lighter, or amber in "solo" style.
class Seg : public juce::Component, public juce::SettableTooltipClient {
public:
    enum class Style { Normal, Solo, Mono };
    std::function<void(int)> onClick;
    Seg() { setMouseCursor(juce::MouseCursor::PointingHandCursor); }

    void setItems(const juce::StringArray& labels) {
        if (labels == items) return;
        items = labels;
        repaint();
    }
    void setSelected(int i) { if (i != selected) { selected = i; repaint(); } }
    int getSelected() const { return selected; }
    void setStyle(Style s) { style = s; repaint(); }
    void setFill(bool f) { fill = f; }   // buttons share the width equally (menu-bar panel)
    void setFontSize(float px) { fontPx = px; }
    void setItemTips(juce::StringArray t) { tips = std::move(t); }

    int preferredWidth() const {
        int w = 8;
        for (auto& t : items) w += textWidth(font(), t) + 22 + 2;
        return w;
    }

    void paint(juce::Graphics& g) override {
        auto r = getLocalBounds().toFloat().reduced(0.5f);
        g.setColour(pal::well);
        g.fillRoundedRectangle(r, 8.f);
        g.setColour(pal::ctlEdge);
        g.drawRoundedRectangle(r, 8.f, 1.f);
        layout();
        for (int i = 0; i < items.size(); ++i) {
            const auto b = rects[size_t(i)].toFloat();
            const bool on = i == selected;
            const bool solo = on && style == Style::Solo;
            if (on) {
                g.setColour(solo ? pal::altered : pal::ctlLine);
                g.fillRoundedRectangle(b, 5.f);
            } else if (i == hover) {
                g.setColour(pal::control);
                g.fillRoundedRectangle(b, 5.f);
            }
            g.setColour(solo ? pal::onAltered : on ? pal::strong : pal::dim);
            g.setFont(style == Style::Mono ? fonts::mono(fontPx, 500) : fonts::sans(fontPx, solo ? 600 : 500));
            g.drawText(items[i], rects[size_t(i)], juce::Justification::centred, false);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override { setHover(indexAt(e.getPosition())); }
    void mouseExit(const juce::MouseEvent&) override { setHover(-1); }
    void mouseUp(const juce::MouseEvent& e) override {
        const int i = indexAt(e.getPosition());
        if (i >= 0 && onClick && e.mouseWasClicked()) onClick(i);
    }
    juce::String getTooltip() override {
        const int i = indexAt(getMouseXYRelative());
        return i >= 0 && i < tips.size() ? tips[i] : juce::String();
    }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::comboBox, juce::AccessibilityActions{},
            juce::AccessibilityHandler::Interfaces{std::make_unique<a11y::ChoiceValue>([this] { return items; }, [this] { return selected; },
                                                                                       [this](int i) { selected = i; repaint(); if (onClick) onClick(i); })});
    }

private:
    juce::Font font() const { return style == Style::Mono ? fonts::mono(fontPx, 500) : fonts::sans(fontPx, 500); }
    void layout() {
        rects.clear();
        auto r = getLocalBounds().reduced(4, 3);
        if (fill) {
            const int n = std::max(1, items.size());
            const int w = (r.getWidth() - (n - 1) * 2) / n;
            for (int i = 0; i < n; ++i) { rects.push_back(r.removeFromLeft(i == n - 1 ? r.getWidth() : w)); r.removeFromLeft(2); }
        } else {
            for (auto& t : items) { rects.push_back(r.removeFromLeft(textWidth(font(), t) + 22)); r.removeFromLeft(2); }
        }
    }
    int indexAt(juce::Point<int> p) {
        layout();
        for (size_t i = 0; i < rects.size(); ++i)
            if (rects[i].expanded(1, 3).contains(p)) return int(i);
        return -1;
    }
    void setHover(int i) { if (i != hover) { hover = i; repaint(); } }

    juce::StringArray items, tips;
    std::vector<juce::Rectangle<int>> rects;
    int selected = -1, hover = -1;
    Style style = Style::Normal;
    bool fill = false;
    float fontPx = 13.f;
};


// App volume: 4 px track, cyan fill, unity mark at 80 %, white thumb. Double click returns to 0 dB.
class GainSlider : public juce::Component {
public:
    std::function<void(float)> onChange;   // dB
    float minDb = -60.f, maxDb = 12.f;
    float level = -1.f;                    // 0..1 thin meter under the track; < 0 hides it
    bool dimmed = false;
    float thumbPx = 14.f;

    void setDb(float d) { if (!dragging && d != db) { db = d; repaint(); } }
    float getDb() const { return db; }

    // Position along the track for a gain: 0 dB sits at 80 %, the cut below it is curved so the useful range is wide.
    float posFor(float d) const {
        if (d >= 0.f) return 0.8f + 0.2f * std::min(1.f, d / maxDb);
        const float t = std::max(0.f, (d - minDb) / -minDb);
        return 0.8f * std::pow(t, 1.77f);
    }
    float dbFor(float pos) const {
        pos = juce::jlimit(0.f, 1.f, pos);
        if (pos >= 0.8f) return maxDb * (pos - 0.8f) / 0.2f;
        return minDb + -minDb * std::pow(pos / 0.8f, 1.f / 1.77f);
    }

    void paint(juce::Graphics& g) override {
        auto r = trackArea();
        const float alpha = dimmed ? 0.5f : 1.f;
        g.setColour(pal::track.withMultipliedAlpha(alpha));
        g.fillRoundedRectangle(r, 2.f);
        const float p = posFor(db);
        g.setColour(pal::accent.withMultipliedAlpha(alpha));
        g.fillRoundedRectangle(r.withWidth(r.getWidth() * p), 2.f);
        g.setColour(pal::handle);
        g.fillRect(r.getX() + r.getWidth() * 0.8f, r.getCentreY() - 7.f, 1.f, 14.f);
        if (level >= 0.f) {
            auto m = juce::Rectangle<float>(r.getX(), r.getBottom() + 7.f, r.getWidth(), 3.f);
            g.setColour(pal::meterBg);
            g.fillRoundedRectangle(m, 1.5f);
            g.setColour(pal::green);
            g.fillRoundedRectangle(m.withWidth(m.getWidth() * juce::jlimit(0.f, 1.f, level)), 1.5f);
        }
        const float x = r.getX() + r.getWidth() * p;
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.fillEllipse(x - thumbPx / 2, r.getCentreY() - thumbPx / 2 + 1.f, thumbPx, thumbPx);
        g.setColour(juce::Colours::white.withMultipliedAlpha(dimmed ? 0.7f : 1.f));
        g.fillEllipse(x - thumbPx / 2, r.getCentreY() - thumbPx / 2, thumbPx, thumbPx);
    }

    void mouseDown(const juce::MouseEvent& e) override { dragging = true; set(dbFor(posAt(e.x))); }
    void mouseDrag(const juce::MouseEvent& e) override { set(dbFor(posAt(e.x))); }
    void mouseUp(const juce::MouseEvent&) override { dragging = false; }
    void mouseDoubleClick(const juce::MouseEvent&) override { set(0.f); }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { set(db + (w.deltaY > 0 ? 0.5f : -0.5f)); }
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::slider, juce::AccessibilityActions{},
            juce::AccessibilityHandler::Interfaces{std::make_unique<a11y::NumericValue>(juce::Range<double>(minDb, maxDb), [this] { return double(db); },
                                                                                       [this](double v) { set(float(v)); },
                                                                                       [](double v) { return juce::String(v, 1) + " dB"; })});
    }
    bool keyPressed(const juce::KeyPress& k) override {
        if (k.getKeyCode() == juce::KeyPress::leftKey || k.getKeyCode() == juce::KeyPress::downKey) { set(db - 0.5f); return true; }
        if (k.getKeyCode() == juce::KeyPress::rightKey || k.getKeyCode() == juce::KeyPress::upKey) { set(db + 0.5f); return true; }
        return false;
    }

private:
    juce::Rectangle<float> trackArea() const {
        const float y = level >= 0.f ? float(getHeight()) / 2.f - 5.f : float(getHeight()) / 2.f - 2.f;
        return {thumbPx / 2, y, float(getWidth()) - thumbPx, 4.f};
    }
    float posAt(int x) const { auto r = trackArea(); return (float(x) - r.getX()) / r.getWidth(); }
    void set(float d) {
        d = juce::jlimit(minDb, maxDb, std::round(d * 2.f) / 2.f);
        if (d == db) return;
        db = d;
        repaint();
        if (onChange) onChange(db);
    }
    float db = 0.f;
    bool dragging = false;
};

// Round per-plugin power button: green when active, grey when off, red on error.
class PowerButton : public juce::Button {
public:
    enum class State { Off, On, Error };
    PowerButton() : juce::Button("power") {}
    float diameter = 30.f;
    void setState(State s) { if (s != state) { state = s; repaint(); } }
    void paintButton(juce::Graphics& g, bool over, bool) override {
        auto r = getLocalBounds().toFloat().withSizeKeepingCentre(diameter, diameter);
        juce::Colour fill = pal::themed(juce::Colour(0xff15181c)), border = pal::themed(juce::Colour(0xff2e333b)), fg = pal::fainter;
        if (state == State::On) { fill = pal::themed(juce::Colour(0xff10241a)); border = pal::themed(juce::Colour(0xff2a5a43)); fg = pal::green; }
        if (state == State::Error) { fill = pal::themed(juce::Colour(0xff241212)); border = pal::themed(juce::Colour(0xff5a2a2a)); fg = pal::themed(juce::Colour(0xffff7a7a)); }
        if (state == State::On) {
            g.setColour(pal::green.withAlpha(0.08f));
            g.fillEllipse(r.expanded(3.f));
        }
        g.setColour(over ? fill.brighter(0.1f) : fill);
        g.fillEllipse(r);
        g.setColour(border);
        g.drawEllipse(r.reduced(0.5f), 1.f);
        icon(g, icons::power, r.withSizeKeepingCentre(diameter * 0.45f, diameter * 0.45f), fg, 2.4f);
    }

private:
    State state = State::Off;
};

// Mute (M) and solo (S) of an app: a small lettered square, red when muted, amber when soloed.
class LetterToggle : public juce::Button {
public:
    LetterToggle(const juce::String& letter, juce::Colour onFill, juce::Colour onText) : juce::Button(letter), fill(onFill), fg(onText) {}
    bool on = false;
    void paintButton(juce::Graphics& g, bool over, bool) override {
        auto r = getLocalBounds().toFloat().reduced(0.5f);
        const bool lit = on || over;
        g.setColour(lit ? (on ? fill : fill.withAlpha(0.25f)) : pal::control);
        g.fillRoundedRectangle(r, 6.f);
        g.setColour(lit ? fill : pal::ctlLine);
        g.drawRoundedRectangle(r, 6.f, 1.f);
        g.setColour(on ? fg : pal::dim);
        g.setFont(fonts::mono(r.getHeight() < 23.f ? 10.f : 11.f, 600));
        g.drawText(getName(), getLocalBounds(), juce::Justification::centred);
    }

private:
    juce::Colour fill, fg;
};

// Show / hide an app's plug-ins: a chevron that turns down when open, highlighted when the app has plug-ins.
class ChevronToggle : public juce::Button {
public:
    ChevronToggle() : juce::Button("plug-ins") {}
    bool open = false, highlighted = false;
    void paintButton(juce::Graphics& g, bool over, bool) override {
        auto r = getLocalBounds().toFloat();
        if (highlighted || over) {
            g.setColour(highlighted ? pal::tagBg : pal::control);
            g.fillRoundedRectangle(r, 6.f);
        }
        juce::Path p;
        p.startNewSubPath(9.f, 6.f);
        p.lineTo(15.f, 12.f);
        p.lineTo(9.f, 18.f);
        const float scale = 14.f / 24.f;
        p.applyTransform(juce::AffineTransform::scale(scale).followedBy(juce::AffineTransform::rotation(open ? juce::MathConstants<float>::halfPi : 0.f, 7.f, 7.f))
                             .translated(r.getCentreX() - 7.f, r.getCentreY() - 7.f));
        g.setColour(highlighted ? pal::accent : pal::faint);
        g.strokePath(p, juce::PathStrokeType(2.4f * scale * 1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
};

// A TextButton drawn as an icon only (".ibtn").
inline void makeIconButton(juce::TextButton& b, const char* svg, float stroke = 1.8f, bool fillIcon = false) {
    b.setButtonText({});
    makeGhost(b);
    b.getProperties().set("icon", svg);
    b.getProperties().set("iconStroke", stroke);
    b.getProperties().set("iconFill", fillIcon);
    b.getProperties().set("textColour", int64_t(0xff9aa1ab));
}

}  // namespace zh::ui
