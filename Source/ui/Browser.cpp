#include "Views.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

namespace {
String shortFormat(const String& f) { return f == "AudioUnit" ? "AU" : f; }
constexpr int kRowH = 48;
}  // namespace

// One result: favourite star, name, maker, format, "Añadir".
class PluginBrowser::Row : public juce::Component {
public:
    explicit Row(PluginBrowser& b) : owner(b) {
        addAndMakeVisible(add);
        add.getProperties().set("size", 13.0);
        add.onClick = [this] { owner.selected = index; owner.addSelected(false); };
    }
    void set(int i) {
        index = i;
        d = owner.shown[i];
        sel = i == owner.selected;
        fav = owner.core.favoritePlugins().contains(d.fileOrIdentifier);
        add.setButtonText(tr("Añadir", "Add"));
        setKind(add, sel ? "primary" : "");
        repaint();
    }
    void resized() override {
        auto r = getLocalBounds().reduced(12, 0);
        add.setBounds(r.removeFromRight(80).removeFromRight(buttonWidth(add)).withSizeKeepingCentre(buttonWidth(add), 28));
    }
    void paint(Graphics& g) override {
        if (sel) {
            g.setColour(juce::Colour(0xff16303a));
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 8.f);
            g.setColour(juce::Colour(0xff2b5866));
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 8.f, 1.f);
        }
        auto r = getLocalBounds().reduced(12, 0);
        starArea = r.removeFromLeft(28);
        g.setColour(fav ? altered : juce::Colours::transparentBlack);
        icon(g, icons::star, starArea.withSizeKeepingCentre(16, 16).toFloat(), fav ? altered : faint, 1.6f, fav);
        if (!fav) icon(g, icons::star, starArea.withSizeKeepingCentre(16, 16).toFloat(), faint, 1.6f);
        r.removeFromLeft(12);
        r.removeFromRight(80 + 12);
        auto fmt = r.removeFromRight(72);
        r.removeFromRight(12);
        auto maker = r.removeFromRight(120);
        r.removeFromRight(12);
        g.setColour(text);
        g.setFont(fonts::sans(14.f, 500));
        g.drawText(d.name, r, juce::Justification::centredLeft, true);
        g.setColour(muted);
        g.setFont(fonts::sans(13.f));
        g.drawText(d.manufacturerName, maker, juce::Justification::centredLeft, true);
        const String f = shortFormat(d.pluginFormatName);
        const int fw = textWidth(fonts::mono(11.f), f) + 12;
        auto fr = fmt.removeFromLeft(fw).withSizeKeepingCentre(fw, 18);
        g.setColour(juce::Colour(0xff1f2329));
        g.fillRoundedRectangle(fr.toFloat(), 4.f);
        g.setColour(dim);
        g.setFont(fonts::mono(11.f));
        g.drawText(f, fr, juce::Justification::centred);
    }
    void mouseUp(const juce::MouseEvent& e) override {
        if (starArea.contains(e.getPosition())) { owner.core.toggleFavoritePlugin(d.fileOrIdentifier); owner.refilter(); return; }
        owner.selected = index;
        if (e.getNumberOfClicks() == 2) owner.addSelected(false);
        else owner.refreshList();
    }

private:
    PluginBrowser& owner;
    juce::TextButton add;
    juce::PluginDescription d;
    int index = 0;
    bool sel = false, fav = false;
    juce::Rectangle<int> starArea;
};

class PluginBrowser::List : public juce::ListBox, private juce::ListBoxModel {
public:
    explicit List(PluginBrowser& b) : owner(b) {
        setModel(this);
        setRowHeight(kRowH);
        setOutlineThickness(0);
        setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        setWantsKeyboardFocus(false);
    }
    // This object is the list's model too: detach it before ~ListBox runs, or the rows' accessibility handlers
    // call into the half-destroyed model (pure virtual call).
    ~List() override { setModel(nullptr); }
    int getNumRows() override { return owner.shown.size(); }
    void paintListBoxItem(int, Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow(int row, bool, juce::Component* existing) override {
        if (row < 0 || row >= owner.shown.size()) { delete existing; return nullptr; }
        auto* r = dynamic_cast<Row*>(existing);
        if (!r) { delete existing; r = new Row(owner); }
        r->set(row);
        return r;
    }

private:
    PluginBrowser& owner;
};

PluginBrowser::PluginBrowser(app::Core& c, int after) : core(c), afterSlot(after) {
    list = std::make_unique<List>(*this);
    addAndMakeVisible(*list);
    addAndMakeVisible(search);
    search.setFont(fonts::sans(15.f, 500));
    search.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    search.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    search.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    search.setTextToShowWhenEmpty(tr("Buscar plugin", "Search plug-ins"), faint);
    search.setIndents(0, 9);
    search.addListener(this);
    search.setWantsKeyboardFocus(true);
    for (auto* b : {&chipAll, &chipAU, &chipVST3}) {
        addAndMakeVisible(*b);
        b->getProperties().set("radius", 13.0);
        b->getProperties().set("size", 12.0);
    }
    chipAll.setButtonText(tr("Todos", "All"));
    chipAU.setButtonText("AU");
    chipVST3.setButtonText("VST3");
    chipAll.onClick = [this] { format = {}; refilter(); };
    chipAU.onClick = [this] { format = "AudioUnit"; refilter(); };
    chipVST3.onClick = [this] { format = "VST3"; refilter(); };
    for (auto* b : {&scan, &refresh, &close}) addAndMakeVisible(*b);
    makeGhost(scan);
    makeGhost(refresh);
    scan.getProperties().set("textColour", int64_t(0xff8fd8ee));
    scan.setButtonText(tr("Escanear VST3…", "Scan VST3…"));
    refresh.setButtonText(tr("Actualizar lista", "Refresh list"));
    close.setButtonText(tr("Cerrar", "Close"));
    close.onClick = [this] { if (onClose) onClose(); };
    refresh.onClick = [this] {
        const int n = core.plugins().quickListAudioUnits();
        scanText = String(n) + tr(" Audio Units nuevos", " new Audio Units");
        refilter();
    };
    scan.onClick = [this] {
        juce::Component::SafePointer<PluginBrowser> safe(this);
        core.plugins().scanAsync(false, "VST3", [safe](const String& m) { if (safe) { safe->scanText = m; safe->repaint(); } },
                                 [safe] { if (safe) { safe->scanText = {}; safe->refilter(); } });
        scanText = tr("Escaneando VST3 en segundo plano…", "Scanning VST3 in the background…");
        repaint();
    };
    if (core.plugins().known().getNumTypes() == 0) core.plugins().quickListAudioUnits();
    refilter();
}

PluginBrowser::~PluginBrowser() = default;

void PluginBrowser::refreshList() {
    list->updateContent();
    list->repaint();
}

void PluginBrowser::visibilityChanged() {
    if (isShowing()) juce::MessageManager::callAsync([s = juce::Component::SafePointer<PluginBrowser>(this)] { if (s) s->search.grabKeyboardFocus(); });
}

juce::Rectangle<int> PluginBrowser::dialog() const {
    return getLocalBounds().withSizeKeepingCentre(std::min(940, getWidth() - 60), std::min(700, getHeight() - 60));
}

void PluginBrowser::textEditorTextChanged(juce::TextEditor&) { selected = 0; refilter(); }

void PluginBrowser::refilter() {
    all = core.plugins().effects();
    const auto favs = core.favoritePlugins();
    const auto recents = core.recentPlugins();
    std::map<String, int> byMaker;
    for (auto& d : all) byMaker[d.manufacturerName.isEmpty() ? tr("Otros", "Other") : d.manufacturerName]++;
    makers.assign(byMaker.begin(), byMaker.end());
    std::sort(makers.begin(), makers.end(), [](auto& a, auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    if (makers.size() > 12) makers.resize(12);

    shown.clear();
    const String q = search.getText().trim();
    for (auto& d : all) {
        if (format.isNotEmpty() && d.pluginFormatName != format) continue;
        if (group == "recent" && !recents.contains(d.fileOrIdentifier)) continue;
        if (group == "fav" && !favs.contains(d.fileOrIdentifier)) continue;
        if (group.startsWith("maker:") && (d.manufacturerName.isEmpty() ? tr("Otros", "Other") : d.manufacturerName) != group.fromFirstOccurrenceOf(":", false, false)) continue;
        if (q.isNotEmpty() && !d.name.containsIgnoreCase(q) && !d.manufacturerName.containsIgnoreCase(q)) continue;
        shown.add(d);
    }
    if (group == "recent")
        std::sort(shown.begin(), shown.end(), [&](auto& a, auto& b) { return recents.indexOf(a.fileOrIdentifier) < recents.indexOf(b.fileOrIdentifier); });
    else if (q.isNotEmpty())   // names that start with the query first
        std::stable_sort(shown.begin(), shown.end(), [&](auto& a, auto& b) { return a.name.startsWithIgnoreCase(q) && !b.name.startsWithIgnoreCase(q); });
    selected = juce::jlimit(0, std::max(0, shown.size() - 1), selected);
    for (auto* b : {&chipAll, &chipAU, &chipVST3}) {
        const bool on = (b == &chipAll && format.isEmpty()) || (b == &chipAU && format == "AudioUnit") || (b == &chipVST3 && format == "VST3");
        if (on) b->getProperties().remove("textColour");
        else b->getProperties().set("textColour", int64_t(0xffaeb4bd));
        setKind(*b, on ? "light" : "ghost");
        b->setToggleState(false, juce::dontSendNotification);
        b->getProperties().set("chipOn", on);
        b->repaint();
    }
    list->updateContent();
    list->repaint();
    resized();
    repaint();
}

void PluginBrowser::addSelected(bool afterSelected) {
    if (selected < 0 || selected >= shown.size()) return;
    // Opened from a plugin's menu, ⌥↵ (or the plain button) puts the new one right after it.
    core.addPlugin(shown[selected], afterSelected || afterSlot >= 0 ? afterSlot : -1);
    if (onClose) onClose();
}

bool PluginBrowser::keyPressed(const juce::KeyPress& k) {
    if (k == juce::KeyPress::escapeKey) { if (onClose) onClose(); return true; }
    if (k == juce::KeyPress::downKey || k == juce::KeyPress::upKey) {
        selected = juce::jlimit(0, std::max(0, shown.size() - 1), selected + (k == juce::KeyPress::downKey ? 1 : -1));
        list->updateContent();
        list->scrollToEnsureRowIsOnscreen(selected);
        list->repaint();
        return true;
    }
    if (k.getKeyCode() == juce::KeyPress::returnKey) { addSelected(k.getModifiers().isAltDown()); return true; }
    return false;
}

void PluginBrowser::resized() {
    auto d = dialog();
    auto top = d.removeFromTop(72).reduced(18, 16);
    for (auto* b : {&chipVST3, &chipAU, &chipAll}) {
        const int w = buttonWidth(*b);
        b->setBounds(top.removeFromRight(w).withSizeKeepingCentre(w, 26));
        top.removeFromRight(8);
    }
    top.removeFromRight(4);
    searchBox = top;
    search.setBounds(top.reduced(14, 1).withTrimmedLeft(26).withTrimmedRight(textWidth(fonts::mono(11.f), hintText()) + 10));
    auto foot = d.removeFromBottom(56).reduced(18, 12);
    close.setBounds(foot.removeFromRight(buttonWidth(close)).withSizeKeepingCentre(buttonWidth(close), 32));
    footArea = foot;
    navArea = d.removeFromLeft(200);
    auto res = d.reduced(12, 10);
    headerArea = res.removeFromTop(28);
    list->setBounds(res);
    // Footer buttons follow the count text.
    const String count = countText();
    int x = foot.getX() + textWidth(fonts::sans(12.f), count) + 12;
    for (auto* b : {&scan, &refresh}) {
        const int w = buttonWidth(*b);
        b->setBounds(x, foot.getCentreY() - 14, w, 28);
        x += w + 4;
    }
}

juce::String PluginBrowser::hintText() const { return tr("↑↓ elegir · ↵ añadir", "↑↓ choose · ↵ add"); }

juce::String PluginBrowser::countText() const {
    int au = 0, vst = 0;
    for (auto& d : all) (d.pluginFormatName == "VST3" ? vst : au)++;
    if (scanText.isNotEmpty()) return scanText;
    return String(au) + " Audio Units · " + (vst > 0 ? String(vst) + " VST3" : tr("VST3 sin escanear", "VST3 not scanned"));
}

void PluginBrowser::paint(Graphics& g) {
    g.fillAll(juce::Colour(0xff090a0c).withAlpha(0.72f));
    auto d = dialog();
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillRoundedRectangle(d.toFloat().translated(0, 18).expanded(10), 22.f);
    panelBox(g, d, juce::Colour(0xff131519), ctlLine, 14.f);
    g.setColour(juce::Colour(0xff20242b));
    g.fillRect(d.getX() + 1, d.getY() + 72, d.getWidth() - 2, 1);
    g.fillRect(d.getX() + 1, d.getBottom() - 57, d.getWidth() - 2, 1);
    g.fillRect(navArea.getRight(), navArea.getY(), 1, navArea.getHeight());

    // Search box.
    g.setColour(juce::Colour(0xff0c0d10));
    g.fillRoundedRectangle(searchBox.toFloat(), 9.f);
    g.setColour(accent);
    g.drawRoundedRectangle(searchBox.toFloat().reduced(0.5f), 9.f, 1.f);
    icon(g, icons::search, searchBox.withWidth(40).withSizeKeepingCentre(16, 16).toFloat().translated(-2, 0), muted, 2.f);
    g.setColour(faint);
    g.setFont(fonts::mono(11.f));
    g.drawText(hintText(), searchBox.reduced(12, 0), juce::Justification::centredRight);

    // Chips: the selected one is filled light.
    for (auto* b : {&chipAll, &chipAU, &chipVST3}) {
        if (b->getProperties()["chipOn"]) continue;
        g.setColour(ctlLine);
        g.drawRoundedRectangle(b->getBounds().toFloat().reduced(0.5f), 13.f, 1.f);
    }

    // Navigation.
    navRects.clear();
    auto n = navArea.reduced(10, 12);
    auto item = [&](const String& key, const String& label, int count) {
        auto r = n.removeFromTop(30);
        n.removeFromTop(2);
        const bool on = group == key;
        if (on) { g.setColour(navOn); g.fillRoundedRectangle(r.toFloat(), 6.f); }
        g.setColour(on ? juce::Colours::white : soft);
        g.setFont(fonts::sans(13.f));
        g.drawText(label, r.reduced(10, 0), juce::Justification::centredLeft, true);
        g.setColour(faint);
        g.setFont(fonts::mono(11.f));
        g.drawText(String(count), r.reduced(10, 0), juce::Justification::centredRight);
        navRects.push_back({key, r});
    };
    int nRecent = 0, nFav = 0;
    const auto favs = core.favoritePlugins(), recents = core.recentPlugins();
    for (auto& p : all) { nRecent += recents.contains(p.fileOrIdentifier); nFav += favs.contains(p.fileOrIdentifier); }
    item("all", tr("Todos", "All"), all.size());
    item("recent", tr("Recientes", "Recent"), nRecent);
    item("fav", tr("Favoritos", "Favourites"), nFav);
    n.removeFromTop(12);
    drawLabel(g, tr("Fabricantes", "Makers"), n.removeFromTop(20).reduced(10, 0));
    n.removeFromTop(4);
    for (auto& [m, count] : makers) {
        if (n.getHeight() < 30) break;
        item("maker:" + m, m, count);
    }

    // Column headers.
    auto h = headerArea.reduced(12, 0);
    h.removeFromLeft(28 + 12);
    h.removeFromRight(80 + 12);
    auto fmt = h.removeFromRight(72);
    h.removeFromRight(12);
    auto maker = h.removeFromRight(120);
    drawLabel(g, tr("Nombre", "Name"), h);
    drawLabel(g, tr("Fabricante", "Maker"), maker);
    drawLabel(g, tr("Formato", "Format"), fmt);
    if (shown.isEmpty()) {
        g.setColour(faint);
        g.setFont(fonts::sans(13.f));
        g.drawText(all.isEmpty() ? tr("Aún no hay plugins: pulsa «Actualizar lista».", "No plug-ins yet: click “Refresh list”.")
                                 : tr("Nada coincide con la búsqueda.", "Nothing matches the search."),
                   list->getBounds().withHeight(60), juce::Justification::centred);
    }

    // Footer.
    auto f = footArea;
    g.setColour(muted);
    g.setFont(fonts::sans(12.f));
    g.drawText(countText(), f, juce::Justification::centredLeft, true);
    juce::AttributedString as;
    String where = tr("Se añade al final de la cadena · ", "Added at the end of the chain · ");
    for (auto& sv : core.slots())
        if (sv.id == afterSlot) where = tr("Se añade después de «", "Added after “") + u8(sv.name) + tr("» · ", "” · ");
    as.append(where, fonts::sans(12.f), muted);
    as.append(u8("⌥↵"), fonts::sans(12.f, 500), soft);
    as.append(tr(" lo pone después del seleccionado", " puts it after the selected one"), fonts::sans(12.f), muted);
    as.setJustification(juce::Justification::centredRight);
    as.draw(g, f.withTrimmedLeft(refresh.getRight() - f.getX() + 10).withTrimmedRight(12).toFloat());
}

void PluginBrowser::mouseUp(const juce::MouseEvent& e) {
    if (!dialog().contains(e.getPosition())) { if (onClose) onClose(); return; }
    for (auto& [key, r] : navRects)
        if (r.contains(e.getPosition())) { group = key; selected = 0; refilter(); return; }
}

}  // namespace zh::ui
