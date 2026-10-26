#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

namespace zh::platform {

// Wraps an os_workgroup_t (retained by the caller) in JUCE's AudioWorkgroup, which is what plug-ins are told about.
// Implemented in Objective-C++: JUCE's factory takes the Objective-C view of the type.
juce::AudioWorkgroup workgroupFromHandle(void* osWorkgroup);

}  // namespace zh::platform
