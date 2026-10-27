#pragma once

// The maths of the built-in EQ, with no JUCE and no audio in it: the analog prototypes, the two ways of turning them into
// second-order digital sections, the automatic output gain and the Equalizer APO text format. Tested in Tests/Tests.cpp.

#include <algorithm>
#include <cmath>
#include <complex>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

namespace zh::plugins::eq {

inline constexpr int kMaxBands = 24;
inline constexpr int kMaxSectionsPerBand = 4;   // a 48 dB/oct cut is four second-order sections
inline constexpr int kMaxSections = kMaxBands * kMaxSectionsPerBand;
inline constexpr double kMinHz = 10.0, kMaxHz = 20000.0;
inline constexpr double kMaxGainDb = 24.0;
inline constexpr double kMinQ = 0.1, kMaxQ = 18.0;
inline constexpr double kPi = 3.14159265358979323846;
inline constexpr int kSlopes[] = {6, 12, 18, 24, 36, 48};   // dB per octave of a high or low pass

enum class Type { Peak = 0, LowShelf = 1, HighShelf = 2, HighPass = 3, LowPass = 4 };

inline bool isCut(Type t) { return t == Type::HighPass || t == Type::LowPass; }

// Analog: the response of the analog prototype, matched up to Nyquist. Cookbook: the Audio EQ Cookbook's bilinear
// coefficients, which is what Equalizer APO, AutoEQ and oratory1990 assume.
enum class Definition { Analog = 0, Cookbook = 1 };

struct Band {
    Type type = Type::Peak;
    bool on = true;
    double hz = 1000.0, gainDb = 0.0, q = 0.71;   // a high or low pass has no gain; its Q counts only at 12 dB/oct
    int slope = 12;                               // dB per octave of a high or low pass (Butterworth above 12)
    bool operator==(const Band&) const = default;
};

// y = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2)
struct Coeffs {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

inline Band clamped(Band b) {
    b.hz = std::clamp(b.hz, kMinHz, kMaxHz);
    b.gainDb = std::clamp(b.gainDb, -kMaxGainDb, kMaxGainDb);
    b.q = std::clamp(b.q, kMinQ, kMaxQ);
    if (std::find(std::begin(kSlopes), std::end(kSlopes), b.slope) == std::end(kSlopes)) b.slope = 12;
    return b;
}

// A peak or shelf at 0 dB (or any band switched off) changes nothing and costs nothing.
inline bool isActive(const Band& b) { return b.on && (isCut(b.type) || std::abs(b.gainDb) > 1e-6); }

// ---------------------------------------------------------------- analog prototypes
// A high or low pass is a Butterworth cascade: one second-order stage of the band's Q at 12 dB/oct, otherwise stages of
// the Butterworth Qs (plus a first-order one for odd orders). `q` 0 marks the first-order stage.
struct CutStage {
    double q;
};
inline std::vector<CutStage> cutStages(const Band& b) {
    const int order = b.slope / 6;
    if (order == 2) return {{b.q}};
    std::vector<CutStage> out;
    for (int k = 0; k < order / 2; ++k) out.push_back({1.0 / (2.0 * std::sin(kPi * (2 * k + 1) / (2.0 * order)))});
    if (order % 2) out.push_back({0.0});
    return out;
}

// H(s) of one stage, s normalised to the band's frequency.
inline std::complex<double> cutStageAnalog(bool high, double q, double ratio) {
    using C = std::complex<double>;
    const C s(0.0, ratio);
    if (q == 0.0) return high ? s / (s + 1.0) : 1.0 / (s + 1.0);
    const C den = s * s + s / q + 1.0;
    return high ? s * s / den : 1.0 / den;
}

// H(s) with s normalised to the band's frequency, as the Audio EQ Cookbook defines them (shelf Q included).
inline std::complex<double> analog(const Band& b, double hz) {
    using C = std::complex<double>;
    if (isCut(b.type)) {
        C h = 1.0;
        for (auto& st : cutStages(b)) h *= cutStageAnalog(b.type == Type::HighPass, st.q, hz / b.hz);
        return h;
    }
    const double A = std::pow(10.0, b.gainDb / 40.0), r = std::sqrt(A) / b.q;
    const C s(0.0, hz / b.hz), s2 = s * s;
    switch (b.type) {
    case Type::Peak: return (s2 + s * (A / b.q) + 1.0) / (s2 + s / (A * b.q) + 1.0);
    case Type::LowShelf: return A * (s2 + r * s + A) / (A * s2 + r * s + 1.0);
    case Type::HighShelf: return A * (A * s2 + r * s + 1.0) / (s2 + r * s + A);
    default: break;
    }
    return 1.0;
}

// ---------------------------------------------------------------- digital sections
// The Audio EQ Cookbook, bilinear transform.
inline Coeffs cookbook(const Band& b, double fs) {
    const double A = std::pow(10.0, b.gainDb / 40.0);
    const double w0 = 2.0 * kPi * std::min(b.hz, 0.49 * fs) / fs, c = std::cos(w0), alpha = std::sin(w0) / (2.0 * b.q);
    const double t = 2.0 * std::sqrt(A) * alpha;
    double b0, b1, b2, a0, a1, a2;
    switch (b.type) {
    case Type::Peak:
        b0 = 1 + alpha * A; b1 = -2 * c; b2 = 1 - alpha * A;
        a0 = 1 + alpha / A; a1 = -2 * c; a2 = 1 - alpha / A;
        break;
    case Type::LowShelf:
        b0 = A * ((A + 1) - (A - 1) * c + t); b1 = 2 * A * ((A - 1) - (A + 1) * c); b2 = A * ((A + 1) - (A - 1) * c - t);
        a0 = (A + 1) + (A - 1) * c + t; a1 = -2 * ((A - 1) + (A + 1) * c); a2 = (A + 1) + (A - 1) * c - t;
        break;
    case Type::HighShelf:
        b0 = A * ((A + 1) + (A - 1) * c + t); b1 = -2 * A * ((A - 1) + (A + 1) * c); b2 = A * ((A + 1) + (A - 1) * c - t);
        a0 = (A + 1) - (A - 1) * c + t; a1 = 2 * ((A - 1) - (A + 1) * c); a2 = (A + 1) - (A - 1) * c - t;
        break;
    default:   // not used: a high or low pass is built by cutCookbook()
        return {};
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

// One stage of a high or low pass by the cookbook: `q` 0 is the first-order stage (bilinear with the frequency prewarped).
inline Coeffs cutCookbook(bool high, double q, double hz, double fs) {
    const double w0 = 2.0 * kPi * std::min(hz, 0.49 * fs) / fs;
    if (q == 0.0) {
        const double K = std::tan(0.5 * w0), a1 = (K - 1.0) / (K + 1.0);
        return high ? Coeffs{1.0 / (1.0 + K), -1.0 / (1.0 + K), 0.0, a1, 0.0} : Coeffs{K / (1.0 + K), K / (1.0 + K), 0.0, a1, 0.0};
    }
    const double c = std::cos(w0), alpha = std::sin(w0) / (2.0 * q), a0 = 1 + alpha;
    const double k = high ? (1 + c) / 2 : (1 - c) / 2;
    return {k / a0, (high ? -2 * k : 2 * k) / a0, k / a0, -2 * c / a0, (1 - alpha) / a0};
}

// A second-order section whose magnitude equals the analog prototype's at DC, at the band's frequency and at Nyquist
// (after M. Vicanek, "Matched Second Order Digital Filters", 2016). The poles come from the analog ones by impulse
// invariance, so they are stable whatever the settings; the numerator is then fixed by the three magnitudes. This avoids
// the cramping of the bilinear transform near Nyquist. `analogAt(hz)` is the prototype, `wn` and `zeta` its poles.
// Poles of s^2 + 2 zeta wn s + wn^2 mapped to the z plane by impulse invariance.
inline void matchedPoles(double wn, double zeta, double fs, double& a1, double& a2) {
    const double T = 1.0 / fs;
    if (zeta < 1.0) {
        const double e = std::exp(-zeta * wn * T);
        a1 = -2.0 * e * std::cos(wn * T * std::sqrt(1.0 - zeta * zeta));
        a2 = e * e;
    } else {
        const double r = wn * std::sqrt(zeta * zeta - 1.0), p1 = std::exp((-zeta * wn + r) * T), p2 = std::exp((-zeta * wn - r) * T);
        a1 = -(p1 + p2);
        a2 = p1 * p2;
    }
}

template <class F>
inline Coeffs matchSection(F analogAt, double wn, double zeta, double hz, double fs, const Coeffs& fallback) {
    double a1, a2;
    matchedPoles(wn, zeta, fs, a1, a2);
    // |H|^2 = (A0 p0 + A1 p1 + A2 p2) / (B0 p0 + B1 p1 + B2 p2),  p0 = cos^2(w/2), p1 = sin^2(w/2), p2 = 4 p0 p1
    const double B0 = (1 + a1 + a2) * (1 + a1 + a2), B1 = (1 - a1 + a2) * (1 - a1 + a2), B2 = -4.0 * a2;
    const auto sq = [&](double f) { return std::norm(analogAt(f)); };
    const double g0 = sq(0.0), gc = sq(hz), gn = sq(0.5 * fs);
    const double s = std::sin(kPi * hz / fs), p1 = s * s, p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;
    const double A0 = g0 * B0, A1 = gn * B1;
    const double A2 = (B0 * p0 * (gc - g0) + B1 * p1 * (gc - gn) + B2 * p2 * gc) / p2;
    const double W = std::sqrt(A0), V = std::sqrt(A1), S = 0.5 * (W + V);
    // Close to Nyquist, with a sharp or deep band, no section has these three magnitudes: use the cookbook's.
    if (S * S + A2 < 0.0) return fallback;
    const double root = std::sqrt(S * S + A2);
    return {0.5 * (S + root), 0.5 * (W - V), 0.5 * (S - root), a1, a2};
}

// A second-order high pass keeps the double zero at DC of the analog one (the numerator is k (1 - z^-1)^2), so its stop band
// falls at 12 dB/oct all the way down; k makes the gain at the corner exact.
inline Coeffs matchHighPass(double q, double hz, double fs) {
    double a1, a2;
    matchedPoles(2.0 * kPi * hz, 1.0 / (2.0 * q), fs, a1, a2);
    const double B0 = (1 + a1 + a2) * (1 + a1 + a2), B1 = (1 - a1 + a2) * (1 - a1 + a2), B2 = -4.0 * a2;
    const double s = std::sin(kPi * hz / fs), p1 = s * s, p0 = 1.0 - p1, p2 = 4.0 * p0 * p1;
    const double gc = std::norm(cutStageAnalog(true, q, 1.0));
    const double k = std::sqrt(gc * (B0 * p0 + B1 * p1 + B2 * p2) / (16.0 * p1 * p1));
    return {k, -2.0 * k, k, a1, a2};
}

// A peak or shelf as one section.
inline Coeffs matched(const Band& b, double fs) {
    Band band = b;
    band.hz = std::min(b.hz, 0.49 * fs);
    const double A = std::pow(10.0, band.gainDb / 40.0), w0 = 2.0 * kPi * band.hz;
    double wn, zeta = 1.0 / (2.0 * band.q);
    switch (band.type) {
    case Type::Peak: wn = w0; zeta = 1.0 / (2.0 * A * band.q); break;
    case Type::LowShelf: wn = w0 / std::sqrt(A); break;
    default: wn = w0 * std::sqrt(A); break;
    }
    return matchSection([&](double f) { return analog(band, f); }, wn, zeta, band.hz, fs, cookbook(band, fs));
}

inline Coeffs design(const Band& b, double fs, Definition d) { return d == Definition::Cookbook ? cookbook(b, fs) : matched(b, fs); }

// All the sections of a band: one for a peak or shelf, up to four for a cut.
inline std::vector<Coeffs> sections(const Band& band, double fs, Definition d) {
    const Band b = clamped(band);
    if (!isCut(b.type)) return {design(b, fs, d)};
    const bool high = b.type == Type::HighPass;
    const double hz = std::min(b.hz, 0.49 * fs);
    std::vector<Coeffs> out;
    for (auto& st : cutStages(b)) {
        if (d == Definition::Cookbook || st.q == 0.0) out.push_back(cutCookbook(high, st.q, hz, fs));   // first order: bilinear, exact at the corner
        else if (high) out.push_back(matchHighPass(st.q, hz, fs));
        else
            out.push_back(matchSection([&](double f) { return cutStageAnalog(high, st.q, f / hz); }, 2.0 * kPi * hz, 1.0 / (2.0 * st.q), hz, fs,
                                       cutCookbook(high, st.q, hz, fs)));
    }
    return out;
}

inline std::complex<double> digital(const Coeffs& c, double hz, double fs) {
    const std::complex<double> z1 = std::polar(1.0, -2.0 * kPi * hz / fs), z2 = z1 * z1;
    return (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
}

inline double toDb(double mag) { return 20.0 * std::log10(std::max(mag, 1e-12)); }

// ---------------------------------------------------------------- the whole curve
// Response of the cascade of sections, in dB, without the output gain.
inline double curveDb(const std::vector<Coeffs>& sections, double hz, double fs) {
    double db = 0.0;
    for (auto& c : sections) db += toDb(std::abs(digital(c, hz, fs)));
    return db;
}

inline std::vector<Coeffs> sectionsOf(const std::vector<Band>& bands, double fs, Definition d) {
    std::vector<Coeffs> out;
    for (auto& b : bands)
        if (isActive(b))
            for (auto& c : sections(b, fs, d)) out.push_back(c);
    return out;
}

// -(highest point of the curve between 20 Hz and 20 kHz), so the correction never clips; 0 when it only cuts.
inline double autoPreampDb(const std::vector<Band>& bands, double fs, Definition d) {
    const auto all = sectionsOf(bands, fs, d);
    if (all.empty()) return 0.0;
    constexpr int kSteps = 960;   // 1/96 octave
    double peak = 0.0;
    for (int i = 0; i <= kSteps; ++i) {
        const double hz = 20.0 * std::pow(1000.0, double(i) / kSteps);
        if (hz < 0.49 * fs) peak = std::max(peak, curveDb(all, hz, fs));
    }
    return -peak;
}

// ---------------------------------------------------------------- Equalizer APO text
struct Imported {
    bool hasPreamp = false;
    double preampDb = 0.0;
    std::vector<Band> bands;
    int skipped = 0;   // filters of a kind the EQ does not have (notch, band pass, all pass) and those past the last band
};

namespace detail {
inline std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}
inline bool number(std::string t, double& out) {
    for (auto& c : t) if (c == ',') c = '.';
    std::istringstream is(t);
    is.imbue(std::locale::classic());
    return bool(is >> out);
}
}  // namespace detail

// Reads the "Preamp:" and "Filter n:" lines (other lines are ignored). Values are clamped to the EQ's ranges. HP and LP are
// 12 dB/oct, as in Equalizer APO.
inline Imported parseApo(const std::string& text) {
    Imported out;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string t; words >> t;) w.push_back(detail::lower(t));
        if (w.empty()) continue;
        if (w[0] == "preamp:" || w[0] == "preamp") {
            double v;
            if (w.size() > 1 && detail::number(w[1], v)) { out.hasPreamp = true; out.preampDb = v; }
            continue;
        }
        if (w[0].rfind("filter", 0) != 0) continue;
        Band b;
        bool haveType = false, haveFc = false, haveQ = false, other = false;
        double bw = 0.0;
        for (size_t i = 1; i < w.size(); ++i) {
            const std::string& t = w[i];
            double v;
            if (t == "off") b.on = false;
            else if (t == "on") b.on = true;
            else if (t == "pk" || t == "peq") { b.type = Type::Peak; haveType = true; }
            else if (t == "lsc" || t == "ls" || t == "lsq") { b.type = Type::LowShelf; haveType = true; }
            else if (t == "hsc" || t == "hs" || t == "hsq") { b.type = Type::HighShelf; haveType = true; }
            else if (t == "hp" || t == "hpq") { b.type = Type::HighPass; haveType = true; }
            else if (t == "lp" || t == "lpq") { b.type = Type::LowPass; haveType = true; }
            else if (t == "no" || t == "bp" || t == "ap") other = true;
            else if ((t == "fc" || t == "gain" || t == "q") && i + 1 < w.size() && detail::number(w[i + 1], v)) {
                if (t == "fc") { b.hz = v; haveFc = true; }
                else if (t == "gain") b.gainDb = v;
                else { b.q = v; haveQ = true; }
                ++i;
            } else if (t == "bw" && i + 2 < w.size() && w[i + 1] == "oct" && detail::number(w[i + 2], v)) { bw = v; i += 2; }
        }
        if (!haveType) {   // a kind of filter the EQ does not have: notch, band pass, all pass
            out.skipped += other;
            continue;
        }
        if (!haveFc) continue;
        if (!haveQ) {
            // Bandwidth in octaves to Q (analog definition); a filter with neither gets the 12 dB/oct slope.
            b.q = bw > 0.0 ? 1.0 / (2.0 * std::sinh(0.5 * std::log(2.0) * bw)) : std::sqrt(0.5);
        }
        if (isCut(b.type)) b.gainDb = 0.0;
        if (out.bands.size() >= size_t(kMaxBands)) { ++out.skipped; continue; }
        out.bands.push_back(clamped(b));
    }
    return out;
}

// Equalizer APO has only 12 dB/oct cuts: a steeper one is written as its second-order stages, and a first-order stage
// (6 and 18 dB/oct) has no APO line, so it is left out.
inline std::string formatApo(double preampDb, const std::vector<Band>& bands) {
    const auto num = [](double v, int d) {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os.setf(std::ios::fixed);
        os.precision(d);
        os << v;
        return os.str();
    };
    std::string s = "Preamp: " + num(preampDb, 1) + " dB\n";
    int n = 0;
    const auto head = [&](const Band& b, const char* t) {
        return "Filter " + std::to_string(++n) + ": " + (b.on ? "ON " : "OFF ") + t + " Fc " + num(b.hz, b.hz == std::round(b.hz) ? 0 : 2) + " Hz";
    };
    for (auto& b : bands) {
        if (isCut(b.type)) {
            for (auto& st : cutStages(b))
                if (st.q > 0.0) s += head(b, b.type == Type::HighPass ? "HPQ" : "LPQ") + " Q " + num(st.q, 3) + "\n";
            continue;
        }
        s += head(b, b.type == Type::Peak ? "PK" : b.type == Type::LowShelf ? "LSC" : "HSC") + " Gain " + num(b.gainDb, 1) + " dB Q " + num(b.q, 2) + "\n";
    }
    return s;
}

}  // namespace zh::plugins::eq
