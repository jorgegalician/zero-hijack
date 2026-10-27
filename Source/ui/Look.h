#pragma once

#include <juce_gui_extra/juce_gui_extra.h>

namespace zh::ui {

// Colour tokens of the design system ("Sistema visual" board).
namespace pal {
inline juce::Colour bg{0xff0e1013}, bar{0xff111317}, panel{0xff121418}, control{0xff1a1d22}, slot{0xff171a1f};
inline juce::Colour well{0xff0a0b0d}, track{0xff262a31}, meterBg{0xff1a1e24}, navOn{0xff1f242b};
inline juce::Colour edge{0xff1c2026}, panelLine{0xff1e2228}, line{0xff23272e}, ctlLine{0xff2a2f37}, slotLine{0xff22262d};
inline juce::Colour text{0xffe7e9ec}, strong{0xffeef0f2}, soft{0xffc3c8cf}, dim{0xffaeb4bd}, muted{0xff8b929c};
inline juce::Colour faint{0xff7f8691}, fainter{0xff5b626c}, handle{0xff4a505a};
inline juce::Colour accent{0xff5cc8e6}, onAccent{0xff04212a}, accentSoft{0xff8fd8ee};
inline juce::Colour green{0xff3fd68a}, swOn{0xff2c8a5c};
inline juce::Colour altered{0xfff5c542}, onAltered{0xff231a00};
inline juce::Colour warn{0xfff5b544}, warnDim{0xffb08a45}, warnBg{0xff2b2210};
inline juce::Colour danger{0xffff6b6b}, dangerText{0xffff8a8a}, dangerBg{0xff2a1515};
inline juce::Colour violet{0xffb6a6f0}, tagBg{0xff1e2a3a}, tagText{0xff8fbfea};

// Light theme. The palette is written for the dark one; the light one is derived from it by turning the lightness of every
// colour around (hue and saturation stay), so both come from one set of numbers and a new token is never "forgotten" in one of
// them. setLight() reassigns every token above; colours that are written as literals go through themed().
void setLight(bool light);
bool isLight();
juce::Colour themed(juce::Colour dark);
}  // namespace pal

// Geist and Geist Mono, embedded. Sizes are CSS pixels (em), as in the design.
namespace fonts {
juce::Font sans(float px, int weight = 400);
juce::Font mono(float px, int weight = 400);
inline juce::Font label() { return sans(11.f, 600).withExtraKerningFactor(0.08f); }   // the uppercase captions
}  // namespace fonts

int textWidth(const juce::Font& f, const juce::String& t);
void drawLabel(juce::Graphics& g, const juce::String& t, juce::Rectangle<int> r, juce::Colour c = pal::muted,
               juce::Justification j = juce::Justification::centredLeft, float px = 11.f);
// Word-wrapped text that keeps its size; returns the height it took.
int wrapped(juce::Graphics& g, const juce::String& t, juce::Rectangle<int> r, juce::Font f, juce::Colour c,
            juce::Justification j = juce::Justification::topLeft);
int wrappedHeight(const juce::String& t, int width, juce::Font f);

// An icon from a 24x24 SVG path (the design's Lucide-style strokes), fitted into `r`.
void icon(juce::Graphics& g, const char* svgPath, juce::Rectangle<float> r, juce::Colour c, float stroke = 2.f, bool fill = false);
namespace icons {
inline constexpr const char* plus = "M12 5v14M5 12h14";
inline constexpr const char* chevron = "m6 9 6 6 6-6";
inline constexpr const char* star = "m12 3 2.7 5.6 6.1.9-4.4 4.3 1 6.1L12 17l-5.4 2.9 1-6.1-4.4-4.3 6.1-.9z";
inline constexpr const char* speaker = "M11 5 6 9H3v6h3l5 4V5zM15.5 8.5a5 5 0 0 1 0 7";
inline constexpr const char* speakerOff = "M11 5 6 9H3v6h3l5 4V5zM16 9l5 6M21 9l-5 6";
inline constexpr const char* power = "M12 3v8M6.3 7.5a8 8 0 1 0 11.4 0";
inline constexpr const char* sliders = "M4 6h10M18 6h2M4 12h4M12 12h8M4 18h12M14 6a2 2 0 1 0 4 0a2 2 0 1 0-4 0M8 12a2 2 0 1 0 4 0a2 2 0 1 0-4 0M16 18a2 2 0 1 0 4 0a2 2 0 1 0-4 0";
inline constexpr const char* info = "M12 3a9 9 0 1 0 0 18a9 9 0 1 0 0-18M12 11v5M12 8h.01";
inline constexpr const char* close = "M6 6l12 12M18 6 6 18";
inline constexpr const char* search = "M11 4a7 7 0 1 0 0 14a7 7 0 1 0 0-14M20 20l-3.5-3.5";
inline constexpr const char* pulse = "M3 12h3l3-7 4 14 3-7h5";
inline constexpr const char* alert = "M12 3 2 20h20L12 3zM12 10v4M12 17h.01";
inline constexpr const char* layers = "M12 3 3 8l9 5 9-5-9-5zM3 13l9 5 9-5";
inline constexpr const char* keyboard = "M3 6h18v12H3zM7 10h.01M11 10h.01M15 10h.01M7 14h10";
inline constexpr const char* mic = "M12 3a3 3 0 0 0-3 3v6a3 3 0 0 0 6 0V6a3 3 0 0 0-3-3zM5 11a7 7 0 0 0 14 0M12 18v3";
inline constexpr const char* grid = "M4 4h6v6H4zM14 4h6v6h-6zM4 14h6v6H4zM14 14h6v6h-6z";
inline constexpr const char* x = "M17.8 3h3.1l-6.8 7.7L22 21h-6.2l-4.9-6.3L5.3 21H2.2l7.3-8.3L1.9 3h6.4l4.4 5.8L17.8 3zm-1.1 16.2h1.7L7.4 4.7H5.6l11.1 14.5z";
inline constexpr const char* instagram = "M7 3h10a4 4 0 0 1 4 4v10a4 4 0 0 1-4 4H7a4 4 0 0 1-4-4V7a4 4 0 0 1 4-4zM12 8a4 4 0 1 0 0 8a4 4 0 1 0 0-8M17.5 6.5h.01";
inline constexpr const char* message = "M21 12a8 8 0 0 1-11.8 7L3 21l2-6.2A8 8 0 1 1 21 12z";
}  // namespace icons

// Where users can write to the author (ideas, bugs).
inline constexpr const char* kFeedbackX = "https://x.com/jorge_galician";
inline constexpr const char* kFeedbackInstagram = "https://www.instagram.com/jorge.galician/";
// A menu with the two links, shown under `target`.
void showFeedbackMenu(juce::Component& target);


// Rounded panel of the main window.
void panelBox(juce::Graphics& g, juce::Rectangle<int> r, juce::Colour fill = pal::panel, juce::Colour border = pal::panelLine, float radius = 12.f);
void dashedBox(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c, float radius);

// Buttons are TextButtons styled through properties:
//   kind: "" (default control), "primary", "ghost", "altered", "danger"
//   icon: SVG path drawn before the text; chevron: true adds a ▾ after it
//   size: font px (default 13), weight: default 500 (600 for primary), textColour: override (ARGB int)
void setKind(juce::Button& b, const char* kind);
inline void makePrimary(juce::Button& b) { setKind(b, "primary"); }
inline void makeGhost(juce::Button& b) { setKind(b, "ghost"); }
int buttonWidth(juce::TextButton& b);

// Gives every button without a name (icon-only ones) its tooltip as its accessible name, so VoiceOver can read it.
void nameButtons(juce::Component& root);   // natural width for its text, icon and padding

class Look : public juce::LookAndFeel_V4 {
public:
    Look();
    void refreshColours();   // after the palette changed (light / dark)

    juce::Typeface::Ptr getTypefaceForFont(const juce::Font&) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText(juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawComboBox(juce::Graphics&, int w, int h, bool isDown, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override { return fonts::sans(13.f, 500); }
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override { return fonts::sans(13.f, 500); }
    juce::Font getPopupMenuFont() override { return fonts::sans(13.f); }
    juce::Font getAlertWindowTitleFont() override { return fonts::sans(15.f, 600); }
    juce::Font getAlertWindowMessageFont() override { return fonts::sans(13.f); }
    juce::Font getAlertWindowFont() override { return fonts::sans(13.f); }
    void drawTextEditorOutline(juce::Graphics&, int w, int h, juce::TextEditor&) override;
    void fillTextEditorBackground(juce::Graphics&, int w, int h, juce::TextEditor&) override;
    void drawPopupMenuBackground(juce::Graphics&, int w, int h) override;
    void drawScrollbar(juce::Graphics&, juce::ScrollBar&, int x, int y, int w, int h, bool vertical, int thumbStart, int thumbSize, bool over, bool down) override;
    int getDefaultScrollbarWidth() override { return 10; }
};

}  // namespace zh::ui
