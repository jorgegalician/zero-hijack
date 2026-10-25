#pragma once

#include <juce_core/juce_core.h>

#include <string>

namespace zh {

// juce::String's const char* and std::string constructors assume ASCII. Everything in this app (sources, plugin
// names, device names, messages) is UTF-8, so text always goes through these.
inline juce::String u8(const char* s) { return juce::String::fromUTF8(s); }
inline juce::String u8(const std::string& s) { return juce::String::fromUTF8(s.c_str(), int(s.size())); }

}  // namespace zh
