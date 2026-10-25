#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

namespace zh::ui {

namespace pal {
inline const juce::Colour bg{0xff14161a}, surface{0xff1c1f25}, surface2{0xff262a32}, line{0xff30353f};
inline const juce::Colour text{0xffe9ecf1}, muted{0xff8d94a0}, faint{0xff5d6470};
inline const juce::Colour accent{0xff4cc38a}, warn{0xfff2a93b}, danger{0xffef6b5b}, blue{0xff5b9cf0}, violet{0xff9b8cf0}, amber{0xffe0b050};
}  // namespace pal

// Flat dark theme: switches instead of check boxes, underlined tabs, quiet buttons.
class Look : public juce::LookAndFeel_V4 {
public:
    Look();

    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawComboBox(juce::Graphics&, int w, int h, bool isDown, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override { return juce::Font(juce::FontOptions(14.f)); }
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override { return juce::Font(juce::FontOptions(13.5f, juce::Font::bold)); }

    int getTabButtonBestWidth(juce::TabBarButton&, int depth) override;
    void drawTabButton(juce::TabBarButton&, juce::Graphics&, bool over, bool down) override;
    void drawTabAreaBehindFrontButton(juce::TabbedButtonBar&, juce::Graphics&, int w, int h) override;
    int getTabButtonOverlap(int) override { return 0; }
    int getTabButtonSpaceAroundImage() override { return 0; }

    void drawTextEditorOutline(juce::Graphics&, int w, int h, juce::TextEditor&) override;
    void fillTextEditorBackground(juce::Graphics&, int w, int h, juce::TextEditor&) override;
};

// Width of a string in a font (JUCE 8 dropped Font::getStringWidth).
inline int textWidth(const juce::Font& f, const juce::String& t) {
    juce::GlyphArrangement ga;
    ga.addLineOfText(f, t, 0.f, 0.f);
    return int(std::ceil(ga.getBoundingBox(0, -1, true).getWidth()));
}

// Marks a TextButton as the primary action (filled with the accent colour).
inline void makePrimary(juce::Button& b) { b.getProperties().set("primary", true); }
inline void makeGhost(juce::Button& b) { b.getProperties().set("ghost", true); }

}  // namespace zh::ui
