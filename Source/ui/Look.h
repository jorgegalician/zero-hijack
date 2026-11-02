#pragma once

#include <optional>
#include <vector>

#include <juce_gui_extra/juce_gui_extra.h>

namespace zh::ui {

// Buttons and switches under `c` show the pointing hand, so the pointer says they act before a click does.
inline void pointingHands(juce::Component& c) {
    for (auto* child : c.getChildren()) {
        if (dynamic_cast<juce::Button*>(child) != nullptr) child->setMouseCursor(juce::MouseCursor::PointingHandCursor);
        pointingHands(*child);
    }
}

// Colour tokens of the design system ("Sistema visual" board).
namespace pal {
inline juce::Colour bg{0xff1a1b1c}, bar{0xff202022}, panel{0xff1a1b1c}, control{0xff28292b}, slot{0xff202022};
inline juce::Colour well{0xff131415}, track{0xff343537}, meterBg{0xff272829}, navOn{0xff2d2d34};
inline juce::Colour edge{0xff272829}, panelLine{0xff272829}, line{0xff343537}, ctlLine{0xff343537}, slotLine{0xff272829};
inline juce::Colour text{0xffdddee0}, strong{0xffeeeef0}, soft{0xffc3c4c7}, dim{0xffaaabad}, muted{0xff8b8c8f};
inline juce::Colour faint{0xff8b8c8f}, fainter{0xff626366}, handle{0xff626366};
inline juce::Colour accent{0xffa4a1ee}, onAccent{0xff19182c}, accentSoft{0xffc4c2f4};
inline juce::Colour green{0xff7bcc98}, swOn{0xff4f8a64};
// Altered listening is pink; yellow is reserved for bypass (docs/DESIGN.md §6).
inline juce::Colour altered{0xfff594c3}, onAltered{0xff28121d}, alteredBg{0xff3f2431};
inline juce::Colour bypass{0xffeed059}, onBypass{0xff201a03}, bypassBg{0xff373014};
inline juce::Colour warn{0xffeed059}, warnDim{0xffa8954a}, warnBg{0xff373014};
inline juce::Colour danger{0xffec7b74}, dangerText{0xffec7b74}, dangerBg{0xff382220};
inline juce::Colour violet{0xffb6a6f0}, tagBg{0xff1e2a3a}, tagText{0xff8fbfea};

inline juce::Colour ctlEdge{0xff686a6d};   // the outline of a control: 3:1 against the surface (WCAG 1.4.11); `line` stays for hairlines
// Banners, callouts and cards.
inline juce::Colour noticeInfoFill{0xff0f1a24};
inline juce::Colour noticeInfoLine{0xff1c3346};
inline juce::Colour noticeInfoText{0xffbfd9ec};
inline juce::Colour noticeInfoBold{0xffe5f2fb};
inline juce::Colour noticeWarnFill{0xff2a1f0e};
inline juce::Colour noticeWarnLine{0xff4a3818};
inline juce::Colour noticeWarnText{0xfff2ddb5};
inline juce::Colour noticeWarnBold{0xfffff0d2};
inline juce::Colour noticeErrorFill{0xff2a1414};
inline juce::Colour noticeErrorLine{0xff4e2424};
inline juce::Colour noticeErrorText{0xfff4c9c9};
inline juce::Colour noticeErrorBold{0xffffe3e3};
inline juce::Colour noticeNeutralFill{0xff16181c};
inline juce::Colour calloutFill{0xff1c2230};
inline juce::Colour calloutLine{0xff2a3346};
inline juce::Colour cardLine{0xff2e333b};
inline juce::Colour cardFill{0xff14161a};
inline juce::Colour failedLine{0xff4a2626};
inline juce::Colour iconFill{0xff15181c};
inline juce::Colour ghostText{0xffb4bac3};

}  // namespace pal

// Schibsted Grotesk and Spline Sans Mono, embedded. Sizes are CSS pixels (em), as in the design.
namespace fonts {
juce::Font sans(float px, int weight = 400);
juce::Font mono(float px, int weight = 400);
inline juce::Font label() { return sans(12.f, 500); }   // section labels, sentence case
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
inline constexpr const char* matrix = "M4 4h6v6H4zM14 4h6v6h-6zM4 14h6v6H4zM14 14h6v6h-6z";
inline constexpr const char* sliders = "M4 6h10M18 6h2M4 12h4M12 12h8M4 18h12M14 6a2 2 0 1 0 4 0a2 2 0 1 0-4 0M8 12a2 2 0 1 0 4 0a2 2 0 1 0-4 0M16 18a2 2 0 1 0 4 0a2 2 0 1 0-4 0";
inline constexpr const char* info = "M12 3a9 9 0 1 0 0 18a9 9 0 1 0 0-18M12 11v5M12 8h.01";
inline constexpr const char* more = "M5 12h.01M12 12h.01M19 12h.01";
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
inline constexpr const char* pin = "M9 3v7l-3 4v2h12v-2l-3-4V3zM8 3h8M12 16v5";
inline constexpr const char* message = "M21 12a8 8 0 0 1-11.8 7L3 21l2-6.2A8 8 0 1 1 21 12z";
}  // namespace icons

// Where users can write to the author (ideas, bugs).
inline constexpr const char* kFeedbackX = "https://x.com/jorge_galician";
inline constexpr const char* kFeedbackInstagram = "https://www.instagram.com/jorge.galician/";
// A menu with the two links, shown under `target`.
void showFeedbackMenu(juce::Component& target);


// The fader law (docs/DESIGN.md §4.2), in three zones so most of the travel goes where people set levels:
//   -6 dB to the top: linear in dB (0 dB at `unity`);
//   -12 to -6 dB: a soft curve that eases from the steep zone's slope into the linear zone's;
//   below -12 dB: a steep cubic fall to the bottom.
// `k12` and `k6` are where -12 and -6 dB sit (0..1 along the fader). With `offAtBottom` the very bottom is off (-100 dB).
struct FaderLaw {
    float minDb, maxDb, k12, k6, unity;
    bool offAtBottom = true;
    float pos(float db) const;
    float db(float pos) const;
    void softSlopes(float& m0, float& m1) const;
    // The usual allocation: -12 dB at 25 %, -6 dB at 45 %, linear from there to `maxDb`.
    static constexpr FaderLaw make(float minDb, float maxDb, bool offAtBottom) {
        return {minDb, maxDb, 0.25f, 0.45f, 0.45f + 0.55f * 6.f / (maxDb + 6.f), offAtBottom};
    }
};
// -60..+6 dB: the sends and the volumes. 0 dB at 72.5 %.
inline constexpr FaderLaw kSendLaw = FaderLaw::make(-60.f, 6.f, true);
// -60..+12 dB: the per-app faders, whose bottom is -60 dB (mute is its own key). 0 dB at 63 %.
inline constexpr FaderLaw kAppLaw = FaderLaw::make(-60.f, 12.f, false);

juce::String dbText(float db);   // −∞, −3.5, 0.0, +2.0
// What someone typed into a dB field: "-3", "−3,5", "+2 dB", "-inf". Empty when it is not a number.
std::optional<float> parseDb(juce::String text);
// Horizontal send fader: a 1 px track, a 3 px fill from the left, a 2 px handle, hairline marks at -36, -24, -12, -6 and 0 dB (0 dB longer).
void hFader(juce::Graphics& g, juce::Rectangle<int> r, float pos, juce::Colour ink, const FaderLaw& law = kSendLaw, bool labels = false);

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
