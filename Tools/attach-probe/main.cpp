// Security check of the driver's Mach service: this process is not the Zero Hijack app (it does not satisfy the code
// requirement stored in the driver), so the driver must refuse its attach and leave the real app's audio alone.
//   attach-probe        -> prints the driver's answer; exit 0 when the attach was REFUSED (the expected, secure outcome)
#include <cstdio>

#include "link/DriverLink.h"

int main() {
    zh::link::DriverLink link;
    const zh::Error e = link.attach();
    switch (e.code) {
    case zh::Err::None:
        std::printf("ATTACHED: the driver accepted a process that is not the Zero Hijack app. This is a security hole.\n");
        return 1;
    case zh::Err::DriverRefused: std::printf("refused: the driver does not accept this process (expected)\n"); return 0;
    case zh::Err::DriverBusy: std::printf("busy: another client owns the driver (the real app is attached; owner uid %u)\n", link.ownerUid()); return 2;
    case zh::Err::NoDriver: std::printf("the driver's Mach service is not registered\n"); return 3;
    case zh::Err::DriverNoReply: std::printf("no answer (an older driver?)\n"); return 4;
    default: std::printf("error %d %s\n", int(e.code), e.detail.c_str()); return 5;
    }
}
