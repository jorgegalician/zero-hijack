#pragma once

#include <mach/mach.h>

#include <atomic>
#include <cstdint>

// Memory and message layout shared by the driver (inside coreaudiod) and the app.
// The app owns the block: it allocates it, hands the driver a memory-entry port over the driver's Mach
// service, and both map the same pages. The driver writes audio; the app writes the clock model.
namespace zh::shared {

inline constexpr const char* kServiceName = "com.zerohijack.driver";
inline constexpr uint32_t kMagic = 0x5A485342;          // 'ZHSB'
inline constexpr uint32_t kVersion = 10;
inline constexpr uint32_t kRingFrames = 1u << 15;       // power of two
inline constexpr uint32_t kChannels = 2;
inline constexpr uint32_t kMaxClients = 64;             // per-process gain and level tables
inline constexpr uint32_t kMaxLanes = 8;                // apps with a chain of their own

// Gain the app wants for one process (pid 0 = free entry), and the lane its audio goes to. Written by the app: gain and
// lane first, then pid.
struct AppGain {
    std::atomic<int32_t> pid;
    std::atomic<uint32_t> gainBits;                     // bit pattern of a float, linear
    std::atomic<int32_t> lane;                          // -1: into the mix; 0..kMaxLanes-1: kept out of it, in lanes[lane]
};

// Gain and lane the app wants for every process of one app, by bundle id: a process the app has not seen yet (a browser's
// audio helper starts with its first sound) gets them from its first buffer. A client matches an entry whose id equals its
// own bundle id or is a prefix of it followed by a dot (the app maps helpers to their app the same way). Empty id = free.
inline constexpr uint32_t kBundleIDBytes = 128;
struct BundleGain {
    char bundleID[kBundleIDBytes];                      // NUL-terminated
    uint32_t gainBits;                                  // bit pattern of a float, linear
    int32_t lane;                                       // as AppGain::lane
};

// Peak of one client of the device since the app last took it. Written by the driver, reset by the app.
struct ClientPeak {
    std::atomic<int32_t> pid;
    std::atomic<uint32_t> peakBits;                     // bit pattern of a float, linear, after the gain
};

struct alignas(128) Block {
    // --- written once by the app before the block is handed over
    uint32_t magic;
    uint32_t version;
    uint32_t ringFrames;
    uint32_t channels;

    // --- written by the app: model of the output device's clock (seqlock-protected)
    alignas(128) std::atomic<uint32_t> anchorSeq;       // odd while being written
    std::atomic<uint64_t> anchorSampleBits;             // bit pattern of a double
    std::atomic<uint64_t> anchorHost;                   // mach host ticks at anchorSample
    std::atomic<uint64_t> ticksPerFrameBits;            // bit pattern of a double
    std::atomic<uint64_t> heartbeatHost;                // host ticks of the app's last clock update
    std::atomic<uint32_t> epoch;                        // bumped when the app restarts its time base
    std::atomic<uint32_t> requestedSafety;              // safety offset (frames) the app wants the device to declare
    std::atomic<uint64_t> appPulseHost;                 // host ticks of the app's last "I am alive" (a thread that outlives engine restarts)
    std::atomic<uint32_t> routesVersion;                // bumped whenever the app changes gains[] or bundleGains[] (the driver caches its lookups)
    std::atomic<uint32_t> bundleGainsSeq;               // odd while the app rewrites bundleGains[]
    std::atomic<uint32_t> appPaused;                    // the app stopped its output while nothing played; it starts again on startRequests

    // --- written by the driver
    alignas(128) std::atomic<int64_t> writeEnd;         // first frame index not yet written
    std::atomic<uint32_t> ioRunning;                    // clients are playing into the device
    std::atomic<uint32_t> driverAttached;               // set once the driver has mapped this block
    std::atomic<uint64_t> sampleRateBits;               // device nominal rate, bit pattern of a double
    std::atomic<uint64_t> cyclesWritten;
    std::atomic<uint32_t> lastCycleFrames;              // size of the last WriteMix chunk
    std::atomic<uint32_t> appliedSafety;                // safety offset the device currently declares
    std::atomic<uint64_t> driverPulseHost;              // host ticks of the driver's last look at this block (it stopped: the driver lost us)
    std::atomic<uint32_t> laneMask;                     // lanes with audio in them (bit n = lanes[n]); a lane leaves it, cleared, shortly after its last write
    std::atomic<uint32_t> startRequests;                // bumped (and woken with os_sync_wake_by_address_all) when a client starts IO while the app is paused

    // --- written by the driver: the device's volume control (what the volume keys move)
    alignas(128) std::atomic<uint32_t> volumeScalarBits;  // bit pattern of a float, 0..1 (the slider position)
    std::atomic<uint32_t> volumeGainBits;               // bit pattern of a float, linear gain to apply
    std::atomic<uint32_t> muted;

    // --- per-app volume: the driver scales each client before mixing and measures it
    alignas(128) AppGain gains[kMaxClients];            // written by the app
    BundleGain bundleGains[kMaxClients];                // written by the app under bundleGainsSeq
    alignas(128) ClientPeak peaks[kMaxClients];         // written by the driver

    alignas(128) float ring[kRingFrames * kChannels];   // the mix of every app without a lane

    // --- written by the driver: an app with a chain of its own plays here instead of into the mix, at the same sample
    // numbers as the ring (valid up to writeEnd), so the app can run its chain and add it to the mix.
    alignas(128) float lanes[kMaxLanes][kRingFrames * kChannels];

    // --- written by the app: the processed inputs the device's input stream plays to apps (the virtual mic), at the
    // same sample numbers as the ring; valid in [micWriteEnd - kRingFrames, micWriteEnd).
    alignas(128) std::atomic<int64_t> micWriteEnd;
    alignas(128) float mic[kRingFrames * kChannels];
};

// Attach message: the app sends one complex message with the memory entry and a reply port; size 0 and a null port
// detach. The driver answers on the reply port. The sender is identified by the audit token the kernel appends.
enum class AttachStatus : uint32_t {
    Ok = 0,
    Refused = 1,       // the sender is not the Zero Hijack app (code requirement failed)
    Busy = 2,          // another client owns the driver and is alive
    BadVersion = 3,    // the app's block is a different protocol version
    BadMessage = 4,
};

struct AttachMessage {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t memory;
    uint32_t magic;
    uint32_t size;
    uint32_t appVersion;
};

struct AttachReceive {
    AttachMessage msg;
    mach_msg_audit_trailer_t trailer;
};

struct AttachReply {
    mach_msg_header_t header;
    uint32_t magic;
    uint32_t status;          // AttachStatus
    uint32_t driverVersion;
    uint32_t ownerUid;        // Busy: the user that owns the driver
};

struct AttachReplyReceive {
    AttachReply msg;
    mach_msg_trailer_t trailer;
};

}  // namespace zh::shared
