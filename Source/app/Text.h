#pragma once

#include <juce_core/juce_core.h>

#include <atomic>
#include <string>

#include "common/NumberFormat.h"

namespace zh {

// juce::String's const char* and std::string constructors assume ASCII. Everything in this app (sources, plugin
// names, device names, messages) is UTF-8, so text always goes through these.
inline juce::String u8(const char* s) { return juce::String::fromUTF8(s); }
inline juce::String u8(const std::string& s) { return juce::String::fromUTF8(s.c_str(), int(s.size())); }

// ---- languages
// Every visible string lives in a table per language (Source/app/strings/<code>.inc), looked up by key: tr(<key>).
// A language missing a key falls back to English, then to the key itself. Adding a language is a new .inc file, one line in
// languages() (Strings.cpp) and an entry in the language selector; nothing else changes.
struct Language {
    const char* code;         // "es"
    const char* nativeName;   // "Español", shown in the selector
};
const Language* languages(int& count);   // index 0 is the first language after "like the system"

// The language in use: an index into languages(); set by Core from the user's choice or the system's.
std::atomic<int>& languageIndex();
// Index of the best language for the user's system preferences (English when none matches).
int systemLanguageIndex();

juce::String tr(const char* key);
inline juce::String tr(const std::string& key) { return tr(key.c_str()); }

// ---- numbers
// The decimal separator of the user's region (set once at start-up from the system), whatever language the interface is in.
inline std::string& decimalSeparator() {
    static std::string sep = ".";
    return sep;
}

// A number with the region's decimal separator; negative values get a typographic minus.
inline juce::String num(double v, int decimals) { return u8(formatNumber(v, decimals, decimalSeparator())); }

}  // namespace zh
