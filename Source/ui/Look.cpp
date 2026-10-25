#include "Look.h"

namespace zh::ui {

using namespace pal;

Look::Look() {
    setDefaultSansSerifTypefaceName(".AppleSystemUIFont");
    setColour(juce::ResizableWindow::backgroundColourId, bg);
    setColour(juce::Label::textColourId, text);
    setColour(juce::TextEditor::backgroundColourId, surface2);
    setColour(juce::TextEditor::textColourId, text);
    setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.35f));
    setColour(juce::CaretComponent::caretColourId, accent);
    setColour(juce::ComboBox::textColourId, text);
    setColour(juce::PopupMenu::backgroundColourId, surface2);
    setColour(juce::PopupMenu::textColourId, text);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, accent.withAlpha(0.28f));
    setColour(juce::PopupMenu::highlightedTextColourId, text);
    setColour(juce::ScrollBar::thumbColourId, faint);
    setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::TooltipWindow::backgroundColourId, surface2);
    setColour(juce::TooltipWindow::textColourId, text);
}

void Look::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down) {
    auto r = b.getLocalBounds().toFloat().reduced(0.5f);
    const bool primary = b.getProperties().getWithDefault("primary", false);
    const bool ghost = b.getProperties().getWithDefault("ghost", false);
    juce::Colour fill = primary ? accent : ghost ? juce::Colours::transparentBlack : surface2;
    if (b.isEnabled()) {
        if (down) fill = fill.brighter(0.15f);
        else if (highlighted) fill = primary ? fill.brighter(0.12f) : ghost ? surface2 : surface2.brighter(0.1f);
    } else {
        fill = fill.withAlpha(0.4f);
    }
    g.setColour(fill);
    g.fillRoundedRectangle(r, 7.f);
    if (!primary && !ghost) {
        g.setColour(line);
        g.drawRoundedRectangle(r, 7.f, 1.f);
    }
}

void Look::drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) {
    const bool primary = b.getProperties().getWithDefault("primary", false);
    g.setFont(getTextButtonFont(b, b.getHeight()));
    g.setColour((primary ? bg : text).withAlpha(b.isEnabled() ? 1.f : 0.4f));
    g.drawText(b.getButtonText(), b.getLocalBounds().reduced(8, 0), juce::Justification::centred, true);
}

void Look::drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool highlighted, bool) {
    const float h = 20.f, w = 36.f;
    auto bounds = b.getLocalBounds().toFloat();
    juce::Rectangle<float> track(bounds.getX() + 1.f, bounds.getCentreY() - h / 2, w, h);
    const bool on = b.getToggleState();
    g.setColour(on ? accent : highlighted ? faint : line);
    g.fillRoundedRectangle(track, h / 2);
    const float knob = h - 6.f;
    g.setColour(on ? bg : text);
    g.fillEllipse(track.getX() + 3.f + (on ? w - h : 0.f), track.getY() + 3.f, knob, knob);
    if (b.getButtonText().isNotEmpty()) {
        g.setColour(text.withAlpha(b.isEnabled() ? 1.f : 0.4f));
        g.setFont(juce::Font(juce::FontOptions(14.f)));
        g.drawText(b.getButtonText(), b.getLocalBounds().withTrimmedLeft(int(w) + 10), juce::Justification::centredLeft, true);
    }
}

void Look::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) {
    auto r = juce::Rectangle<float>(0, 0, float(w), float(h)).reduced(0.5f);
    g.setColour(surface2);
    g.fillRoundedRectangle(r, 7.f);
    g.setColour(box.hasKeyboardFocus(true) ? accent : line);
    g.drawRoundedRectangle(r, 7.f, 1.f);
    juce::Path chevron;
    const float cx = float(w) - 18.f, cy = float(h) / 2.f;
    chevron.startNewSubPath(cx - 4.f, cy - 2.f);
    chevron.lineTo(cx, cy + 2.f);
    chevron.lineTo(cx + 4.f, cy - 2.f);
    g.setColour(muted);
    g.strokePath(chevron, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void Look::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
    label.setBounds(10, 1, box.getWidth() - 34, box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
}

int Look::getTabButtonBestWidth(juce::TabBarButton& b, int) {
    return textWidth(juce::Font(juce::FontOptions(14.5f, juce::Font::bold)), b.getButtonText()) + 34;
}

void Look::drawTabButton(juce::TabBarButton& b, juce::Graphics& g, bool over, bool) {
    auto r = b.getActiveArea();
    const bool front = b.isFrontTab();
    g.setColour(front ? text : over ? text.withAlpha(0.85f) : muted);
    g.setFont(juce::Font(juce::FontOptions(14.5f, front ? juce::Font::bold : juce::Font::plain)));
    g.drawText(b.getButtonText(), r, juce::Justification::centred, true);
    if (front) {
        g.setColour(accent);
        g.fillRoundedRectangle(float(r.getX() + 12), float(r.getBottom() - 3), float(r.getWidth() - 24), 3.f, 1.5f);
    }
}

void Look::drawTabAreaBehindFrontButton(juce::TabbedButtonBar&, juce::Graphics& g, int w, int h) {
    g.setColour(line);
    g.fillRect(0, h - 1, w, 1);
}

void Look::fillTextEditorBackground(juce::Graphics& g, int w, int h, juce::TextEditor&) {
    g.setColour(surface2);
    g.fillRoundedRectangle(0.f, 0.f, float(w), float(h), 7.f);
}

void Look::drawTextEditorOutline(juce::Graphics& g, int w, int h, juce::TextEditor& e) {
    g.setColour(e.hasKeyboardFocus(true) ? accent : line);
    g.drawRoundedRectangle(0.5f, 0.5f, float(w) - 1.f, float(h) - 1.f, 7.f, 1.f);
}

}  // namespace zh::ui
