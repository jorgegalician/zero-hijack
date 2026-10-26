#pragma once

#include <juce_core/juce_core.h>

namespace zh::app {

// File name of a saved chain: a legal version of its name (so it is readable in Finder) plus a hash of the exact name,
// so two names that clean up to the same text ("a/b" and "a:b") still get different files.
inline juce::String chainFileName(const juce::String& rawName) {
    const auto name = rawName.trim();
    auto legal = juce::File::createLegalFileName(name);
    if (legal.isEmpty()) legal = "chain";
    return legal + "-" + juce::String::toHexString(name.hashCode()) + ".json";
}

}  // namespace zh::app
