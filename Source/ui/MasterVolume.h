#pragma once

#include "app/Core.h"
#include "app/Text.h"
#include "ui/Look.h"
#include "ui/Widgets.h"

namespace zh::ui {

// Master volume: mute button, slider and dB readout. The value lives in the driver (the volume keys move it too),
// so the control follows it with a quick poll and writes back through the HAL.
class MasterVolume : public juce::Component, private juce::Timer {
public:
    explicit MasterVolume(app::Core& c) : core(c) {
        addAndMakeVisible(mute);
        makeIconButtonLocal();
        setTitle(tr("volume_32ea"));
        setFocusContainerType(FocusContainerType::focusContainer);
        mute.onClick = [this] { core.setMasterMuted(!muted); poll(); };
        startTimerHz(15);
        poll();
    }

    void wake() { if (!isTimerRunning()) { startTimerHz(15); poll(); } }   // the timer stops itself while hidden
    bool showCaption = true;
    bool unitless = false;      // the menu-bar panel leaves "dB" out of its figures   // "VOLUMEN" above (main window); the panel draws its own label
    float level = -1.f;        // 0..1 output meter under the track; < 0 hides it
    void setLevel(float l) { if (l != level) { level = l; repaint(); } }
    int valueWidth() const { return textWidth(fonts::mono(12.f), u8("−64,0 dB")) + 4; }

    void resized() override {
        auto r = getLocalBounds();
        if (showCaption) r.removeFromTop(16);
        mute.setBounds(r.removeFromLeft(28).withSizeKeepingCentre(28, 28));
        r.removeFromLeft(6);
        valueArea = r.removeFromRight(valueWidth());
        r.removeFromRight(8);
        track = r.toFloat().withSizeKeepingCentre(float(r.getWidth()) - 14.f, 4.f);
        if (level >= 0.f) track.translate(0.f, -4.f);
    }

    void paint(juce::Graphics& g) override {
        if (showCaption) drawLabel(g, tr("volume_32ea"), getLocalBounds().removeFromTop(14));
        const float alpha = muted ? 0.45f : 1.f;
        g.setColour(pal::track);
        g.fillRoundedRectangle(track, 2.f);
        g.setColour(pal::accent.withMultipliedAlpha(alpha));
        g.fillRoundedRectangle(track.withWidth(track.getWidth() * value), 2.f);
        if (level >= 0.f) {
            auto m = juce::Rectangle<float>(track.getX(), track.getBottom() + 8.f, track.getWidth(), 3.f);
            g.setColour(pal::meterBg);
            g.fillRoundedRectangle(m, 1.5f);
            g.setColour(muted ? pal::fainter : pal::green);
            g.fillRoundedRectangle(m.withWidth(m.getWidth() * juce::jlimit(0.f, 1.f, level)), 1.5f);
        }
        const float x = track.getX() + track.getWidth() * value;
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.fillEllipse(x - 7.f, track.getCentreY() - 6.f, 14.f, 14.f);
        g.setColour(juce::Colours::white.withMultipliedAlpha(muted ? 0.7f : 1.f));
        g.fillEllipse(x - 7.f, track.getCentreY() - 7.f, 14.f, 14.f);
        const float db = app::Core::volumeDb(value);
        g.setColour(muted ? pal::dangerText : pal::soft);
        g.setFont(fonts::mono(12.f));
        // The device's own volume has no dB scale we can rely on: show the slider position.
        const juce::String text = hardware ? juce::String(juce::roundToInt(value * 100.f)) + " %"
                                           : (muted || db < -999.f ? u8("−∞") : num(db, 1)) + (unitless ? "" : " dB");
        g.drawText(text, valueArea, juce::Justification::centredRight, false);
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
        return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::slider, juce::AccessibilityActions{},
            juce::AccessibilityHandler::Interfaces{std::make_unique<a11y::NumericValue>(juce::Range<double>(0.0, 1.0), [this] { return double(value); },
                                                                                       [this](double v) { value = float(v); core.setMasterVolume(value); if (muted) core.setMasterMuted(false); repaint(); },
                                                                                       [this](double v) { return juce::String(juce::roundToInt(v * 100.0)) + " %"; })});
    }
    void mouseDown(const juce::MouseEvent& e) override { if (hitTrack(e)) { dragging = true; set(e.x); } }
    void mouseDrag(const juce::MouseEvent& e) override { if (dragging) set(e.x); }
    void mouseUp(const juce::MouseEvent&) override { dragging = false; }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override {
        value = juce::jlimit(0.f, 1.f, value + (w.deltaY > 0 ? 0.02f : -0.02f));
        core.setMasterVolume(value);
        repaint();
    }

private:
    void makeIconButtonLocal() {
        mute.setButtonText({});
        setKind(mute, "ghost");
        mute.getProperties().set("iconStroke", 1.8);
    }
    bool hitTrack(const juce::MouseEvent& e) const { return track.expanded(8.f, 10.f).contains(e.position); }
    void set(int x) {
        value = juce::jlimit(0.f, 1.f, (float(x) - track.getX()) / track.getWidth());
        core.setMasterVolume(value);
        if (muted) core.setMasterMuted(false);
        repaint();
    }
    void poll() {
        const float v = core.masterVolume();
        const bool m = core.masterMuted();
        const bool hw = core.masterIsHardware();
        if (!dragging && (v != value || m != muted || hw != hardware)) {
            value = v;
            hardware = hw;
            muted = m;
            mute.getProperties().set("icon", muted ? icons::speakerOff : icons::speaker);
            mute.getProperties().set("textColour", int64_t(muted ? 0xffff8a8a : 0xff9aa1ab));
            mute.setTooltip(muted ? tr("unmute_717f") : tr("mute_the_output_f600"));
            mute.repaint();
            repaint();
        }
    }
    void timerCallback() override { if (isShowing()) poll(); else stopTimer(); }

    app::Core& core;
    juce::TextButton mute;
    juce::Rectangle<float> track;
    juce::Rectangle<int> valueArea;
    float value = -1.f;
    bool muted = false, dragging = false, hardware = false;
};

}  // namespace zh::ui
