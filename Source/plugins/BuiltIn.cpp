#include "BuiltIn.h"

#include "app/Core.h"
#include "app/Text.h"
#include "plugins/eq/EqPlugin.h"
#include "ui/Look.h"
#include "ui/Views.h"
#include "ui/Widgets.h"

namespace zh::plugins {

namespace {

using juce::String;

constexpr const char* kGainId = "ZeroHijack:Gain";
constexpr float kMinDb = app::Core::kAppMinDb, kMaxDb = 24.f;   // the bottom of the range is silence

juce::PluginDescription gainDescription() {
    juce::PluginDescription d;
    d.name = d.descriptiveName = "Gain";
    d.pluginFormatName = kFormatName;
    d.category = "Utility";
    d.manufacturerName = "Zero Hijack";
    d.version = JUCE_APPLICATION_VERSION_STRING;
    d.fileOrIdentifier = kGainId;
    d.uniqueId = d.deprecatedUid = String(kGainId).hashCode();
    d.numInputChannels = d.numOutputChannels = 2;
    return d;
}

// Raises or lowers the level. Nothing else: no latency, no colour.
class GainProcessor : public juce::AudioPluginInstance {
public:
    GainProcessor()
        : juce::AudioPluginInstance(BusesProperties()
                                        .withInput("Input", juce::AudioChannelSet::stereo())
                                        .withOutput("Output", juce::AudioChannelSet::stereo())) {
        auto p = std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"gain", 1}, "Gain",
                                                             juce::NormalisableRange<float>(kMinDb, kMaxDb, 0.5f), 0.f,
                                                             juce::AudioParameterFloatAttributes().withLabel("dB"));
        gain = p.get();
        addHostedParameter(std::move(p));
    }

    float db() const { return gain->get(); }
    void setDb(float v) { *gain = juce::jlimit(kMinDb, kMaxDb, v); }

    void fillInPluginDescription(juce::PluginDescription& d) const override { d = gainDescription(); }
    const String getName() const override { return "Gain"; }

    void prepareToPlay(double rate, int) override {
        smoothed.reset(rate, 0.02);   // 20 ms: moving the slider never clicks
        smoothed.setCurrentAndTargetValue(linear());
    }
    void releaseResources() override {}
    void reset() override { smoothed.setCurrentAndTargetValue(linear()); }   // after a pause: the new level from the first sample
    bool isBusesLayoutSupported(const BusesLayout& l) const override {
        const auto in = l.getMainInputChannelSet();
        return in == l.getMainOutputChannelSet() && (in == juce::AudioChannelSet::stereo() || in == juce::AudioChannelSet::mono());
    }
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override {
        smoothed.setTargetValue(linear());
        if (!smoothed.isSmoothing()) {
            buffer.applyGain(smoothed.getTargetValue());
            return;
        }
        const int n = buffer.getNumSamples(), channels = getTotalNumInputChannels();
        for (int i = 0; i < n; ++i) {
            const float g = smoothed.getNextValue();
            for (int c = 0; c < channels; ++c) buffer.getWritePointer(c)[i] *= g;
        }
    }

    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}

    void getStateInformation(juce::MemoryBlock& out) override {
        juce::ValueTree t("ZeroHijackGain");
        t.setProperty("db", db(), nullptr);
        juce::MemoryOutputStream s(out, false);
        t.writeToStream(s);
    }
    void setStateInformation(const void* data, int size) override {
        const auto t = juce::ValueTree::readFromData(data, size_t(size));
        if (t.hasType("ZeroHijackGain")) setDb(float(t.getProperty("db", 0.f)));
    }

private:
    float linear() const { return db() <= kMinDb ? 0.f : juce::Decibels::decibelsToGain(db()); }

    juce::AudioParameterFloat* gain = nullptr;
    juce::LinearSmoothedValue<float> smoothed;
};

// The slider and figure, in the app's own style. Double click returns to 0 dB.
class GainEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit GainEditor(GainProcessor& p) : juce::AudioProcessorEditor(p), proc(p) {
        slider.minDb = kMinDb;
        slider.maxDb = kMaxDb;
        slider.thumbPx = 16.f;
        slider.setWantsKeyboardFocus(true);
        slider.setTitle("Gain");
        slider.setDb(proc.db());
        slider.onChange = [this](float d) { proc.setDb(d); repaint(); };
        addAndMakeVisible(slider);
        setSize(360, 132);
        startTimerHz(15);   // follows changes made elsewhere (a loaded chain, Stream Deck)
    }
    // Hosted AU / VST3 wrappers do this themselves; without it the processor keeps a dangling active editor and
    // refuses to create another one, so the window could not be opened again.
    ~GainEditor() override { proc.editorBeingDeleted(this); }

    void paint(juce::Graphics& g) override {
        using namespace ui;
        g.fillAll(pal::bg);
        auto r = getLocalBounds().reduced(20, 16);
        auto head = r.removeFromTop(28);
        drawLabel(g, "GAIN", head, pal::muted);
        g.setColour(pal::strong);
        g.setFont(fonts::mono(22.f, 600));
        g.drawText(fmtGain(proc.db(), false), head, juce::Justification::centredRight);
    }
    void resized() override { slider.setBounds(getLocalBounds().reduced(20, 16).withTrimmedTop(44).removeFromTop(36)); }

private:
    void timerCallback() override {
        if (proc.db() != slider.getDb()) { slider.setDb(proc.db()); repaint(); }
    }

    GainProcessor& proc;
    ui::GainSlider slider;
};

juce::AudioProcessorEditor* GainProcessor::createEditor() { return new GainEditor(*this); }

}  // namespace

juce::Array<juce::PluginDescription> BuiltInFormat::descriptions() { return {gainDescription(), eqDescription()}; }

void BuiltInFormat::findAllTypesForFile(juce::OwnedArray<juce::PluginDescription>& out, const String& id) {
    for (auto& d : descriptions())
        if (d.fileOrIdentifier == id) out.add(new juce::PluginDescription(d));
}

bool BuiltInFormat::fileMightContainThisPluginType(const String& id) { return id == kGainId || id == kEqId; }

String BuiltInFormat::getNameOfPluginFromIdentifier(const String& id) { return id == kGainId ? "Gain" : id == kEqId ? "Equalizer" : String(); }

void BuiltInFormat::createPluginInstance(const juce::PluginDescription& d, double rate, int block, PluginCreationCallback cb) {
    if (d.fileOrIdentifier == kEqId) {
        auto p = createEq();
        p->setRateAndBufferSizeDetails(rate, block);
        cb(std::move(p), {});
        return;
    }
    if (d.fileOrIdentifier != kGainId) {
        cb(nullptr, "Unknown built-in plug-in: " + d.fileOrIdentifier);
        return;
    }
    auto p = std::make_unique<GainProcessor>();
    p->setRateAndBufferSizeDetails(rate, block);
    cb(std::move(p), {});
}

}  // namespace zh::plugins
