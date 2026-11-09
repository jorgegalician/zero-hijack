// Unit tests of the logic that has no audio hardware in it: latency arithmetic and the safety tuner,
// state migration, number formatting, chain file names. Run: ctest --test-dir build -C Release
#include <juce_core/juce_core.h>

#include "app/ChainFiles.h"
#include "app/EarDetection.h"
#include "app/StateMigration.h"
#include "common/NumberFormat.h"
#include "engine/Latency.h"
#include "plugins/eq/EqMath.h"

using namespace zh;
namespace eq = zh::plugins::eq;
namespace lat = zh::engine::latency;

namespace {

struct LatencyTests : public juce::UnitTest {
    LatencyTests() : juce::UnitTest("Latency", "ZeroHijack") {}
    void eq(uint32_t a, uint32_t b) { expectEquals(int(a), int(b)); }
    void runTest() override {
        beginTest("safetyFor follows the measured formula");
        eq(lat::safetyFor(32), 54u);     // the values measured on the reference interface
        eq(lat::safetyFor(64), 118u);
        eq(lat::safetyFor(128), 246u);
        eq(lat::safetyFor(8), lat::kMinSafety);

        beginTest("transport kinds");
        expect(lat::kindOf(lat::transport::usb) == lat::Kind::Direct);
        expect(lat::kindOf(lat::transport::thunderbolt) == lat::Kind::Direct);
        expect(lat::kindOf(lat::transport::builtIn) == lat::Kind::BuiltIn);
        expect(lat::kindOf(lat::transport::bluetoothLE) == lat::Kind::Bluetooth);
        expect(lat::kindOf(lat::transport::airPlay) == lat::Kind::AirPlay);
        expect(lat::kindOf(lat::transport::hdmi) == lat::Kind::Display);
        expect(lat::kindOf(lat::transport::displayPort) == lat::Kind::Display);
        expect(lat::kindOf(lat::transport::aggregate) == lat::Kind::Aggregate);
        expect(lat::kindOf(0) == lat::Kind::Other);

        beginTest("start estimate");
        // The reference interface (USB, its own safety offset 24): exactly the formula, nothing extra.
        eq(lat::startEstimate(64, 24, lat::transport::usb), lat::safetyFor(64));
        // A device that asks for a lead of its own reads earlier: that lead is added.
        eq(lat::startEstimate(64, 88, lat::transport::usb), lat::safetyFor(64) + 64);
        // Bluetooth starts generous.
        eq(lat::startEstimate(64, 24, lat::transport::bluetooth), lat::safetyFor(64) + 64 + 256);
        expect(lat::startEstimate(64, 24, lat::transport::hdmi) > lat::startEstimate(64, 24, lat::transport::usb));

        beginTest("tuner bound is above the estimate and widest for AirPlay and Bluetooth");
        const uint32_t est = lat::safetyFor(64);
        expect(lat::tunerBound(est, 64, lat::transport::usb) == est + 192);
        expect(lat::tunerBound(est, 64, lat::transport::bluetooth) > lat::tunerBound(est, 64, lat::transport::usb));
        expect(lat::tunerBound(est, 64, lat::transport::airPlay) > lat::tunerBound(est, 64, lat::transport::bluetooth));

        beginTest("added frames");
        eq(lat::addedFrames(96, 24, 0), 72u);   // the measured 1.5 ms at 48 kHz
        eq(lat::addedFrames(96, 24, 16), 88u);
        eq(lat::addedFrames(20, 24, 0), 0u);    // never negative
        eq(lat::addedFrames(96, 0, 0), 72u);    // a device that declares nothing is taken as the reference
    }
};

struct TunerTests : public juce::UnitTest {
    TunerTests() : juce::UnitTest("SafetyTuner", "ZeroHijack") {}
    using T = lat::SafetyTuner;
    T::Input in(int64_t margin, uint32_t applied, uint32_t bound = 400) { T::Input i; i.margin = margin; i.applied = applied; i.requested = applied; i.bound = bound; return i; }

    void runTest() override {
        beginTest("no reading, no decision");
        {
            T t;
            for (int i = 0; i < 20; ++i) expect(!t.tick(in(T::kNoReading, 118)).request);
        }
        beginTest("a healthy margin changes nothing");
        {
            T t;
            for (int i = 0; i < 40; ++i) expect(!t.tick(in(50, 118)).request);
        }
        beginTest("raises after two bad windows in a row, in a bounded step");
        {
            T t;
            std::optional<uint32_t> raised;
            for (int i = 0; i < 10 && !raised; ++i) raised = t.tick(in(-10, 118)).request;
            expect(raised.has_value());
            if (raised) {
                expect(*raised > 118u);
                expect(*raised <= 118u + 128u);
            }
        }
        beginTest("never raises beyond the bound");
        {
            T t;
            std::optional<uint32_t> raised;
            for (int i = 0; i < 10 && !raised; ++i) raised = t.tick(in(-500, 390, 400)).request;
            expect(raised.has_value() && *raised == 400u);
        }
        beginTest("does not lower for a minute after a raise");
        {
            T t;
            uint32_t applied = 118;
            for (int i = 0; i < 10; ++i)
                if (auto r = t.tick(in(-10, applied)).request) { applied = *r; break; }
            expect(applied > 118u);
            bool lowered = false;
            for (int i = 0; i < 55; ++i) lowered = lowered || t.tick(in(400, applied)).request.has_value();
            expect(!lowered);   // inside the hold
            for (int i = 0; i < 40; ++i) lowered = lowered || t.tick(in(400, applied)).request.has_value();
            expect(lowered);    // after it, ample slack brings the offset down
        }
        beginTest("lowers in one step after a long slack, never under the minimum");
        {
            T t;
            std::optional<uint32_t> cut;
            for (int i = 0; i < 40 && !cut; ++i) cut = t.tick(in(300, 200)).request;
            expect(cut.has_value());
            if (cut) { expect(*cut < 200u); expect(*cut >= lat::kMinSafety); }
        }
        beginTest("never cuts below the floor, and a cut that changes nothing is not asked for");
        {
            T t;
            bool asked = false, settled = false;
            for (int i = 0; i < 60; ++i) {
                T::Input i1 = in(2000, 1014, 2000);
                i1.floor = 1014;
                const auto d = t.tick(i1);
                asked = asked || d.request.has_value();
                settled = settled || d.settled;
            }
            expect(!asked);
            expect(settled);   // ample slack at the floor is a settled state, worth remembering
            T t2;
            std::optional<uint32_t> cut;
            for (int i = 0; i < 40 && !cut; ++i) {
                T::Input i2 = in(2000, 1500, 2000);
                i2.floor = 1014;
                cut = t2.tick(i2).request;
            }
            expect(cut.has_value() && *cut == 1014u);
        }
        beginTest("wireless outputs keep the formula as their floor; interfaces trim to the minimum");
        expectEquals(int(lat::tunerFloor(512, lat::transport::bluetooth)), int(lat::safetyFor(512)));
        expectEquals(int(lat::tunerFloor(512, lat::transport::airPlay)), int(lat::safetyFor(512)));
        expectEquals(int(lat::tunerFloor(64, lat::transport::usb)), int(lat::kMinSafety));
        expectEquals(int(lat::tunerFloor(512, lat::transport::builtIn)), int(lat::kMinSafety));
        expect(lat::tunerFloor(512, lat::transport::bluetooth) <= lat::startEstimate(512, 0, lat::transport::bluetooth));

        beginTest("a change in flight resets the counters");
        {
            T t;
            T::Input flying = in(-10, 118);
            flying.requested = 150;
            for (int i = 0; i < 10; ++i) expect(!t.tick(flying).request);
        }
        beginTest("settles after a long stable stretch");
        {
            T t;
            bool settled = false;
            for (int i = 0; i < 40; ++i) settled = settled || t.tick(in(60, 118)).settled;
            expect(settled);
        }
    }
};

struct FormatTests : public juce::UnitTest {
    FormatTests() : juce::UnitTest("Formatting", "ZeroHijack") {}
    void runTest() override {
        beginTest("numbers");
        expectEquals(juce::String(formatNumber(1.5, 1)), juce::String("1.5"));
        expectEquals(juce::String(formatNumber(1.5, 1, ",")), juce::String("1,5"));
        expectEquals(juce::String(formatNumber(1234.5, 0)), juce::String("1234"));   // %.0f rounds half to even
        expectEquals(juce::String::fromUTF8(formatNumber(-3.25, 2).c_str()), juce::String::fromUTF8("\xe2\x88\x92" "3.25"));
        expectEquals(juce::String(formatNumber(-0.04, 1)), juce::String("0.0"));     // rounds to zero: no sign
        expectEquals(juce::String::fromUTF8(formatNumber(-0.06, 1, ",").c_str()), juce::String::fromUTF8("\xe2\x88\x92" "0,1"));
        beginTest("chain file names");
        {
            using app::chainFileName;
            expect(chainFileName("My chain").endsWith(".json"));
            expect(chainFileName("My chain").startsWith("My chain-"));
            expect(chainFileName("a/b") != chainFileName("a:b"));                       // clean up to the same text, different files
            expect(chainFileName("  spaced  ") == chainFileName("spaced"));            // trimmed
            expect(chainFileName("Chain") != chainFileName("chain"));                  // case matters (APFS may not, the hash does)
            expect(chainFileName("///").startsWith("chain-") || chainFileName("///").isNotEmpty());
            expect(!chainFileName("a/b").contains("/"));
        }
    }
};

struct MigrationTests : public juce::UnitTest {
    MigrationTests() : juce::UnitTest("State migration", "ZeroHijack") {}

    static juce::DynamicObject::Ptr parse(const char* json) {
        auto v = juce::JSON::parse(json);
        return v.getDynamicObject();
    }
    app::MigrationEnv env() {
        app::MigrationEnv e;
        e.uidForName = [](const std::string& name) -> std::string {
            if (name == "Babyface Pro (73013074)") return "RMEUSBDevice-192-73013074";
            if (name == "Speakers") return "BuiltInSpeakerDevice";
            return {};
        };
        return e;
    }

    void runTest() override {
        beginTest("a state with no schema is brought to the current one");
        {
            auto o = parse(R"json({"deviceName":"Babyface Pro (73013074)","fallbackDevice":"Speakers","analyzerDevice":"Babyface Pro (73013074)",
                              "learntSafety":{"Babyface Pro (73013074)":118,"Gone Device":300},
                              "apps":[{"name":"Música","bundleID":"com.apple.Music","pinned":true,"gainDb":-3,"muted":false},
                                      {"name":"Music","bundleID":"com.apple.Music","pinned":false,"gainDb":0,"muted":false},
                                      {"name":"Zoom","bundleID":"","pinned":true,"gainDb":0,"muted":false}],
                              "ui":{"level":1,"language":2,"samples":false}})json");
            expect(o != nullptr);
            expect(app::migrateState(*o, env()));
            expectEquals(int(o->getProperty("schema")), app::kStateSchema);
            expectEquals(o->getProperty("deviceUID").toString(), juce::String("RMEUSBDevice-192-73013074"));
            expectEquals(o->getProperty("deviceName").toString(), juce::String("Babyface Pro (73013074)"));
            expectEquals(o->getProperty("fallbackUID").toString(), juce::String("BuiltInSpeakerDevice"));
            expectEquals(o->getProperty("analyzerDeviceUID").toString(), juce::String("RMEUSBDevice-192-73013074"));
            expect(!o->hasProperty("fallbackDevice") && !o->hasProperty("analyzerDevice"));
            auto* learnt = o->getProperty("learntSafety").getDynamicObject();
            expect(learnt != nullptr && int(learnt->getProperty("RMEUSBDevice-192-73013074")) == 118);
            expect(learnt != nullptr && !learnt->hasProperty("Gone Device") && !learnt->hasProperty("Babyface Pro (73013074)"));
            expect(bool(o->getProperty("onboarded")));
            // Old defaults are kept for a state that predates the keys.
            expect(bool(o->getProperty("analyzerEnabled")));
            expectEquals(int(o->getProperty("analyzerOut")), 4);
            expectEquals(int(o->getProperty("bufferFrames")), 64);
            // One entry per app, the pinned one kept; a name-only entry stays as it is.
            auto* apps = o->getProperty("apps").getArray();
            expect(apps != nullptr && apps->size() == 2);
            if (apps) { expect(bool((*apps)[0]["pinned"])); expectEquals(double((*apps)[0]["gainDb"]), -3.0); }
            // The old Essential/Expert presets did not choose the switches: they are dropped, the language is kept.
            auto* ui = o->getProperty("ui").getDynamicObject();
            expect(ui != nullptr && !ui->hasProperty("samples") && !ui->hasProperty("level") && int(ui->getProperty("language")) == 2);
        }
        beginTest("a state with the old implicit device gets its name");
        {
            auto o = parse(R"json({"mainOut":0})json");
            app::migrateState(*o, env());
            expectEquals(o->getProperty("deviceName").toString(), juce::String("Babyface"));
        }
        beginTest("user-chosen interface switches survive");
        {
            auto o = parse(R"json({"ui":{"level":2,"samples":false,"lufs":true}})json");
            app::migrateState(*o, env());
            auto* ui = o->getProperty("ui").getDynamicObject();
            expect(ui != nullptr && ui->hasProperty("samples") && !bool(ui->getProperty("samples")));
        }
        beginTest("migrating twice changes nothing");
        {
            auto o = parse(R"json({"deviceName":"Speakers"})json");
            expect(app::migrateState(*o, env()));
            const auto once = juce::JSON::toString(juce::var(o.get()));
            expect(!app::migrateState(*o, env()));
            expectEquals(juce::JSON::toString(juce::var(o.get())), once);
        }
        beginTest("every device a strip used gets a role");
        {
            auto o = parse(R"json({"schema":1,"deviceUID":"AirPods",
                              "outputs":[{"name":"Analyzer","pair":6,"device":"Babyface"},{"name":"Out 3/4","pair":2},
                                         {"name":"Speakers","pair":0,"device":"BuiltIn"},{"name":"Analyzer 2","pair":4,"device":"Babyface"}],
                              "inputs":[{"name":"Mic","device":"Babyface"},{"name":"Cam","device":"Webcam"},{"name":"Mic 2","device":"Babyface"}]})json");
            expect(app::migrateState(*o, env()));
            auto* outs = o->getProperty("outputDevices").getArray();
            expect(outs != nullptr && outs->size() == 2 && (*outs)[0].toString() == "Babyface" && (*outs)[1].toString() == "BuiltIn");
            expectEquals(o->getProperty("inputDevice").toString(), juce::String("Babyface"));
            auto* ins = o->getProperty("inputDevices").getArray();
            expect(ins != nullptr && ins->size() == 1 && (*ins)[0].toString() == "Webcam");
            expectEquals(o->getProperty("listeningDevice").toString(), juce::String("AirPods"));
        }
        beginTest("no strips, no secondaries");
        {
            auto o = parse(R"json({"schema":1,"deviceUID":"AirPods"})json");
            app::migrateState(*o, env());
            auto* outs = o->getProperty("outputDevices").getArray();
            expect(outs != nullptr && outs->isEmpty());
            expectEquals(o->getProperty("inputDevice").toString(), juce::String());
        }
        beginTest("a state from the future is left alone");
        {
            auto o = parse(R"json({"schema":99,"deviceName":"Speakers"})json");
            expect(!app::migrateState(*o, env()));
            expect(!o->hasProperty("deviceUID"));
        }
        beginTest("preference keys");
        expectEquals(app::appPrefKey("com.apple.Music", "Música"), juce::String("com.apple.Music"));
        expectEquals(app::appPrefKey("", "afplay"), juce::String("afplay"));
    }
};

// A ten-band headphone-style correction of our own: peaks, a low shelf and two high shelves, with a band at 20 Hz range.
const char* kHeadphones = R"apo(Preamp: -6.8 dB
Filter 1: ON PK Fc 25 Hz Gain 3.0 dB Q 1.00
Filter 2: ON PK Fc 110 Hz Gain -2.0 dB Q 0.80
Filter 3: ON LSC Fc 120 Hz Gain 4.0 dB Q 0.71
Filter 4: ON PK Fc 240 Hz Gain -1.2 dB Q 1.00
Filter 5: ON PK Fc 1100 Hz Gain -1.0 dB Q 1.40
Filter 6: ON HSC Fc 2200 Hz Gain 3.0 dB Q 0.71
Filter 7: ON PK Fc 2900 Hz Gain -1.5 dB Q 2.50
Filter 8: ON PK Fc 3600 Hz Gain -3.0 dB Q 2.50
Filter 9: ON PK Fc 5200 Hz Gain -2.8 dB Q 3.00
Filter 10: ON HSC Fc 10000 Hz Gain -2.0 dB Q 0.71
)apo";

struct EqTests : public juce::UnitTest {
    EqTests() : juce::UnitTest("Equalizer", "ZeroHijack") {}

    // Largest difference in dB between the section cascade and the analog prototypes, 20 Hz to 20 kHz.
    static double worstError(const std::vector<eq::Band>& bands, double fs, eq::Definition d, double floorDb = -1e9) {
        const auto sections = eq::sectionsOf(bands, fs, d);
        double worst = 0;
        for (int i = 0; i <= 480; ++i) {
            const double hz = 20.0 * std::pow(1000.0, i / 480.0);
            if (hz >= 0.5 * fs) break;
            double ref = 0;
            for (auto& b : bands) ref += eq::toDb(std::abs(eq::analog(b, hz)));
            if (ref >= floorDb) worst = std::max(worst, std::abs(eq::curveDb(sections, hz, fs) - ref));
        }
        return worst;
    }

    void runTest() override {
        const auto hd = eq::parseApo(kHeadphones);

        beginTest("the APO text of a ten-band preset is read in full");
        expect(hd.hasPreamp);
        expectWithinAbsoluteError(hd.preampDb, -6.8, 1e-9);
        expectEquals(int(hd.bands.size()), 10);
        expectEquals(hd.skipped, 0);
        expect(hd.bands[2].type == eq::Type::LowShelf && hd.bands[2].hz == 120.0 && hd.bands[2].gainDb == 4.0 && hd.bands[2].q == 0.71);
        expect(hd.bands[9].type == eq::Type::HighShelf && hd.bands[9].gainDb == -2.0);

        beginTest("APO text round-trips; filters the EQ does not have are counted");
        {
            const auto again = eq::parseApo(eq::formatApo(hd.preampDb, hd.bands));
            expect(again.bands == hd.bands);
            expectWithinAbsoluteError(again.preampDb, hd.preampDb, 1e-9);
            const auto mixed = eq::parseApo("Filter 1: ON HP Fc 30 Hz\nFilter 2: OFF PK Fc 1000 Hz Gain 3 dB BW Oct 1.0\nFilter 3: ON NO Fc 50 Hz Q 5\nrubbish\n");
            expectEquals(int(mixed.bands.size()), 2);
            expectEquals(mixed.skipped, 1);   // the notch
            expect(mixed.bands[0].type == eq::Type::HighPass && mixed.bands[0].hz == 30.0 && mixed.bands[0].slope == 12);
            expect(!mixed.bands[1].on);
            expectWithinAbsoluteError(mixed.bands[1].q, 1.0 / (2.0 * std::sinh(0.5 * std::log(2.0))), 1e-9);   // 1 octave
            expect(eq::parseApo("Preamp: 2,5 dB").preampDb == 2.5);
        }

        beginTest("cookbook coefficients against known values");
        {
            // RBJ peak, fs 48 kHz, 1 kHz, +6 dB, Q 1: computed by hand from the cookbook.
            eq::Band b{eq::Type::Peak, true, 1000.0, 6.0, 1.0};
            const auto c = eq::cookbook(b, 48000.0);
            const double A = std::pow(10.0, 6.0 / 40.0), w = 2 * eq::kPi * 1000.0 / 48000.0, al = std::sin(w) / 2.0;
            const double a0 = 1 + al / A;
            expectWithinAbsoluteError(c.b0, (1 + al * A) / a0, 1e-12);
            expectWithinAbsoluteError(c.a1, -2 * std::cos(w) / a0, 1e-12);
            expectWithinAbsoluteError(c.a2, (1 - al / A) / a0, 1e-12);
            // The gain at the centre is the band's gain, and a shelf reaches its gain far from its corner.
            expectWithinAbsoluteError(eq::toDb(std::abs(eq::digital(c, 1000.0, 48000.0))), 6.0, 1e-9);
            eq::Band ls{eq::Type::LowShelf, true, 200.0, 8.0, 0.71};
            expectWithinAbsoluteError(eq::toDb(std::abs(eq::digital(eq::cookbook(ls, 48000.0), 1.0, 48000.0))), 8.0, 0.01);
        }

        beginTest("auto preamp is minus the peak of the curve");
        for (double fs : {44100.0, 48000.0, 96000.0}) {
            expectWithinAbsoluteError(eq::autoPreampDb(hd.bands, fs, eq::Definition::Cookbook), -6.82, 0.03);
            expectWithinAbsoluteError(eq::autoPreampDb(hd.bands, fs, eq::Definition::Analog), -6.82, 0.03);
        }
        expect(eq::autoPreampDb({}, 48000.0, eq::Definition::Analog) == 0.0);
        expect(eq::autoPreampDb({eq::Band{eq::Type::Peak, true, 1000.0, -6.0, 1.0}}, 48000.0, eq::Definition::Analog) == 0.0);   // only cuts

        beginTest("the matched sections follow the analog curve up to 20 kHz");
        for (double fs : {44100.0, 48000.0, 96000.0, 192000.0}) {
            expect(worstError(hd.bands, fs, eq::Definition::Analog) < 0.1);
            // The cookbook sections drift from the analog curve near Nyquist (0.38 dB at 44.1 kHz); the matched ones are several times closer.
            expect(worstError(hd.bands, fs, eq::Definition::Analog) < worstError(hd.bands, fs, eq::Definition::Cookbook) / 3.0);
        }

        beginTest("matched sections are stable at any setting, and exact at the band frequency below 0.3 fs");
        for (double fs : {44100.0, 48000.0, 96000.0})
            for (auto type : {eq::Type::Peak, eq::Type::LowShelf, eq::Type::HighShelf})
                for (double hz : {20.0, 100.0, 1000.0, 10000.0, 19000.0})
                    for (double gain : {-18.0, -3.0, 3.0, 18.0})
                        for (double q : {0.1, 0.71, 3.0, 18.0}) {
                            const eq::Band b{type, true, hz, gain, q};
                            const auto c = eq::matched(b, fs);
                            // Jury: poles inside the unit circle.
                            expect(std::abs(c.a2) < 1.0 && std::abs(c.a1) < 1.0 + c.a2);
                            // Zeros too, so the section is minimum phase.
                            expect(std::abs(c.b2) < std::abs(c.b0));
                            const double at = eq::toDb(std::abs(eq::digital(c, std::min(hz, 0.49 * fs), fs)));
                            const double want = eq::toDb(std::abs(eq::analog(b, std::min(hz, 0.49 * fs))));
                            if (hz <= 0.3 * fs) expectWithinAbsoluteError(at, want, 1e-4);
                        }

        beginTest("high and low passes: Butterworth, -3 dB at the corner, the slope asked for, stable and minimum phase");
        for (double fs : {44100.0, 48000.0, 96000.0})
            for (bool high : {false, true})
                for (int slope : {6, 12, 18, 24, 36, 48})
                    for (double hz : {30.0, 200.0, 2000.0, 12000.0}) {
                        eq::Band b;
                        b.type = high ? eq::Type::HighPass : eq::Type::LowPass;
                        b.hz = hz;
                        b.slope = slope;
                        b.q = std::sqrt(0.5);
                        const auto sec = eq::sections(b, fs, eq::Definition::Analog);
                        expectEquals(int(sec.size()), (slope / 6 + 1) / 2);
                        for (auto& c : sec) {
                            expect(std::abs(c.a2) < 1.0 && std::abs(c.a1) < 1.0 + c.a2);
                            expect(std::abs(c.b2) <= std::abs(c.b0) + 1e-12);
                        }
                        // The corner is -3 dB for every order, and an octave away the cut has the asked-for slope.
                        expectWithinAbsoluteError(eq::toDb(std::abs(eq::analog(b, hz))), -3.01, 0.01);
                        const double octave = eq::toDb(std::abs(eq::analog(b, high ? hz / 2 : hz * 2)));
                        expect(octave < -slope * 0.8 + 0.5 && octave > -slope - 1.5);
                        if (hz <= 0.3 * fs) expectWithinAbsoluteError(eq::curveDb(sec, hz, fs), -3.01, 0.05);
                        if (hz <= 0.1 * fs && slope % 12 == 0) {   // first-order stages are bilinear: they cramp near Nyquist
                            for (double f : {hz / 4, hz / 2, hz * 2, hz * 4}) {   // where the cut is still audible and below 0.2 fs
                                const double want = eq::toDb(std::abs(eq::analog(b, f)));
                                if (f > 20 && f < 0.2 * fs && want > -40) expectWithinAbsoluteError(eq::curveDb(sec, f, fs), want, 0.15);
                            }
                        }
                    }
        {
            // 12 dB/oct honours Q (and the matched section stays on the analog curve down to -40 dB).
            eq::Band lp{eq::Type::LowPass, true, 1000.0, 0.0, 2.0, 12};
            expectWithinAbsoluteError(eq::toDb(std::abs(eq::analog(lp, 1000.0))), eq::toDb(2.0), 1e-9);
            expect(worstError({lp}, 48000.0, eq::Definition::Analog, -40.0) < 0.2);   // where it is not already 40 dB down
            const auto apo = eq::parseApo(eq::formatApo(0.0, {lp}));
            expectEquals(int(apo.bands.size()), 1);
            expect(apo.bands[0].type == eq::Type::LowPass && apo.bands[0].hz == 1000.0);
            expectWithinAbsoluteError(apo.bands[0].q, 2.0, 1e-3);
        }
        expect(eq::autoPreampDb({eq::Band{eq::Type::HighPass, true, 30.0, 0.0, 0.71, 24}}, 48000.0, eq::Definition::Analog) == 0.0);   // only cuts

        beginTest("a flat EQ designs nothing");
        expect(eq::sectionsOf({eq::Band{eq::Type::Peak, true, 1000.0, 0.0, 1.0}, eq::Band{eq::Type::Peak, false, 1000.0, 6.0, 1.0}}, 48000.0, eq::Definition::Analog).empty());
    }
};

EqTests eqTests;

LatencyTests latencyTests;
TunerTests tunerTests;
FormatTests formatTests;
MigrationTests migrationTests;


struct EarDetectionTests : public juce::UnitTest {
    EarDetectionTests() : juce::UnitTest("EarDetection", "ZeroHijack") {}
    using A = app::EarDetection::Action;
    void runTest() override {
        beginTest("first reading is not a transition");
        { app::EarDetection e; expect(e.update(true, false, true, 0) == A::None); }

        beginTest("a bud out while playing pauses; back in within the window resumes");
        { app::EarDetection e; e.update(true, true, true, 0);
          expect(e.update(true, false, true, 1) == A::Pause);
          expect(e.update(true, false, false, 2) == A::None);
          expect(e.update(true, true, false, 5) == A::Play); }

        beginTest("back in after the window stays paused");
        { app::EarDetection e; e.update(true, true, true, 0);
          expect(e.update(true, false, true, 1) == A::Pause);
          expect(e.update(true, true, false, 1 + app::EarDetection::kResumeWindowSeconds + 1) == A::None); }

        beginTest("nothing playing: no pause, and no play on the way back");
        { app::EarDetection e; e.update(true, true, false, 0);
          expect(e.update(true, false, false, 1) == A::None);
          expect(e.update(true, true, false, 2) == A::None); }

        beginTest("losing the reading forgets the pause");
        { app::EarDetection e; e.update(true, true, true, 0);
          expect(e.update(true, false, true, 1) == A::Pause);
          expect(e.update(false, false, false, 2) == A::None);
          expect(e.update(true, true, false, 3) == A::None); }
    }
};
static EarDetectionTests earDetectionTests;

}  // namespace

int main() {
    juce::UnitTestRunner runner;
    runner.runTestsInCategory("ZeroHijack");
    int failures = 0, total = 0;
    for (int i = 0; i < runner.getNumResults(); ++i) {
        const auto* r = runner.getResult(i);
        failures += r->failures;
        total += r->passes + r->failures;
        for (auto& m : r->messages) std::fprintf(stderr, "  %s\n", m.toRawUTF8());
    }
    std::fprintf(stderr, "%d checks, %d failed\n", total, failures);
    return failures == 0 ? 0 : 1;
}
