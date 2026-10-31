#include "IntentsBridge.h"

#include "app/Core.h"

namespace zh::app {
Core* gIntentCore = nullptr;
}

using zh::app::gIntentCore;

namespace {
int copyOut(const juce::String& s, char* out, int outSize) {
    if (!out || outSize <= 0) return 0;
    s.copyToUTF8(out, size_t(outSize));
    return 1;
}
}  // namespace

int zh_intent_chain_count(void) { return gIntentCore ? int(gIntentCore->chainInfos().size()) : 0; }

int zh_intent_chain_name(int index, char* out, int outSize) {
    if (!gIntentCore) return 0;
    const auto infos = gIntentCore->chainInfos();
    if (index < 0 || index >= int(infos.size())) return 0;
    return copyOut(infos[size_t(index)].name, out, outSize);
}

int zh_intent_load_chain(const char* name, int delta, char* out, int outSize) {
    if (!gIntentCore) return 0;
    auto& core = *gIntentCore;
    juce::StringArray names;
    for (auto& c : core.chainInfos()) names.add(c.name);
    if (names.isEmpty()) return 0;
    juce::String target = juce::String::fromUTF8(name ? name : "");
    if (delta != 0) {
        int i = names.indexOf(core.currentChain());
        i = delta > 0 ? (i + 1) % names.size() : (i <= 0 ? names.size() - 1 : i - 1);
        target = names[i];
    }
    if (!names.contains(target)) return 0;
    core.loadChain(target);
    return copyOut(target, out, outSize);
}

int zh_intent_bypass(int mode) {
    if (!gIntentCore) return 0;
    auto& core = *gIntentCore;
    const bool bypass = mode == 2 ? !core.bypass() : mode == 1;
    core.setBypass(bypass);
    return bypass ? 1 : 0;
}

int zh_intent_scene_count(void) { return gIntentCore ? gIntentCore->sceneNames().size() : 0; }

int zh_intent_scene_name(int index, char* out, int outSize) {
    if (!gIntentCore) return 0;
    const auto names = gIntentCore->sceneNames();
    if (index < 0 || index >= names.size()) return 0;
    return copyOut(names[index], out, outSize);
}

int zh_intent_load_scene(const char* name, int delta, char* out, int outSize) {
    if (!gIntentCore) return 0;
    auto& core = *gIntentCore;
    const auto names = core.sceneNames();
    if (names.isEmpty()) return 0;
    juce::String target = juce::String::fromUTF8(name ? name : "");
    if (delta != 0) {
        int i = names.indexOf(core.currentScene());
        i = delta > 0 ? (i + 1) % names.size() : (i <= 0 ? names.size() - 1 : i - 1);
        target = names[i];
    }
    if (!names.contains(target) || !core.recallScene(target)) return 0;
    return copyOut(target, out, outSize);
}

int zh_intent_processing(int mode) {
    if (!gIntentCore) return 0;
    auto& core = *gIntentCore;
    const bool processing = mode == 2 ? core.bypass() : mode == 1;
    core.setBypass(!processing);
    return processing ? 1 : 0;
}
