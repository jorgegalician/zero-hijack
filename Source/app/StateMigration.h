#pragma once

#include <juce_core/juce_core.h>

#include <functional>
#include <string>

namespace zh::app {

// state.json carries a schema number; every change to its shape is a step of migrateState(), so loading never has to
// guess which version wrote the file.
inline constexpr int kStateSchema = 2;

struct MigrationEnv {
    // The UID of the output device with this name on this Mac right now ("" when there is none).
    std::function<std::string(const std::string&)> uidForName;
};

// Brings a state written by any older version up to kStateSchema, in place. Returns true when it changed anything.
// A state with no schema key is version 0: everything written before the schema existed.
bool migrateState(juce::DynamicObject& root, const MigrationEnv& env);

// Key under which the settings of an app are stored: the bundle id, or the name for a process that has none.
juce::String appPrefKey(const juce::String& bundleID, const juce::String& name);

}  // namespace zh::app
