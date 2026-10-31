#pragma once
// Sliding-window loudness per ITU-R BS.1770-4 / EBU R128: K-weighted stereo, no gating. The window is 3 s (LUFS-S) by
// default and can be set from 0.4 s (LUFS-M) to 30 s.
// Real-time safe: no allocation after prepare(), process() is called from the audio thread only.
#include <algorithm>
#include <array>
#include <cmath>

namespace zh::engine {

class ShortTermLoudness {
public:
    static constexpr float kSilence = -200.f;

    // Not real-time safe; call while the audio thread is not running.
    void prepare(double rate) {
        shelf_ = biquad(rate, Kind::HighShelf, 1681.974450955533, 0.7071752369554196, 3.999843853973347);
        highpass_ = biquad(rate, Kind::HighPass, 38.13547087602444, 0.5003270373238773, 0.0);
        blockLen_ = std::max(1, int(std::lround(rate * 0.1)));
        reset();
    }

    void reset() {
        for (auto& s : st_) s = {};
        blockPos_ = 0;
        blockSum_ = 0.0;
        ring_.fill(0.0);
        ringPos_ = 0;
        filled_ = 0;
        lufs_ = kSilence;
    }

    // Window length in 100 ms blocks. Audio thread only; a change starts the window over.
    void setBlocks(int n) {
        n = std::clamp(n, 1, kMaxBlocks);
        if (n == blocks_) return;
        blocks_ = n;
        ring_.fill(0.0);
        ringPos_ = 0;
        filled_ = 0;
    }

    int filled() const { return filled_; }   // blocks measured since the window started, up to its length

    // Returns the current LUFS-S after the block (kSilence while empty or silent).
    float process(const float* l, const float* r, int n) {
        for (int i = 0; i < n; ++i) {
            const double a = filter(0, l[i]), b = filter(1, r[i]);
            blockSum_ += a * a + b * b;
            if (++blockPos_ == blockLen_) {
                ring_[size_t(ringPos_)] = blockSum_ / blockLen_;
                ringPos_ = (ringPos_ + 1) % blocks_;
                filled_ = std::min(filled_ + 1, blocks_);
                blockPos_ = 0;
                blockSum_ = 0.0;
                double sum = 0.0;
                for (int k = 0; k < filled_; ++k) sum += ring_[size_t(k)];
                const double ms = sum / filled_;
                lufs_ = ms > 1e-12 ? float(-0.691 + 10.0 * std::log10(ms)) : kSilence;
            }
        }
        return lufs_;
    }

private:
    static constexpr int kMaxBlocks = 300;   // 300 x 100 ms = 30 s

    enum class Kind { HighShelf, HighPass };
    struct Coef { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct State { double z1 = 0, z2 = 0; };

    // BS.1770 stage filters in the bilinear-transform form that reproduces the standard's 48 kHz coefficients
    // exactly and re-derives them for any other rate.
    static Coef biquad(double rate, Kind kind, double f0, double q, double gainDb) {
        const double k = std::tan(M_PI * f0 / rate), k2 = k * k;
        const double a0 = 1.0 + k / q + k2;
        if (kind == Kind::HighShelf) {
            const double vh = std::pow(10.0, gainDb / 20.0), vb = std::pow(vh, 0.499666774155);
            return {(vh + vb * k / q + k2) / a0, 2.0 * (k2 - vh) / a0, (vh - vb * k / q + k2) / a0,
                    2.0 * (k2 - 1.0) / a0, (1.0 - k / q + k2) / a0};
        }
        return {1.0, -2.0, 1.0, 2.0 * (k2 - 1.0) / a0, (1.0 - k / q + k2) / a0};
    }

    // Transposed direct form II, two stages (shelf then high-pass) per channel.
    double filter(int ch, float x) {
        double v = x;
        v = stage(st_[size_t(ch) * 2], shelf_, v);
        return stage(st_[size_t(ch) * 2 + 1], highpass_, v);
    }
    static double stage(State& s, const Coef& c, double x) {
        const double y = c.b0 * x + s.z1;
        s.z1 = c.b1 * x - c.a1 * y + s.z2;
        s.z2 = c.b2 * x - c.a2 * y;
        return y;
    }

    Coef shelf_, highpass_;
    std::array<State, 4> st_{};
    std::array<double, kMaxBlocks> ring_{};
    int blocks_ = 30, blockLen_ = 4800, blockPos_ = 0, ringPos_ = 0, filled_ = 0;
    double blockSum_ = 0.0;
    float lufs_ = kSilence;
};

}  // namespace zh::engine
