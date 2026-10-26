#pragma once

#include <cstddef>
#include <string>

namespace zh {

// Compares two strings in time that depends only on their length, so a secret (the control URL's token) cannot be
// recovered byte by byte from how quickly a wrong guess is refused.
inline bool constantTimeEquals(const std::string& a, const std::string& b) {
    unsigned char diff = a.size() == b.size() ? 0 : 1;
    const size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

}  // namespace zh
