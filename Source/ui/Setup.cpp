#include "Views.h"

namespace zh::ui {

using juce::Graphics;
using juce::String;
using namespace pal;

SetupSheet::SetupSheet(app::Core& c) : core(c) {
    for (auto* b : {&install, &start, &later}) addAndMakeVisible(*b);
    addAndMakeVisible(device);
    for (auto* t : {&rawCopy, &fixBuffer}) { addAndMakeVisible(*t); t->setButtonText({}); }
    makePrimary(install);
    makePrimary(start);
    makeGhost(later);
    setWantsKeyboardFocus(true);
    install.onClick = [this] {
        if (installing) return;
        installing = true;
        refresh();
        // The administrator prompt blocks the message thread: let the button repaint first.
        juce::MessageManager::callAsync([this] {
            const auto err = core.installDriver();
            installing = false;
            if (err && err.detail != "cancelled")
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, tr("driver_4d08"), core.describeError(err));
            refresh();
        });
    };
    start.onClick = [this] { finish(true); };
    later.onClick = [this] { finish(false); };
    device.onChange = [this] { refresh(); };
    refresh();
}

bool SetupSheet::driverReady() const {
    using S = engine::State;
    const auto st = core.engine().state();
    return core.isPreview() || (st != S::NoDriver && st != S::DriverBusy);
}

void SetupSheet::finish(bool takeOver) {
    if (!takeOver) { core.skipSetup(); return; }
    app::Core::Setup su;
    su.device = devices.isEmpty() ? String() : devices[juce::jlimit(0, devices.size() - 1, device.getSelectedItemIndex())];
    su.takeSystemOutput = true;
    su.rawCopy = rawCopy.getToggleState() && rawCopy.isEnabled();
    su.bufferFrames = fixBuffer.getToggleState() ? 64 : 0;
    core.completeSetup(su);
}

void SetupSheet::refresh() {
    // Keep the choice while the list is rebuilt.
    const String keep = devices.isEmpty() ? String() : devices[juce::jlimit(0, devices.size() - 1, device.getSelectedItemIndex())];
    juce::StringArray now;
    for (auto& d : core.outputDevices()) now.add(d);
    if (now != devices) {
        devices = now;
        device.clear(juce::dontSendNotification);
        for (int i = 0; i < devices.size(); ++i) device.addItem(devices[i], i + 1);
        String want = keep.isNotEmpty() ? keep : core.preferredDevice();
        int sel = devices.indexOf(want);
        if (sel < 0) sel = 0;
        if (!devices.isEmpty()) device.setSelectedItemIndex(sel, juce::dontSendNotification);
    }
    const String chosen = devices.isEmpty() ? String() : devices[juce::jlimit(0, devices.size() - 1, device.getSelectedItemIndex())];
    rawCopy.setEnabled(core.outputChannels(chosen) >= 4);
    if (!rawCopy.isEnabled()) rawCopy.setToggleState(false, juce::dontSendNotification);

    const bool ready = driverReady();
    install.setVisible(!ready);
    install.setEnabled(!installing && core.bundledDriverAvailable() && core.engine().state() != engine::State::DriverBusy);
    install.setButtonText(installing ? tr("installing_f47a") : tr("install_the_driver_44d1"));
    start.setEnabled(ready && !devices.isEmpty());
    start.setButtonText(tr("use_zero_hijack_as_the_7e17"));
    later.setButtonText(tr("not_now_e37f"));
    resized();
    repaint();
}

juce::Rectangle<int> SetupSheet::card() const {
    const int w = std::min(620, getWidth() - 40), h = std::min(getHeight() - 40, 640);
    return getLocalBounds().withSizeKeepingCentre(w, h);
}

void SetupSheet::resized() {
    auto c = card().reduced(28);
    c.removeFromTop(86);   // title and introduction
    driverRow = c.removeFromTop(install.isVisible() ? 76 : 52);
    c.removeFromTop(8);
    deviceRow = c.removeFromTop(62);
    c.removeFromTop(8);
    rawRow = c.removeFromTop(62);
    bufferRow = c.removeFromTop(62);
    c.removeFromTop(14);
    // The controls sit at the right end of their rows; the rows keep their full width for the text.
    auto at = [](juce::Rectangle<int> row, int w, int h) { return row.withTrimmedTop(10).removeFromRight(w).withSizeKeepingCentre(w, h).translated(0, -2); };
    install.setBounds(at(driverRow, 160, 32));
    device.setBounds(at(deviceRow, 280, 32));
    rawCopy.setBounds(at(rawRow, 34, 20));
    fixBuffer.setBounds(at(bufferRow, 34, 20));
    start.setBounds(c.removeFromTop(38));
    c.removeFromTop(8);
    later.setBounds(c.removeFromTop(32));
    footArea = c.withTrimmedTop(8);
}

void SetupSheet::paint(Graphics& g) {
    g.fillAll(bg.withAlpha(0.88f));
    auto cardArea = card();
    panelBox(g, cardArea, panel, panelLine, 14.f);
    auto c = cardArea.reduced(28);
    g.setColour(text);
    g.setFont(fonts::sans(22.f, 600));
    g.drawText(tr("welcome_to_zero_hijack_ca34"), c.removeFromTop(30), juce::Justification::centredLeft);
    wrapped(g, tr("plays_everything_on_your_mac_b99e"),
            c.removeFromTop(52).withTrimmedTop(6), fonts::sans(13.f), muted);

    auto row = [&](juce::Rectangle<int> area, const String& head, const String& body, int rightReserve, juce::Colour dot = juce::Colours::transparentBlack) {
        g.setColour(panelLine);
        g.fillRect(area.getX(), area.getY(), area.getWidth(), 1);
        auto t = area.withTrimmedTop(10).withTrimmedRight(rightReserve + 12);
        if (dot.getAlpha() > 0) {
            g.setColour(dot);
            g.fillEllipse(float(t.getX()), float(t.getY() + 6), 8.f, 8.f);
            t.removeFromLeft(16);
        }
        g.setColour(text);
        g.setFont(fonts::sans(13.f, 600));
        g.drawText(head, t.removeFromTop(20), juce::Justification::centredLeft);
        wrapped(g, body, t, fonts::sans(12.f), muted);
    };
    const bool ready = driverReady();
    const bool busy = core.engine().state() == engine::State::DriverBusy;
    row(driverRow, tr("audio_driver_7677"),
        busy ? core.describeError(Error{Err::DriverBusy})
             : ready ? tr("installed_and_working_a273")
                     : tr("it_has_to_be_installed_8acb"),
        install.isVisible() ? 172 : 0, busy ? warn : ready ? green : warn);
    row(deviceRow, tr("output_c3c5"), tr("where_the_chain_plays_it_274c"), 292);
    row(rawRow, tr("unprocessed_copy_optional_826a"),
        rawCopy.isEnabled() ? tr("sends_the_original_sound_to_02f8")
                            : tr("this_output_has_no_spare_44ea"),
        46);
    row(bufferRow, tr("fix_the_buffer_at_64_12c0"),
        tr("less_latency_more_cpu_load_9810"),
        46);
    wrapped(g, tr("continuing_sends_the_mac_s_f2e5"),
            footArea, fonts::sans(11.f), fainter);
}

}  // namespace zh::ui
