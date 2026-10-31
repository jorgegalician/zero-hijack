#include "Look.h"

#include <vector>

#include "BinaryData.h"
#include "app/Text.h"

namespace zh::ui {

using namespace pal;

// ------------------------------------------------------------------ fonts

namespace {
struct Faces {
    juce::Typeface::Ptr sans[4], mono[4];   // 400 500 600 700 / 300 400 500 600
    Faces() {
        auto load = [](const void* d, int n) { return juce::Typeface::createSystemTypefaceFor(d, size_t(n)); };
        sans[0] = load(BinaryData::SchibstedGroteskRegular_ttf, BinaryData::SchibstedGroteskRegular_ttfSize);
        sans[1] = load(BinaryData::SchibstedGroteskMedium_ttf, BinaryData::SchibstedGroteskMedium_ttfSize);
        sans[2] = load(BinaryData::SchibstedGroteskSemiBold_ttf, BinaryData::SchibstedGroteskSemiBold_ttfSize);
        sans[3] = load(BinaryData::SchibstedGroteskBold_ttf, BinaryData::SchibstedGroteskBold_ttfSize);
        mono[0] = load(BinaryData::SplineSansMonoLight_ttf, BinaryData::SplineSansMonoLight_ttfSize);
        mono[1] = load(BinaryData::SplineSansMonoRegular_ttf, BinaryData::SplineSansMonoRegular_ttfSize);
        mono[2] = load(BinaryData::SplineSansMonoMedium_ttf, BinaryData::SplineSansMonoMedium_ttfSize);
        mono[3] = load(BinaryData::SplineSansMonoSemiBold_ttf, BinaryData::SplineSansMonoSemiBold_ttfSize);
    }
};
Faces& faces() {
    static Faces f;
    return f;
}
int weightIndex(int w, int max) { return std::min(max, w >= 700 ? 3 : w >= 600 ? 2 : w >= 500 ? 1 : 0); }
int monoIndex(int w) { return w >= 600 ? 3 : w >= 500 ? 2 : w >= 400 ? 1 : 0; }
}  // namespace

namespace fonts {
juce::Font sans(float px, int weight) {
    return juce::Font(juce::FontOptions(faces().sans[weightIndex(weight, 3)]).withPointHeight(px));
}
juce::Font mono(float px, int weight) {
    return juce::Font(juce::FontOptions(faces().mono[monoIndex(weight)]).withPointHeight(px));
}
}  // namespace fonts

// ------------------------------------------------------------------ drawing helpers

int textWidth(const juce::Font& f, const juce::String& t) {
    juce::GlyphArrangement ga;
    ga.addLineOfText(f, t, 0.f, 0.f);
    return int(std::ceil(ga.getBoundingBox(0, -1, true).getWidth()));
}

void drawLabel(juce::Graphics& g, const juce::String& t, juce::Rectangle<int> r, juce::Colour c, juce::Justification j, float px) {
    // Section labels are sentence case, 12 px, medium (docs/DESIGN.md §7).
    g.setColour(c);
    g.setFont(fonts::sans(std::max(px, 12.f), 500));
    g.drawText(t, r, j, true);
}

namespace {
juce::TextLayout layoutFor(const juce::String& t, int width, juce::Font f, juce::Colour c, juce::Justification j) {
    juce::AttributedString as;
    as.setJustification(j);
    as.setWordWrap(juce::AttributedString::byWord);
    as.setLineSpacing(f.getHeight() * 0.18f);
    as.append(t, f, c);
    juce::TextLayout tl;
    tl.createLayout(as, float(width));
    return tl;
}
}  // namespace

int wrapped(juce::Graphics& g, const juce::String& t, juce::Rectangle<int> r, juce::Font f, juce::Colour c, juce::Justification j) {
    auto tl = layoutFor(t, r.getWidth(), f, c, j);
    tl.draw(g, r.toFloat());
    return int(std::ceil(tl.getHeight()));
}

int wrappedHeight(const juce::String& t, int width, juce::Font f) {
    return int(std::ceil(layoutFor(t, width, f, text, juce::Justification::topLeft).getHeight()));
}

void icon(juce::Graphics& g, const char* svgPath, juce::Rectangle<float> r, juce::Colour c, float stroke, bool fill) {
    static std::map<const char*, juce::Path> cache;
    auto it = cache.find(svgPath);
    if (it == cache.end()) it = cache.emplace(svgPath, juce::Drawable::parseSVGPath(svgPath)).first;
    const float s = std::min(r.getWidth(), r.getHeight()) / 24.f;
    auto t = juce::AffineTransform::scale(s).translated(r.getCentreX() - 12.f * s, r.getCentreY() - 12.f * s);
    g.setColour(c);
    if (fill) g.fillPath(it->second, t);
    else g.strokePath(it->second, juce::PathStrokeType(stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded), t);
}

void panelBox(juce::Graphics& g, juce::Rectangle<int> r, juce::Colour fill, juce::Colour border, float radius) {
    auto f = r.toFloat().reduced(0.5f);
    g.setColour(fill);
    g.fillRoundedRectangle(f, radius);
    g.setColour(border);
    g.drawRoundedRectangle(f, radius, 1.f);
}

void dashedBox(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c, float radius) {
    juce::Path p;
    p.addRoundedRectangle(r.reduced(0.5f), radius);
    juce::Path dashed;
    const float dash[] = {4.f, 3.f};
    juce::PathStrokeType(1.f).createDashedStroke(dashed, p, dash, 2);
    g.setColour(c);
    g.fillPath(dashed);
}

void setKind(juce::Button& b, const char* kind) { b.getProperties().set("kind", kind); }

namespace {
juce::String kindOf(const juce::Button& b) { return b.getProperties().getWithDefault("kind", "").toString(); }
juce::Font buttonFont(const juce::Button& b) {
    const auto k = kindOf(b);
    const float px = float(b.getProperties().getWithDefault("size", 13.0));
    const int w = int(b.getProperties().getWithDefault("weight", k == "primary" || k == "altered" ? 600 : 500));
    return fonts::sans(px, w);
}
}  // namespace

int buttonWidth(juce::TextButton& b) {
    int w = textWidth(buttonFont(b), b.getButtonText()) + 24;
    if (b.getProperties().contains("icon")) w += b.getButtonText().isEmpty() ? 8 : 20;
    if (b.getProperties().getWithDefault("chevron", false)) w += 18;
    return w;
}

void nameButtons(juce::Component& root) {
    for (auto* c : root.getChildren()) {
        if (auto* b = dynamic_cast<juce::Button*>(c))
            if (b->getTitle().isEmpty() && b->getButtonText().isEmpty() && b->getTooltip().isNotEmpty()) b->setTitle(b->getTooltip());
        nameButtons(*c);
    }
}

// ------------------------------------------------------------------ theme

namespace pal {
namespace {
bool gLight = false;

// Every token with the dark value it was written with.
const std::vector<std::pair<juce::Colour*, juce::Colour>>& tokens() {
    static const std::vector<std::pair<juce::Colour*, juce::Colour>> t = [] {
        std::vector<std::pair<juce::Colour*, juce::Colour>> v;
        for (juce::Colour* c : {&bg, &bar, &panel, &control, &slot, &well, &track, &meterBg, &navOn, &edge, &panelLine, &line, &ctlLine, &slotLine,
                                &text, &strong, &soft, &dim, &muted, &faint, &fainter, &handle, &accent, &onAccent, &accentSoft, &green, &swOn,
                                &altered, &onAltered, &warn, &warnDim, &warnBg, &danger, &dangerText, &dangerBg, &violet, &tagBg, &tagText,
                                &ctlEdge, &noticeInfoFill, &noticeInfoLine, &noticeInfoText, &noticeInfoBold, &noticeWarnFill, &noticeWarnLine, &noticeWarnText, &noticeWarnBold, &noticeErrorFill, &noticeErrorLine, &noticeErrorText, &noticeErrorBold, &noticeNeutralFill, &calloutFill, &calloutLine, &cardLine, &cardFill, &failedLine, &iconFill, &ghostText})
            v.push_back({c, *c});
        return v;
    }();
    return t;
}

juce::Colour turnLightness(juce::Colour c) {
    float h, s, l;
    c.getHSL(h, s, l);
    // Lightness turned around; the very dark and very light ends are kept off pure black and pure white.
    return juce::Colour::fromHSL(h, s, juce::jlimit(0.04f, 0.97f, 1.f - l), c.getFloatAlpha());
}
}  // namespace

bool isLight() { return gLight; }

juce::Colour themed(juce::Colour dark) { return gLight ? turnLightness(dark) : dark; }

void setLight(bool light) {
    tokens();   // remember the dark values before the first change
    gLight = light;
    for (auto& [token, dark] : tokens()) *token = light ? turnLightness(dark) : dark;
    // The accent keeps its identity: a mid-lightness cyan reads on both backgrounds; only its text-on-accent flips.
    if (light) { accent = juce::Colour(0xff0f86a8); accentSoft = juce::Colour(0xff0b6c88); onAccent = juce::Colour(0xffffffff); }
}
}  // namespace pal

// ------------------------------------------------------------------ look and feel

Look::Look() { refreshColours(); }

void Look::refreshColours() {
    setColour(juce::ResizableWindow::backgroundColourId, bg);
    setColour(juce::DocumentWindow::backgroundColourId, bg);
    setColour(juce::Label::textColourId, text);
    setColour(juce::TextEditor::backgroundColourId, well);
    setColour(juce::TextEditor::textColourId, text);
    setColour(juce::TextEditor::highlightColourId, accent.withAlpha(0.35f));
    setColour(juce::TextEditor::outlineColourId, ctlEdge);
    setColour(juce::TextEditor::focusedOutlineColourId, accent);
    setColour(juce::CaretComponent::caretColourId, accent);
    setColour(juce::ComboBox::textColourId, text);
    setColour(juce::PopupMenu::backgroundColourId, cardFill);
    setColour(juce::PopupMenu::textColourId, text);
    setColour(juce::PopupMenu::headerTextColourId, muted);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, navOn);
    setColour(juce::PopupMenu::highlightedTextColourId, strong);
    setColour(juce::ScrollBar::thumbColourId, ctlLine);
    setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::TooltipWindow::backgroundColourId, cardFill);
    setColour(juce::TooltipWindow::textColourId, text);
    setColour(juce::TooltipWindow::outlineColourId, ctlLine);
    setColour(juce::AlertWindow::backgroundColourId, themed(juce::Colour(0xff131519)));
    setColour(juce::AlertWindow::textColourId, text);
    setColour(juce::AlertWindow::outlineColourId, ctlLine);
}

juce::Typeface::Ptr Look::getTypefaceForFont(const juce::Font& f) {
    // Every JUCE-drawn text without an explicit typeface (menus, alerts, tooltips) uses Schibsted Grotesk too.
    if (f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
        return faces().sans[f.isBold() ? 2 : 0];
    return LookAndFeel_V4::getTypefaceForFont(f);
}

void Look::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down) {
    auto r = b.getLocalBounds().toFloat().reduced(0.5f);
    const auto k = kindOf(b);
    juce::Colour fill = control, border = ctlEdge;
    if (k == "primary") fill = border = accent;
    else if (k == "light") fill = border = text;
    else if (k == "altered") fill = border = altered;
    else if (k == "ghost") fill = border = juce::Colours::transparentBlack;
    if (b.getToggleState() && k == "") { fill = navOn; border = themed(juce::Colour(0xff3a4049)); }
    if (b.isEnabled()) {
        if (down) fill = (k == "ghost" ? control : fill).brighter(0.12f);
        else if (highlighted) fill = k == "ghost" ? control : fill.brighter(0.08f);
    } else {
        fill = fill.withMultipliedAlpha(0.45f);
        border = border.withMultipliedAlpha(0.45f);
    }
    const float radius = float(b.getProperties().getWithDefault("radius", 7.0));
    g.setColour(fill);
    g.fillRoundedRectangle(r, radius);
    if (b.getProperties()["dashed"]) {   // "add something here": a dashed outline
        dashedBox(g, r, handle, radius);
        return;
    }
    if (!border.isTransparent()) {
        g.setColour(border);
        g.drawRoundedRectangle(r, radius, 1.f);
    }
}

void Look::drawButtonText(juce::Graphics& g, juce::TextButton& b, bool, bool) {
    const auto k = kindOf(b);
    juce::Colour c = k == "light" ? bg : k == "primary" ? onAccent : k == "altered" ? onAltered : k == "ghost" ? ghostText : text;
    if (b.getProperties().contains("textColour")) c = themed(juce::Colour(uint32_t(int64_t(b.getProperties()["textColour"]))));
    if (!b.isEnabled()) c = c.withMultipliedAlpha(0.45f);
    const auto f = buttonFont(b);
    const bool chevron = b.getProperties().getWithDefault("chevron", false);
    const bool spread = b.getProperties().getWithDefault("spread", false);   // text left, chevron right (selectors)
    auto r = b.getLocalBounds().reduced(spread ? 12 : 10, 0);
    const juce::String t = b.getButtonText();
    const auto* svg = b.getProperties().contains("icon") ? b.getProperties()["icon"].toString().toRawUTF8() : nullptr;
    const int iconW = svg ? 14 : 0, gap = t.isEmpty() ? 0 : 6;
    const int contentW = iconW + (svg ? gap : 0) + textWidth(f, t) + (chevron ? 6 + 12 : 0);
    int x = spread ? r.getX() : r.getCentreX() - contentW / 2;
    if (svg) {
        // The icon string must outlive the call: keep it in the button's properties and draw from there.
        static std::map<juce::String, std::string> keep;
        auto& s = keep[b.getProperties()["icon"].toString()];
        if (s.empty()) s = b.getProperties()["icon"].toString().toStdString();
        icon(g, s.c_str(), juce::Rectangle<float>(float(x), float(r.getCentreY() - 7), 14.f, 14.f), c,
             float(b.getProperties().getWithDefault("iconStroke", 2.0)), b.getProperties().getWithDefault("iconFill", false));
        x += iconW + gap;
    }
    g.setColour(c);
    g.setFont(f);
    const int tw = spread ? r.getRight() - x - (chevron ? 18 : 0) : textWidth(f, t) + 2;
    g.drawText(t, x, r.getY(), tw, r.getHeight(), juce::Justification::centredLeft, true);
    if (chevron) {
        const float cx = spread ? float(r.getRight() - 7) : float(x + tw + 10);
        icon(g, icons::chevron, juce::Rectangle<float>(cx - 6.f, float(r.getCentreY() - 6), 12.f, 12.f), c, 2.f);
    }
}

// Switches: 34 x 20, green when on (".sw" in the design).
void Look::drawToggleButton(juce::Graphics& g, juce::ToggleButton& b, bool highlighted, bool) {
    auto bounds = b.getLocalBounds().toFloat();
    juce::Rectangle<float> trackR(bounds.getRight() - 34.f, bounds.getCentreY() - 10.f, 34.f, 20.f);
    if (b.getButtonText().isNotEmpty()) trackR.setX(bounds.getX());
    const bool on = b.getToggleState();
    g.setColour(on ? swOn : ctlLine.brighter(highlighted ? 0.1f : 0.f));
    g.fillRoundedRectangle(trackR, 10.f);
    g.setColour(on ? strong : muted);
    g.fillEllipse(trackR.getX() + (on ? 17.f : 3.f), trackR.getY() + 3.f, 14.f, 14.f);
    if (!b.isEnabled()) {
        g.setColour(bg.withAlpha(0.5f));
        g.fillRoundedRectangle(trackR, 10.f);
    }
    if (b.getButtonText().isNotEmpty()) {
        g.setColour(text);
        g.setFont(fonts::sans(13.f));
        g.drawText(b.getButtonText(), b.getLocalBounds().withTrimmedLeft(44), juce::Justification::centredLeft, true);
    }
}

void Look::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) {
    auto r = juce::Rectangle<float>(0, 0, float(w), float(h)).reduced(0.5f);
    g.setColour(control);
    g.fillRoundedRectangle(r, 7.f);
    g.setColour(box.hasKeyboardFocus(true) ? accent : ctlEdge);
    g.drawRoundedRectangle(r, 7.f, 1.f);
    icon(g, icons::chevron, juce::Rectangle<float>(float(w) - 24.f, float(h) / 2.f - 7.f, 14.f, 14.f), text, 2.f);
}

void Look::positionComboBoxText(juce::ComboBox& box, juce::Label& label) {
    label.setBounds(4, 1, box.getWidth() - 30, box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
}

void Look::fillTextEditorBackground(juce::Graphics& g, int w, int h, juce::TextEditor& e) {
    g.setColour(e.findColour(juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle(0.f, 0.f, float(w), float(h), 7.f);
}

void Look::drawTextEditorOutline(juce::Graphics& g, int w, int h, juce::TextEditor& e) {
    g.setColour(e.findColour(e.hasKeyboardFocus(true) ? juce::TextEditor::focusedOutlineColourId : juce::TextEditor::outlineColourId));
    g.drawRoundedRectangle(0.5f, 0.5f, float(w) - 1.f, float(h) - 1.f, 7.f, 1.f);
}

void Look::drawPopupMenuBackground(juce::Graphics& g, int w, int h) {
    g.fillAll(findColour(juce::PopupMenu::backgroundColourId));
    g.setColour(ctlLine);
    g.drawRect(0, 0, w, h);
}

void Look::drawScrollbar(juce::Graphics& g, juce::ScrollBar&, int x, int y, int w, int h, bool vertical, int thumbStart, int thumbSize, bool over, bool down) {
    juce::Rectangle<int> thumb = vertical ? juce::Rectangle<int>(x + 3, thumbStart, w - 6, thumbSize) : juce::Rectangle<int>(thumbStart, y + 3, thumbSize, h - 6);
    g.setColour(ctlLine.brighter(over || down ? 0.25f : 0.f));
    g.fillRoundedRectangle(thumb.toFloat(), 2.f);
}

void showFeedbackMenu(juce::Component& target) {
    juce::PopupMenu m;
    m.addSectionHeader(tr("about_help_line"));
    m.addItem(1, "X  @jorge_galician");
    m.addItem(2, "Instagram  @jorge.galician");
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target), [](int r) {
        if (r > 0) juce::URL(r == 1 ? kFeedbackX : kFeedbackInstagram).launchInDefaultBrowser();
    });
}

}  // namespace zh::ui
