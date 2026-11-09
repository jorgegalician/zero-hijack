#include "StateMigration.h"

#include <map>

namespace zh::app {

juce::String appPrefKey(const juce::String& bundleID, const juce::String& name) { return bundleID.isNotEmpty() ? bundleID : name; }

namespace {

juce::String toUID(const MigrationEnv& env, const juce::String& name) {
    if (name.isEmpty() || !env.uidForName) return {};
    return juce::String::fromUTF8(env.uidForName(name.toStdString()).c_str());
}

// From version 0 (no schema key) to 1.
void toSchema1(juce::DynamicObject& o, const MigrationEnv& env) {
    // Before the first-run setup existed, a state file meant a working setup: nothing to ask.
    if (!o.hasProperty("onboarded")) o.setProperty("onboarded", true);

    // Defaults changed to be safe on any Mac (unprocessed copy off, buffer untouched). A state that predates those
    // keys behaved with the old defaults, and keeps doing so.
    if (!o.hasProperty("analyzerEnabled")) o.setProperty("analyzerEnabled", true);
    if (!o.hasProperty("analyzerOut")) o.setProperty("analyzerOut", 4);
    if (!o.hasProperty("bufferFrames")) o.setProperty("bufferFrames", 64);

    // Devices by UID; the names stay for display and for the device that is not plugged in right now.
    const juce::String name = o.getProperty("deviceName").toString();
    if (name.isEmpty() && !o.hasProperty("deviceUID")) o.setProperty("deviceName", "Babyface");   // the old implicit choice
    const juce::String chosen = o.getProperty("deviceName").toString();
    if (!o.hasProperty("deviceUID")) o.setProperty("deviceUID", toUID(env, chosen));
    if (!o.hasProperty("fallbackUID")) {
        o.setProperty("fallbackName", o.getProperty("fallbackDevice"));
        o.setProperty("fallbackUID", toUID(env, o.getProperty("fallbackDevice").toString()));
    }
    o.removeProperty("fallbackDevice");
    if (!o.hasProperty("analyzerDeviceUID")) {
        const juce::String an = o.getProperty("analyzerDevice").toString();
        o.setProperty("analyzerDeviceUID", toUID(env, an));
        o.setProperty("analyzerDeviceName", an);
    }
    o.removeProperty("analyzerDevice");

    if (auto* learnt = o.getProperty("learntSafety").getDynamicObject()) {
        juce::DynamicObject::Ptr byUID = new juce::DynamicObject();
        for (auto& p : learnt->getProperties()) {
            const juce::String uid = toUID(env, p.name.toString());
            if (uid.isNotEmpty()) byUID->setProperty(uid, p.value);   // a device that is not there cannot be matched: dropped
        }
        o.setProperty("learntSafety", juce::var(byUID.get()));
    }

    // Per-app settings by bundle id: one entry per app even if it was stored under two names (a language switch).
    if (auto* arr = o.getProperty("apps").getArray()) {
        juce::Array<juce::var> merged;
        std::map<juce::String, int> at;
        for (auto& a : *arr) {
            const juce::String key = appPrefKey(a["bundleID"].toString(), a["name"].toString());
            if (key.isEmpty()) continue;
            auto it = at.find(key);
            if (it == at.end()) { at[key] = merged.size(); merged.add(a); continue; }
            auto& kept = merged.getReference(it->second);
            if (bool(a["pinned"]) && !bool(kept["pinned"])) kept = a;   // the pinned one carries the user's intent
        }
        o.setProperty("apps", merged);
    }

    // Interface switches saved under the old Essential / Expert presets were not chosen by the user.
    if (auto* u = o.getProperty("ui").getDynamicObject()) {
        if (int(u->getProperty("level")) != 2) {
            for (const char* k : {"latencyBreakdown", "samples", "delta", "lufs", "outsideRows", "appLevel", "driverHealth", "rawCopyInChain",
                                  "crossovers", "formatMaker", "trayFull", "trayMeter", "trayLatency"})
                u->removeProperty(k);
        }
        u->removeProperty("level");
    }
}

// From 1 to 2: devices have roles (one main input, one main output, secondaries of each) and only their strips play.
// Every device a strip used is given a role, so nothing that played before goes quiet.
void toSchema2(juce::DynamicObject& o) {
    const juce::String mainOut = o.getProperty("deviceUID").toString();
    juce::StringArray outs, ins;
    if (auto* arr = o.getProperty("outputs").getArray())
        for (auto& a : *arr)
            if (const auto uid = a["device"].toString(); uid.isNotEmpty() && uid != mainOut) outs.addIfNotAlreadyThere(uid);
    if (auto* arr = o.getProperty("inputs").getArray())
        for (auto& a : *arr)
            if (const auto uid = a["device"].toString(); uid.isNotEmpty()) ins.addIfNotAlreadyThere(uid);
    if (!o.hasProperty("outputDevices")) o.setProperty("outputDevices", juce::var(juce::Array<juce::var>(outs.begin(), outs.size())));
    if (!o.hasProperty("inputDevice")) {
        o.setProperty("inputDevice", ins.isEmpty() ? juce::String() : ins[0]);
        ins.remove(0);
        o.setProperty("inputDevices", juce::var(juce::Array<juce::var>(ins.begin(), ins.size())));
    }
    if (!o.hasProperty("listeningDevice")) o.setProperty("listeningDevice", mainOut);
}

}  // namespace

bool migrateState(juce::DynamicObject& root, const MigrationEnv& env) {
    const int from = root.hasProperty("schema") ? int(root.getProperty("schema")) : 0;
    if (from >= kStateSchema) return false;
    if (from < 1) toSchema1(root, env);
    if (from < 2) toSchema2(root);
    root.setProperty("schema", kStateSchema);
    return true;
}

}  // namespace zh::app
