#pragma once
// Isolated listening: solo one stereo component (mono, L, R, side) and/or one frequency band of what goes to the
// monitors. It acts on the main output only, after the plugin chain; meters and the analyser copy are untouched.
// Real-time safe: no allocation after prepare().
#include <algorithm>
#include <cmath>

namespace zh::engine {

enum class MonChannel : int { Stereo = 0, Mono, Left, Right, Side };
enum class MonBand : int { Full = 0, Lows, LowMids, Mids, Highs, VeryHighs };

// Band edges in Hz: Lows < 150 < Low mids < 600 < Mids < 2500 < Highs < 8000 < Very highs.
inline constexpr double kMonitorEdges[4] = {150.0, 600.0, 2500.0, 8000.0};

class Monitor {
public:
    // Not real-time safe; call while the audio thread is not running.
    void prepare(double rate) {
        rate_ = rate;
        setEdges(kMonitorEdges);
        step_ = float(1.0 / (0.005 * rate));   // 5 ms duck when the mode changes
        gain_ = 1.f;
        applied_ = {};
        clearState();
    }

    // Recomputes the four crossover filters; cheap enough to call from the audio thread when a setting changes.
    void setEdges(const double* edgesHz) {
        for (int i = 0; i < 4; ++i) {
            lp_[i] = butterworth(rate_, edgesHz[i], false);
            hp_[i] = butterworth(rate_, edgesHz[i], true);
        }
    }

    // `ch`/`band` are the requested modes (any thread owns them; the caller reads atomics).
    void process(float* l, float* r, int n, MonChannel ch, MonBand band) {
        const Mode want{ch, band};
        for (int i = 0; i < n; ++i) {
            if (!(want == applied_)) {
                gain_ -= step_;
                if (gain_ <= 0.f) {
                    gain_ = 0.f;
                    applied_ = want;
                    clearState();
                }
            } else if (gain_ < 1.f) {
                gain_ = std::min(1.f, gain_ + step_);
            }
            if (applied_.ch == MonChannel::Stereo && applied_.band == MonBand::Full) {
                l[i] *= gain_;
                r[i] *= gain_;
                continue;
            }
            float a = l[i], b = r[i];
            switch (applied_.ch) {
                case MonChannel::Mono: a = b = 0.5f * (a + b); break;
                case MonChannel::Left: b = a; break;
                case MonChannel::Right: a = b; break;
                case MonChannel::Side: a = b = 0.5f * (a - b); break;
                case MonChannel::Stereo: break;
            }
            a = band_(0, a);
            b = band_(1, b);
            l[i] = a * gain_;
            r[i] = b * gain_;
        }
    }

private:
    struct Coef { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct State { double z1 = 0, z2 = 0; };
    struct Mode {
        MonChannel ch = MonChannel::Stereo;
        MonBand band = MonBand::Full;
        bool operator==(const Mode& o) const { return ch == o.ch && band == o.band; }
    };

    static Coef butterworth(double rate, double f0, bool highpass) {
        const double k = std::tan(M_PI * f0 / rate), k2 = k * k, q = 0.70710678118654752;
        const double a0 = 1.0 + k / q + k2;
        const double a1 = 2.0 * (k2 - 1.0) / a0, a2 = (1.0 - k / q + k2) / a0;
        if (highpass) return {1.0 / a0, -2.0 / a0, 1.0 / a0, a1, a2};
        return {k2 / a0, 2.0 * k2 / a0, k2 / a0, a1, a2};
    }
    static double biquad(State& s, const Coef& c, double x) {
        const double y = c.b0 * x + s.z1;
        s.z1 = c.b1 * x - c.a1 * y + s.z2;
        s.z2 = c.b2 * x - c.a2 * y;
        return y;
    }
    // One Linkwitz-Riley 4th-order section = two identical Butterworth sections in series.
    double lr4(int ch, int slot, const Coef& c, double x) {
        x = biquad(st_[ch][slot * 2], c, x);
        return biquad(st_[ch][slot * 2 + 1], c, x);
    }
    // Band-pass built from the edge below (high-pass) and the edge above (low-pass); slots 0..1.
    float band_(int ch, float x) {
        double v = x;
        switch (applied_.band) {
            case MonBand::Full: break;
            case MonBand::Lows: v = lr4(ch, 0, lp_[0], v); break;
            case MonBand::LowMids: v = lr4(ch, 0, hp_[0], v); v = lr4(ch, 1, lp_[1], v); break;
            case MonBand::Mids: v = lr4(ch, 0, hp_[1], v); v = lr4(ch, 1, lp_[2], v); break;
            case MonBand::Highs: v = lr4(ch, 0, hp_[2], v); v = lr4(ch, 1, lp_[3], v); break;
            case MonBand::VeryHighs: v = lr4(ch, 0, hp_[3], v); break;
        }
        return float(v);
    }
    void clearState() {
        for (auto& c : st_)
            for (auto& s : c) s = {};
    }

    Coef lp_[4], hp_[4];
    State st_[2][4]{};
    Mode applied_;
    float gain_ = 1.f, step_ = 0.01f;
    double rate_ = 48000;
};

}  // namespace zh::engine
