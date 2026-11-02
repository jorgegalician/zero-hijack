#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

// Pure latency arithmetic of the driver's safety offset: no CoreAudio, no JUCE, so it can be tested on its own.
namespace zh::engine::latency {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return (uint32_t(uint8_t(a)) << 24) | (uint32_t(uint8_t(b)) << 16) | (uint32_t(uint8_t(c)) << 8) | uint32_t(uint8_t(d));
}

// kAudioDeviceTransportType* values.
namespace transport {
constexpr uint32_t builtIn = fourcc('b', 'l', 't', 'n'), usb = fourcc('u', 's', 'b', ' '), firewire = fourcc('1', '3', '9', '4'),
                   pci = fourcc('p', 'c', 'i', ' '), thunderbolt = fourcc('t', 'h', 'u', 'n'), avb = fourcc('e', 'a', 'v', 'b'),
                   bluetooth = fourcc('b', 'l', 'u', 'e'), bluetoothLE = fourcc('b', 'l', 'e', ' '), hdmi = fourcc('h', 'd', 'm', 'i'),
                   displayPort = fourcc('d', 'p', 'r', 't'), airPlay = fourcc('a', 'i', 'r', 'p'), aggregate = fourcc('g', 'r', 'u', 'p'),
                   virtualDevice = fourcc('v', 'i', 'r', 't');
}  // namespace transport

constexpr uint32_t kGuardFrames = 24;         // margin kept between when frames arrive and when the interface needs them
constexpr uint32_t kAssumedCycle = 64;        // driver chunk size assumed when sizing the offset (smallest usual client)
constexpr uint32_t kMeasuredOffset = 30;      // measured on a USB interface: margin = cycle + safety - 2*buffer - 30
constexpr uint32_t kMinSafety = 48;
constexpr uint32_t kInterfaceSafetyFallback = 24;   // the safety offset the formula was measured with
constexpr uint32_t kTunerHeadroom = 192;      // how far above the estimate the auto-tuner may raise the offset

// The offset that keeps the driver far enough ahead of an interface that reads a whole `buffer` at once.
constexpr uint32_t safetyFor(uint32_t buffer) {
    const uint32_t need = 2 * buffer + kMeasuredOffset + kGuardFrames;
    return std::max(kMinSafety, need > kAssumedCycle ? need - kAssumedCycle : 0u);
}

enum class Kind { Direct, BuiltIn, Bluetooth, AirPlay, Display, Aggregate, Other };

constexpr Kind kindOf(uint32_t t) {
    using namespace transport;
    if (t == usb || t == firewire || t == pci || t == thunderbolt || t == avb) return Kind::Direct;
    if (t == builtIn) return Kind::BuiltIn;
    if (t == bluetooth || t == bluetoothLE) return Kind::Bluetooth;
    if (t == airPlay) return Kind::AirPlay;
    if (t == hdmi || t == displayPort) return Kind::Display;
    if (t == aggregate) return Kind::Aggregate;
    return Kind::Other;
}

// Extra frames to start with on top of the formula, per kind of transport. Direct (USB, Thunderbolt, PCIe, FireWire,
// AVB) is what the formula was measured on, so it adds nothing: whatever lead such a device asks for itself is added from
// its own declared safety offset. The other kinds have irregular or large buffers; they start generous and the tuner
// brings the offset down when the margin allows. These values come from reasoning about each transport, not from
// measurements: the matrix in docs/LATENCY.md is where measured numbers replace them.
constexpr uint32_t startExtra(Kind k, uint32_t buffer) {
    switch (k) {
    case Kind::Direct: return 0;
    case Kind::BuiltIn: return 32;
    case Kind::Bluetooth: return buffer + 256;
    case Kind::AirPlay: return buffer + 512;
    case Kind::Display: return buffer + 128;
    case Kind::Aggregate: return 64;
    default: return 32;
    }
}

// The offset to start with: the formula, the device's own lead beyond what the formula assumed, and the transport's extra.
constexpr uint32_t startEstimate(uint32_t buffer, uint32_t deviceSafety, uint32_t transportType) {
    uint32_t est = safetyFor(buffer);
    if (deviceSafety > kInterfaceSafetyFallback) est += deviceSafety - kInterfaceSafetyFallback;
    return est + startExtra(kindOf(transportType), buffer);
}

// Upper bound for the tuner: it may raise the offset this far above the estimate and no further.
constexpr uint32_t tunerBound(uint32_t estimate, uint32_t buffer, uint32_t transportType) {
    uint32_t headroom = kTunerHeadroom;
    switch (kindOf(transportType)) {
    case Kind::Bluetooth: headroom = 512 + buffer; break;
    case Kind::AirPlay: headroom = 1024 + buffer; break;
    case Kind::Display: headroom = 384; break;
    case Kind::Aggregate: headroom = 256; break;
    case Kind::BuiltIn: headroom = 256; break;
    default: break;
    }
    return estimate + headroom;
}

// The lowest offset the tuner may cut to. Every restart of the driver's IO (a resume, a safety change, a client joining)
// gives it a new phase against the device's IO, which moves the margin by hundreds of frames, so a cut to what the
// margin shows now can be late after the next restart. Wireless outputs carry 100 ms or more of their own latency: they
// keep the formula, which holds for the smallest client at any phase. Other devices trim to the margin.
constexpr uint32_t tunerFloor(uint32_t buffer, uint32_t transportType) {
    switch (kindOf(transportType)) {
    case Kind::Bluetooth:
    case Kind::AirPlay: return safetyFor(buffer);
    default: return kMinSafety;
    }
}

// Frames the driver adds to what playing straight into the interface costs.
constexpr uint32_t addedFrames(uint32_t driverSafety, uint32_t deviceSafety, uint32_t readDelay) {
    const uint32_t base = deviceSafety ? deviceSafety : kInterfaceSafetyFallback;
    return (driverSafety > base ? driverSafety - base : 0) + readDelay;
}

// Keeps the driver's lead just above what the interface needs. The right value depends on how big the chunks are that
// the apps make the driver mix, which changes as apps come and go. It raises the offset only when frames keep arriving
// late (two readings in a row), in small steps and never beyond `bound`; lowers it in one step after a while of ample
// slack; and never lowers it for a minute after a raise. Each change makes the HAL pause audio for a few tens of
// milliseconds, so changes must be rare. Call once a second.
class SafetyTuner {
public:
    static constexpr int64_t kNoReading = INT64_MAX;
    static constexpr int64_t kGuard = 24;

    struct Input {
        int64_t margin = kNoReading;   // smallest margin since the last call
        uint32_t applied = 0;          // offset the driver declares now
        uint32_t requested = 0;        // offset last asked for
        uint32_t bound = 0;            // never request more than this
        uint32_t floor = kMinSafety;   // never cut below this
    };
    struct Decision {
        std::optional<uint32_t> request;   // ask the driver for this offset
        bool settled = false;              // stable for a long while: worth remembering for this device
    };

    Decision tick(const Input& in) {
        Decision d;
        if (hold_ > 0) --hold_;
        if (in.applied == 0 || in.applied != in.requested) {
            quiet_ = 0;   // a change is in flight
            bad_ = 0;
            return d;
        }
        if (in.margin == kNoReading || ++quiet_ < 3) return d;
        if (in.margin < kGuard / 2) {
            if (++bad_ >= 2) {
                const uint32_t step = uint32_t(std::clamp<int64_t>(kGuard - in.margin + 16, 16, 128));
                d.request = std::min(in.applied + step, in.bound);
                quiet_ = bad_ = slack_ = 0;
                hold_ = 60;
            }
        } else if (in.margin > kGuard + 96) {
            bad_ = 0;
            if (++slack_ >= 12 && hold_ == 0) {
                const uint32_t cut = uint32_t(in.margin - kGuard - 40);
                const uint32_t target = std::max(in.floor, in.applied > cut ? in.applied - cut : in.floor);
                if (target < in.applied) {
                    d.request = target;
                    quiet_ = 0;
                }
                slack_ = 0;
            }
        } else {
            bad_ = slack_ = 0;
        }
        d.settled = quiet_ >= 30 && hold_ == 0;
        return d;
    }

    void reset() { quiet_ = slack_ = hold_ = bad_ = 0; }
    int hold() const { return hold_; }

private:
    int quiet_ = 0, slack_ = 0, hold_ = 0, bad_ = 0;
};

}  // namespace zh::engine::latency
