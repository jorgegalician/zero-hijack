#pragma once

namespace zh::app {

// What macOS does with AirPods when a bud comes out, which it does not do while Zero Hijack owns the system output:
// pause the Now Playing app, and resume it if the bud is back within a short while and we were the ones who paused.
class EarDetection {
public:
    enum class Action { None, Pause, Play };

    static constexpr double kResumeWindowSeconds = 15.0;   // what macOS allows

    // `reading`: nothing when the device has no (enabled) in-ear detection. `now`: any monotonic clock, in seconds.
    Action update(bool hasReading, bool bothIn, bool playing, double now) {
        if (!hasReading) { reset(); return Action::None; }
        if (pausedByUs_ && now - pausedAt_ > kResumeWindowSeconds) pausedByUs_ = false;
        if (!known_) { known_ = true; bothIn_ = bothIn; return Action::None; }   // no transition from unknown
        const bool was = bothIn_;
        bothIn_ = bothIn;
        if (was && !bothIn && playing) { pausedByUs_ = true; pausedAt_ = now; return Action::Pause; }
        if (!was && bothIn && pausedByUs_) { pausedByUs_ = false; return Action::Play; }
        return Action::None;
    }

    void reset() { known_ = false; bothIn_ = true; pausedByUs_ = false; }

private:
    bool known_ = false, bothIn_ = true, pausedByUs_ = false;
    double pausedAt_ = 0;
};

}  // namespace zh::app
