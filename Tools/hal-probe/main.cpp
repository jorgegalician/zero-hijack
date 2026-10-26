// Prints how the system sees the output right now: the default output, whether Zero Hijack's device is listed and hidden.
//   hal-probe
#include <CoreAudio/CoreAudio.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static std::string str(AudioObjectID o, AudioObjectPropertySelector s) {
    AudioObjectPropertyAddress a{s, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    CFStringRef cf = nullptr;
    UInt32 size = sizeof cf;
    if (AudioObjectGetPropertyData(o, &a, 0, nullptr, &size, &cf) != noErr || !cf) return "?";
    char buf[256] = {};
    CFStringGetCString(cf, buf, sizeof buf, kCFStringEncodingUTF8);
    CFRelease(cf);
    return buf;
}

// hal-probe --set-default <uid>: makes that output the system's default (a stand-in for choosing it in Control Center).
// hal-probe --rate <uid> <hz>: asks that device to run at a sample rate.
static AudioObjectID byUID(const char* u) {
    CFStringRef uid = CFStringCreateWithCString(nullptr, u, kCFStringEncodingUTF8);
    AudioObjectPropertyAddress tr{kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectID id = 0;
    UInt32 size = sizeof id;
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &tr, sizeof uid, &uid, &size, &id);
    CFRelease(uid);
    return id;
}

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--set-default") {
        AudioObjectID id = byUID(argv[2]);
        if (!id) { std::printf("no such device\n"); return 1; }
        for (auto sel : {kAudioHardwarePropertyDefaultOutputDevice, kAudioHardwarePropertyDefaultSystemOutputDevice}) {
            AudioObjectPropertyAddress a{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
            AudioObjectSetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, sizeof id, &id);
        }
        return 0;
    }
    if (argc >= 4 && std::string(argv[1]) == "--rate") {
        AudioObjectID id = byUID(argv[2]);
        Float64 hz = std::atof(argv[3]);
        AudioObjectPropertyAddress a{kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        std::printf("set rate: %d\n", int(AudioObjectSetPropertyData(id, &a, 0, nullptr, sizeof hz, &hz)));
        return 0;
    }
    AudioObjectPropertyAddress def{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectID d = 0;
    UInt32 size = sizeof d;
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &def, 0, nullptr, &size, &d);
    std::printf("default output: %s [%s]\n", str(d, kAudioObjectPropertyName).c_str(), str(d, kAudioDevicePropertyDeviceUID).c_str());

    AudioObjectPropertyAddress all{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &all, 0, nullptr, &size);
    std::vector<AudioObjectID> ids(size / sizeof(AudioObjectID));
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &all, 0, nullptr, &size, ids.data());
    bool listed = false;
    for (auto id : ids) listed = listed || str(id, kAudioDevicePropertyDeviceUID) == "com.zerohijack.device";
    std::printf("zero hijack listed in the device list: %s\n", listed ? "yes" : "no");

    CFStringRef uid = CFSTR("com.zerohijack.device");
    AudioObjectPropertyAddress tr{kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    AudioObjectID zh = 0;
    size = sizeof zh;
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &tr, sizeof uid, &uid, &size, &zh);
    if (zh && zh != kAudioObjectUnknown) {
        UInt32 hidden = 0;
        size = sizeof hidden;
        AudioObjectPropertyAddress h{kAudioDevicePropertyIsHidden, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectGetPropertyData(zh, &h, 0, nullptr, &size, &hidden);
        std::printf("zero hijack by UID: object %u, hidden=%u\n", (unsigned) zh, hidden);
    } else {
        std::printf("zero hijack by UID: not found\n");
    }
    return 0;
}
