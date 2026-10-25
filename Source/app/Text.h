#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <string>

namespace zh {

// juce::String's const char* and std::string constructors assume ASCII. Everything in this app (sources, plugin
// names, device names, messages) is UTF-8, so text always goes through these.
inline juce::String u8(const char* s) { return juce::String::fromUTF8(s); }
inline juce::String u8(const std::string& s) { return juce::String::fromUTF8(s.c_str(), int(s.size())); }

// Interface language. Every visible string is written in both languages where it is used: tr("Guardar", "Save").
inline std::atomic<bool>& englishUI() {
    static std::atomic<bool> en{false};
    return en;
}
inline juce::String tr(const char* es, const char* en) { return u8(englishUI().load() ? en : es); }

// A number with the language's decimal separator; negative values get a typographic minus.
inline juce::String num(double v, int decimals) {
    auto s = juce::String(v, decimals);
    if (!englishUI().load()) s = s.replace(".", ",");
    return s.replace("-", juce::String::fromUTF8("\xe2\x88\x92"));
}

}  // namespace zh
