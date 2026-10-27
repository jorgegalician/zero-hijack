#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace zh::plugins {

// The built-in parametric EQ: peak and shelf bands, zero latency. See docs/EQ-DESIGN.md.
inline constexpr const char* kEqId = "ZeroHijack:Eq";

juce::PluginDescription eqDescription();
std::unique_ptr<juce::AudioPluginInstance> createEq();

}  // namespace zh::plugins
