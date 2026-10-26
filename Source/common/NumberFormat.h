#pragma once

#include <cstdio>
#include <string>

namespace zh {

// A number with `decimals` places, the given decimal separator, and a typographic minus (U+2212) for negatives.
// "-0.0" is shown as "0.0": a value that rounds to zero has no sign.
inline std::string formatNumber(double v, int decimals, const std::string& separator = ".") {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals < 0 ? 0 : decimals, v);
    std::string s = buf;
    bool negative = !s.empty() && s[0] == '-';
    if (negative) {
        bool allZero = true;
        for (char c : s) if (c >= '1' && c <= '9') { allZero = false; break; }
        if (allZero) negative = false;
        s.erase(0, 1);
    }
    if (separator != ".") {
        const auto dot = s.find('.');
        if (dot != std::string::npos) s.replace(dot, 1, separator);
    }
    return negative ? std::string("\xe2\x88\x92") + s : s;
}

}  // namespace zh
