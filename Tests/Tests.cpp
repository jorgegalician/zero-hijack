// Unit tests of the logic that has no audio hardware in it: latency arithmetic and the safety tuner, the HTTP request parser,
// state migration, number formatting, chain file names. Run: ctest --test-dir build -C Release
#include <juce_core/juce_core.h>

#include "app/ChainFiles.h"
#include "app/StateMigration.h"
#include "common/NumberFormat.h"
#include "common/Util.h"
#include "control/HttpParser.h"
#include "engine/Latency.h"

using namespace zh;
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

struct HttpTests : public juce::UnitTest {
    HttpTests() : juce::UnitTest("HTTP", "ZeroHijack") {}
    void runTest() override {
        beginTest("parses the request line, query and Host");
        {
            auto p = control::parseRequest("GET /plugin/3/toggle?token=abc&x=1%202 HTTP/1.1\r\nHost: 127.0.0.1:47831\r\nAccept: */*\r\n\r\n");
            expect(p.ok);
            expectEquals(juce::String(p.request.method), juce::String("GET"));
            expectEquals(juce::String(p.request.path), juce::String("/plugin/3/toggle"));
            expectEquals(juce::String(p.request.query["token"]), juce::String("abc"));
            expectEquals(juce::String(p.request.query["x"]), juce::String("1 2"));
            expectEquals(juce::String(p.request.host), juce::String("127.0.0.1:47831"));
        }
        beginTest("url decoding of the path");
        expectEquals(juce::String(control::parseRequest("GET /chain/Mi%20cadena HTTP/1.1\r\n\r\n").request.path), juce::String("/chain/Mi cadena"));
        expectEquals(juce::String(control::urlDecode("a%zzb+c")), juce::String("a%zzb c"));
        beginTest("rejects what is not a request line");
        expect(!control::parseRequest("").ok);
        expect(!control::parseRequest("garbage\r\n\r\n").ok);
        expect(!control::parseRequest(" /x HTTP/1.1\r\n\r\n").ok);
        beginTest("header names are case-insensitive and the host is lower-cased");
        expectEquals(juce::String(control::parseRequest("GET / HTTP/1.1\r\nhOsT:   LocalHost:80\r\n\r\n").request.host), juce::String("localhost:80"));
        beginTest("only the loopback names are accepted as Host");
        expect(control::hostAllowed("127.0.0.1:47831", 47831));
        expect(control::hostAllowed("localhost:47831", 47831));
        expect(control::hostAllowed("[::1]:47831", 47831));
        expect(!control::hostAllowed("evil.example:47831", 47831));    // DNS rebinding
        expect(!control::hostAllowed("127.0.0.1.evil.example:47831", 47831));
        expect(!control::hostAllowed("127.0.0.1:1234", 47831));
        expect(!control::hostAllowed("", 47831));
        beginTest("constant-time comparison");
        expect(constantTimeEquals("abc123", "abc123"));
        expect(!constantTimeEquals("abc123", "abc124"));
        expect(!constantTimeEquals("abc", "abcd"));
        expect(constantTimeEquals("", ""));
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

LatencyTests latencyTests;
TunerTests tunerTests;
HttpTests httpTests;
FormatTests formatTests;
MigrationTests migrationTests;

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
