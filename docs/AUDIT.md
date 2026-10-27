# Audit: bugs, vulnerabilities and performance

Date: 2026-10-27. Scope: the whole repository, including the uncommitted working-tree changes (volume sync in `Engine.cpp`, `Core.cpp`, `MasterVolume.h`). I read the app, driver, control server, install and signing scripts, and ran the unit tests (168 checks, 0 failed). A second pass after the HTTP server was removed is in the re-evaluation section below.

Every ranked finding below was confirmed by running something. The label says what:

- **Reproduced**: a program built from the real source file (`HttpServer.cpp` and `HttpParser.cpp` as they were before the removal, and `DriverLink.cpp`) or the real installed driver showed the failure.
- **Reproduced in a harness**: the app itself is too tied to audio hardware to run under a sanitizer, so I copied the exact code path (same types, same call order) into a small program and ran it under ThreadSanitizer or AddressSanitizer. It proves the pattern is unsafe; it does not prove how often the app hits it.
- **Measured**: timed on this Mac with the real code (JUCE 8.0.15 parser, `Platform.mm`).
- **By inspection**: a shell script or a deterministic line of code with no runtime dependence.

The HTTP control server was off by default, so findings 1 to 3, 11 and 12 only affected people who turned it on. Findings are ranked by (likelihood of hitting it) x (damage).

## Summary

| # | Severity | Type | Finding | Confirmed | Status |
|---|----------|------|---------|-----------|--------|
| 1 | ~~High~~ | Vulnerability | Any local process can kill the app through the control port (SIGPIPE) | Reproduced | Resolved |
| 2 | ~~High~~ | Bug | Control-server handler touches message-thread state from the HTTP thread | Reproduced in a harness (TSan) | Resolved |
| 3 | ~~Medium~~ | Vulnerability | One slow client blocks the whole control server | Reproduced | Resolved |
| 4 | Medium | Bug | Old plugin chain is freed after 200 ms even if the audio thread still uses it | Reproduced in a harness (ASan) | Fixed |
| 5 | Medium | Performance | Chain files are parsed in full too often; the Shortcuts chain list takes 1.6 s for 45 MB of chains | Measured | Fixed |
| 6 | Low | Performance | CoreAudio process enumeration blocks the main thread about 10 ms every second | Measured | Fixed |
| 7 | Low | Vulnerability | Driver install checks signature integrity, not who signed | Reproduced | Fixed |
| 8 | Low | Vulnerability | Flooding the driver's Mach service slows the app's attach about 45x | Measured against the installed driver | Fixed in source; reinstall the driver |
| 9 | Low | Vulnerability | Release signing key sits in an empty-password keychain with its password beside it | By inspection | Fixed for new identities; run `--harden` on yours |
| 10 | Low | Bug | Output devices with buffers over 4096 frames lose the tail of every buffer | By inspection | Fixed |
| 11 | ~~Low~~ | Bug | Chain names with "/" cannot be used from HTTP | Reproduced | Resolved |
| 12 | ~~Low~~ | Bug | Saved state is not validated like the setters are (`httpPort`) | Reproduced | Resolved |
| 13 | Info | Hardening | Update manifest `sha256` is unused; CI actions and JUCE are pinned by mutable tags | By inspection | Fixed |

Status: "Resolved" means removing the HTTP server made it moot; "Fixed" means a later change fixed it (each finding ends with a **Done** note saying what was run). Items I could not confirm are in the section after finding 13.

## Re-evaluation after removing the HTTP control server

The localhost HTTP server (`Source/control/`, the token, the port setting and the "Control by URL" switch) is deleted. Shortcuts is now the only remote control. What changed in the list:

- **Five findings are resolved by the removal** (1, 2, 3, 11, 12), including both High findings. They are struck through below with a one-paragraph note each.
- **No High finding remains.** The top of the list is now finding 4 (chain freed under the audio thread) and finding 5 (chain files re-parsed), both Medium.
- **Finding 5 got worse in relevance, not better.** Shortcuts calls the same chain scan, in a way that parses every file n + 1 times on the main thread (1.6 s measured with 8 large chains). Details in the finding.
- **Findings 4, 6, 7, 8, 9, 10 were untouched by the removal** (they are fixed separately, see their Done notes). I re-read the code paths: `publishChain`, `runningAudioApps`, `installDriver`, the driver's attach thread, the signing script and the `kMaxBlock` clamp are all unchanged and reachable without HTTP.
- **Severity of 8 stays Low.** It never depended on the server.
- **New attack surface check.** The two Shortcuts actions run in the app process as the logged-in user. `zh_intent_load_chain` only loads a name that is in the saved-chain list, and `zh_intent_processing` only flips bypass. Anything that can run a shortcut can already do what the user can do, so I found no new vulnerability there.
- **Verification of the removal.** The app builds in Release (`BUILD SUCCEEDED`), both test suites pass (the unit suite without the removed HTTP and constant-time-compare tests, and the language-table check with the 10 unused strings deleted), and `nm -u` on the app's own object files shows no `listen`, `bind`, `accept` or `socket` imports. I did not run the new build: the installed copy of the app is running and holds the single-instance lock.
- **What users lose.** The HTTP routes covered more than the two actions do (per-plugin on/off, monitor modes, buffer size, show or hide the window, chain save, aliases, status). Those are gone, not moved. Stream Deck still works through its Shortcuts action, as the Shortcuts page already says.

---
## 1. ~~High~~ Resolved: any local process could kill the app through the control port (SIGPIPE)

The server is gone, so there is nothing left to send on a broken pipe. Original evidence: a reset connection made `HttpServer::serve()` exit with status 141 (SIGPIPE). After the removal, none of the app's own object files import `listen`, `bind`, `accept` or `socket` (checked with `nm -u`).

## 2. ~~High~~ Resolved: the HTTP handler ran on the wrong thread

The handler is deleted. The only remote entry points now are the two Shortcuts actions, and both are `@MainActor` (`Intents.swift`), so `setActive`, `noteRisk` and `Tray::Panel::titles()` are no longer reached from another thread. Original evidence: 35 ThreadSanitizer race reports in a harness. I changed the "any thread" comments on `setActive`, `toggleActive`, `setAllActive` and `statusJson` in `Core.h` to "message thread", which is now true.

## 3. ~~Medium~~ Resolved: one slow client blocked the control server

The server is deleted. Original evidence: a trickling client delayed a normal request by 5.7 s.

## 4. Medium: a chain can be freed while the audio thread still uses it

**Where:** `Engine::publishChain`, `Engine.cpp:690`. After swapping the pointer, it waits at most 400 x 0.5 ms for the audio thread to leave the old chain, then erases the old chain from `owned_` whether the wait succeeded or not.

**Reproduced in a harness:** I copied `publishChain` and the audio thread's handshake (`Engine.cpp:690-700`, `868-872`, `945`) verbatim, made one "callback" stall for 400 ms inside the chain, and published a new chain after 50 ms. AddressSanitizer reported `heap-use-after-free` when the stalled callback resumed and iterated `chain->slots`. The handshake is correct in the normal case; the timeout is the hole.

**Impact:** needs one audio callback to exceed about 200 ms (a plugin blocking on a license check or page fault, or waking from sleep). Rare, but the result is memory corruption or a crash on the audio thread, and plugin hangs are the situation this app exists to survive. The wait also blocks the message thread for up to 200 ms.

**Fix:** if the wait times out, move the old chain to a `retired_` list and free it on a later call once `inUse_` differs. Never erase it on timeout.

**Done:** `publishChain` waits at most 50 ms (it was 200) and then frees only the chains the audio thread is not in; a chain it is still in stays in `owned_` and is freed by a later publish. Re-ran the AddressSanitizer harness with the new function copied from `Engine.cpp`: the same 400 ms stalled callback now finishes cleanly (`sum 1`, no `heap-use-after-free`), `owned_` holds 2 chains right after the stalled publish and 1 after the next one.

## 5. Medium: saved chains are re-parsed far more often than needed

**Where:** `Core::chainInfos()` (`Core.cpp:680`) reads and parses every `*.json` chain file in full, including the base64 plug-in state, just to get the name and plugin list. Two callers matter now that Shortcuts is the only remote control:

- `Tray::Panel::rebuild()` calls it on every change broadcast, once a second while the tray panel is open, on the message thread.
- `chainNames()` in `Intents.swift` calls `zh_intent_chain_count()` and then `zh_intent_chain_name(i)` for each chain, and each of those calls `chainInfos()`. For n chains that is n + 1 full parses every time the Shortcuts editor asks for the list of chains. The query is `@MainActor`, so it blocks the app's UI thread. (`/status` used to be a third caller; it is gone.)

**Measured:** 8 chain files of 6 plugins each with one 4 MB state per chain (45 MB total), real JUCE 8.0.15 parser: 182 to 196 ms per `chainInfos()` call, about 4 ms per MB. The Shortcuts chain-list pattern, run as written, took **1.6 s** (9 calls). The file sizes are my assumption (convolution and room-correction plugins do save multi-megabyte state, as `Core.cpp` itself notes); with small chains the cost is negligible.

**Fix:** (1) change the bridge so one call returns all names (`zh_intent_chain_names`) instead of count plus one call per index; (2) cache `ChainInfo` per file keyed on modification time and size, or write the name and plugin list into a small `.meta` sidecar in `saveChain`.

**Done:** `Core::chainInfos()` now keeps what it read from each file and parses a file again only when its size or modification date changed (`chainInfoCache_`). Re-run with the same 8 chains (45 MB), using the exact cache code from `Core.cpp` in a harness: the Shortcuts chain-list pattern (9 calls) went from **1596 ms to 180 ms**, which is one parse; the other 8 calls only stat the files. The tray panel's per-second rebuild now costs a directory listing.

## 6. Low: process enumeration blocks the main thread every second

**Where:** `Core::timerCallback` (`Core.cpp:389`) calls `platform::runningAudioApps` and `conflictingApps` every second on the message thread, even when no window is open.

**Measured:** 30 calls of the real `Platform.mm` code on this Mac, with no app playing: median 10.1 ms, worst 99.6 ms (first call). `conflictingApps` takes 0.4 ms. That is a 10 ms main-thread block each second, with spikes.

**Fix:** run the enumeration on a background thread and publish the result under `appsMutex_` (which already exists), or listen for `kAudioHardwarePropertyProcessObjectList` changes instead of polling.

**Done:** the scan runs on a worker thread (`appsScan_`); the message thread starts one when none is running, and picks up the result with `callAsync` (`adoptNameKeyedPrefs`, `pushAppGains`). `conflictingApps` (0.4 ms) stays on the main thread. The worker is joined in `shutdown()` and the destructor. One caveat: `displayName()` reads `NSWorkspace.runningApplications` from the worker when an app is playing; that array is a snapshot, but I did not stress this.

## 7. Low: driver install verifies integrity, not identity

**Where:** `Core::installDriver` (`Core.cpp:1686`) and `Tools/install-driver.sh` copy the driver somewhere root-owned and run `codesign --verify --strict`. The result is installed into `/Library/Audio/Plug-Ins/HAL` and loaded by `coreaudiod`, which runs as root.

**Reproduced:** I copied the driver out of `/Applications/Zero Hijack.app`, re-signed it ad hoc, and ran the install script's exact check: exit code 0. The same bundle checked against the pinned requirement (`codesign --verify --strict -R=...`) failed with "code failed to satisfy specified code requirement(s)". On this Mac `/Applications/Zero Hijack.app` is owned by the user (`jgc:admin`, mode 755), so anything running as the user can swap the driver inside it before the next "Install driver" click.

**Impact:** code execution as root inside `coreaudiod`, but only after the user approves the admin prompt for what they think is the legitimate driver. Bundles installed by the `.pkg` are root-owned, which blocks this; user-owned installs (`Tools/install-app.sh`, drag-and-drop) do not.

**Fix:** verify against the requirement already written into `AppRequirement.txt`, with the identifier changed to `com.zerohijack.driver`. Make `sign.sh` refuse the ad-hoc fallback unless `ZH_ALLOW_ADHOC=1`.

**Done:** `installDriver` now pins the driver to the app's own certificate: `platform::appSigningCertSHA1()` reads the leaf certificate hash of the running app, and the script runs `codesign --verify --strict -R '=identifier "com.zerohijack.driver" and certificate leaf = H"<sha1>"'` on the root-owned copy. Ad-hoc builds (no certificate) get the integrity check only. `Tools/install-driver.sh` does the same from the app's extracted certificate, and refuses an ad-hoc app unless `ZH_ALLOW_ADHOC=1`. `Tools/sign.sh` refuses to sign ad hoc unless `ZH_ALLOW_ADHOC=1`. Checked: the installed driver passes the check, the ad-hoc copy fails it (`test-requirement: code failed to satisfy`), and `install-driver.sh` with a stubbed `sudo` stops on the ad-hoc driver with "refusing to install it" and reaches `sudo` for the real one. The C++ path was compiled but not run, since running it needs the admin prompt.

## 8. Low: flooding the driver's Mach service slows attaches

**Where:** `ZeroHijackDriver.cpp`, `attachThread`. The service accepts messages from every local process and runs the code-signature check on one thread.

**Measured against the installed driver:** a non-app process gets refused in 0.47 ms median (60 attaches, all refused). With 8 threads attaching in a loop (6134 attempts in about 2 s), a probe attach took 20.9 ms median and 69 ms worst, about 45 times slower, and still succeeded 20 out of 20 times. The app's attach timeout is 2.5 s, so this flood from one process does not deny service. A cheaper-to-send flood might get closer, but I did not find a way to reach the timeout.

**Impact:** added latency on attach and some CPU in `coreaudiod`, plus one `os_log_error` line per refusal. The authentication itself holds. I downgraded this from my first estimate after measuring.

**Fix:** remember refused pids for a few seconds and skip the signature check for them; require a send-once reply right; rate-limit the log line.

**Done in `ZeroHijackDriver.cpp`:** a message whose reply right is not send-once is refused without the signature check (the app always sends send-once; verified the received bits are `0x12` for send-once and `0x11` for a plain send right), and a sender refused once is remembered for 5 seconds by pid and pid version, so repeat messages cost a table lookup and no log line. Measured with the driver's real attach thread (the driver source included into a test program, the app's real code requirement loaded, a non-app flooding it from 8 threads): the old code handled 9,800 flood messages in the test window, the new code 265,914, about 27 times the throughput, and probe latency stays at 0.04 ms. In this harness the old probe latency did not degrade, unlike the 45x I measured against the installed driver, so the throughput figure is the reliable one. **The installed driver is still the old build.** Use Settings > Advanced > Install driver (it asks for the admin password) to get this fix; `kVersion` did not change, so the app will not prompt for it.

## 9. Low: the release signing identity is weakly protected

**Where:** `Tools/make-signing-identity.sh`. The keychain has an empty password and never locks (`create-keychain -p ""`, `set-keychain-settings`). `identity.p12` and its password are saved side by side in `~/.zerohijack-signing/` (file mode 600, directory 700).

**Impact:** this certificate is the driver's root of trust. Anyone who gets the key (a Time Machine copy, a synced folder, malware running as the user) can sign an app the driver accepts, and that app would receive all system audio without the system-audio prompt, which is what `senderIsTheApp` exists to stop. Not run: I did not create the keychain on this machine.

**Fix:** use a random keychain password stored in the login keychain, keep the `.p12` password in a password manager rather than beside the file, and exclude `~/.zerohijack-signing` from backups. A Developer ID certificate would remove the problem.

**Done:** `Tools/make-signing-identity.sh` now gives the keychain and the `.p12` random passwords, stores both in the login keychain (items "Zero Hijack signing keychain" and "Zero Hijack signing p12") and no longer writes `identity.p12.password`; the keychain relocks after an hour. `Tools/sign.sh` reads the keychain password from the login keychain (and falls back to empty for older identities). New `--harden` mode converts an existing identity. Tested in scratch directories with throwaway keychains, all deleted afterwards: a new identity rejects an empty password and accepts the stored one with no password file on disk; an old-format identity accepts empty before `--harden`, rejects it after, and the password file is gone. **Your real identity in `~/.zerohijack-signing` is unchanged** (it still has the empty password and the password file). Run `sh Tools/make-signing-identity.sh --harden` once to convert it; I did not run it on your key.

## 10. Low: buffers over 4096 frames are truncated

**Where:** `Engine::process`, `Engine.cpp:799`: `if (frames > kMaxBlock) frames = kMaxBlock;`. The output buffer was already zeroed, so the rest of that buffer is silence every cycle.

**By inspection:** `kMaxBlock` is 4096 (`Engine.h:78`), `mainL_`/`mainR_` are sized to it, and `writePair` writes only `frames` frames.

**Impact:** the UI limits the buffer to 2048 (`Core.cpp:1948`), so this only appears when macOS or another app sets a larger buffer on the interface. Then half or more of the audio drops with no error shown.

**Fix:** refuse to start (and say why) when the device buffer exceeds `kMaxBlock`, or process in `kMaxBlock` slices.

**Done:** `Engine::start` now asks the device to use `kMaxBlock` when its buffer is larger, and if it still does not fit it stops with the new error `BufferTooLarge` ("The output's buffer is too large for Zero Hijack (N frames, the limit is 4096). Lower it in the interface's own settings."), in English and Spanish, instead of dropping the tail of every buffer. Compiled and the language check passes; not run against a device with such a buffer.

## 11. ~~Low~~ Resolved: chain names with "/" were unreachable over HTTP

The URL router is deleted. Shortcuts passes the chain name as a value, and `zh_intent_load_chain` matches it against the saved names with no path splitting.

## 12. ~~Low~~ Resolved: saved state skipped the setters' validation (`httpPort`)

`httpPort`, `httpEnabled` and `token` are no longer read or written. Old `state.json` files still contain them, but `saveState()` builds a fresh object, so they disappear on the next save, and `loadState()` ignores unknown keys.

## 13. Info: hardening items

- `Core.cpp:1751` parses `sha256` from the update manifest and nothing uses it. Today the app only opens the `https://` URL in the browser (checked at `Core.cpp:1753`), so the manifest host is the only thing to trust. If an in-app download is ever added, verify the hash and the package signature first.
- `.github/workflows/ci.yml` uses `actions/checkout@v4`, and `CMakeLists.txt:103` fetches JUCE by tag `8.0.15`. Tags can move. Pin both to commit SHAs.

---

**Done:** the unused `sha256` field is gone from `UpdateInfo` and the parser (the manifest still carries it for people checking a download by hand); `ci.yml` pins `actions/checkout` to commit `11d5960`, and `CMakeLists.txt` pins JUCE to commit `91ad83a` (8.0.15), which is also the commit of the local `ThirdParty/JUCE`. Checked that CMake's `FetchContent` with `GIT_SHALLOW TRUE` accepts a commit SHA. The CI workflow itself has not been run.

## Not confirmed items, now closed as far as this machine allows

- **HAL calls in `syncVolume` every 250 ms.** Measured the same read `Engine::deviceLevel()` makes, 300 times per device: MacBook Pro Speakers median 0.105 ms (max 0.14), Babyface Pro 0.464 ms (max 0.56), Zero Hijack 0.134 ms (max 0.24), AirPods Pro 3 0.285 ms (p99 2.6 ms, max 3.4 ms). Four reads a second is under 0.2% of the main thread, with a worst case of a few milliseconds on Bluetooth. No change needed.
- **Level jump when hardware volume turns on.** Levels on this Mac right now: AirPods 0.50, MacBook Speakers 0.00, Babyface 0.33, Zero Hijack's control 0.50. So device and slider values do differ in practice. In the code, "the device wins" on first look. I added a guard: if the device is louder than the slider, the device is first brought down to the slider (`drv < dv`), so handing the volume over can never make the output louder. A quieter device is left alone (speakers at 0.00 stay silent, as before). Built and the tests pass, but **not run on a device**: switching the mode on at a low system volume with headphones is still the check to do.

## Checked and found fine

- Attach authentication uses the kernel audit token and a pinned certificate hash; the real driver refused all 60 probe attaches. A non-owner cannot detach the owner.
- The driver validates the clock values the app writes into shared memory (finite, within 10% of nominal rate, anchor within bounds) and bounds the gain to 0..8.
- `installDriver`'s shell quoting and AppleScript escaping are correct, and verification happens on the root-owned copy, so there is no check-then-use gap.
- Chain file names are sanitized (`createLegalFileName` plus a hash), so saving a chain by name cannot write outside the chains folder.
- Plugin scan uses the per-user temporary directory, and scan children are isolated.
- Shortcuts intents run on the main actor.
- `TapCapture` is only used by the `capture-proto` tool, not by the app.

## What is left for you

1. Reinstall the driver (Settings > Advanced > Install driver) to get finding 8's fix. Finding 7's check then applies the next time you install.
2. Run `sh Tools/make-signing-identity.sh --harden` once to give your real signing keychain random passwords (finding 9).
3. Try the hardware-volume mode on headphones at a low system volume (the level guard above).
4. Let CI run once on a pull request to confirm the pinned checkout and JUCE commits (finding 13).
