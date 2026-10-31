# Performance audit: how much of the Mac Zero Hijack takes

Date: 2026-10-27. Scope: the app, the driver inside `coreaudiod`, and the link between them. The goal is the smallest
footprint on the user's computer: CPU, wakeups, memory, energy, audio-thread time and disk writes.

## How I measured

- **The running app** (`/Applications/Zero Hijack.app`, pid 7819, 31 minutes up). Output: AirPods Pro 3 at 48 kHz.
  The device reported a 512-frame buffer; the state asks for 32, which Bluetooth ignores. The monitor chain was empty and
  the main window was open.
- `top`: the app used 15 to 23 % CPU and about 89 idle wakeups/s. `coreaudiod` used 8.5 % CPU.
- `footprint`: 253 MB total. 122 MB of that is IOAccelerator and 64 MB is IOSurface, which together are window backing
  stores. Only about 30 MB is malloc.
- `sample` for 5 s on the main thread: `GeneralPage::sync()` (Settings) took 253 ms. Of that, 140 ms went to
  `platform::launchAtLogin()` waiting on an XPC call to `smd`. Painting took about 490 ms and JUCE timers about 220 ms.
- A device probe: the Zero Hijack device and the AirPods are both "running somewhere". Some client holds the stream
  open, and the engine keeps the AirPods streaming.
- A benchmark of the real `Loudness.h` and `Monitor.h` with copies of the engine's loops, per 512-frame cycle on this
  Mac: reading the 8 lanes (all empty) plus their peaks takes 6.2 µs, the two loudness meters take 5.9 µs, eight peak
  scans take 2.2 µs and the monitor (off) takes 0.5 µs.

I could not measure the app with the window hidden without touching your session. The idle costs below come from the
code and from the parts of the profile that don't depend on the window.

## Ranked list

| # | Impact | Area | Finding | Main win |
|---|--------|------|---------|----------|
| 1 | High | Energy | The output device streams 24/7, even when nothing plays | Bluetooth link, audio hardware and `coreaudiod` can idle |
| 2 | High | CPU, main thread | Hidden windows keep refreshing, repainting and calling `smd` every second | 5 to 10 % of the main thread while hidden |
| 3 | High | Memory | 186 MB of window backing stores are kept while the windows are closed | footprint ~250 MB → est. 60–80 MB |
| 4 | Medium-high | CPU, wakeups | Polling where CoreAudio can notify: an app scan thread every second, volume 4×/s | ~1 % of a core, 5 wakeups/s |
| 5 | Medium-high (with real chains) | CPU | Plug-ins keep processing digital silence | the whole chain's CPU while apps hold a silent stream |
| 6 | Medium | Energy, wakeups | A fixed small buffer (32) is held for the app's whole life | 16× fewer callbacks at 512 |
| 7 | Medium | Energy, WindowServer | The menu-bar meter redraws a new NSImage up to 20×/s, and its timer never stops | menu-bar redraws and 20 wakeups/s |
| 8 | Low-medium | Audio thread | Fixed per-cycle work: 8 empty lanes, meters nobody looks at, duplicate peak scans | ~15 µs per cycle → ~2 µs |
| 9 | Low-medium | `coreaudiod` | Driver: a 4 Hz thread that never sleeps, a memset of 8 lanes per cycle, a mutex on the IO thread | wakeups even when the app is not running |
| 10 | Low | Disk | The crash marker gets a new modification date every second | 86,400 metadata writes a day |
| 11 | Low | Misc | Pulse thread, latency polling, tray rebuilds, the 800 KB plug-in list | small |

---

## 1. The output device streams all the time, even when nothing plays

**Where:** `Engine::start()` opens an IOProc on the output and keeps it running for as long as the app lives.
`Engine::process()` runs on every cycle, whether or not the driver has had a client since boot.

**Cost:** one IOProc callback per buffer: about 94/s at 512 frames, or 1,500/s at the 32 frames in your settings on a
wired interface. The bigger cost is outside the app. A running IOProc keeps the device out of its power-saving state.
For AirPods, it keeps the Bluetooth audio link streaming, which drains both the Mac and the earbuds. `coreaudiod` was at
8.5 % CPU in the measurement, with the Zero Hijack device and the AirPods both "running somewhere".

**Fix, in two steps:**

1. **Stop when no app is playing into Zero Hijack.** Add a HAL listener on the driver device's
   `kAudioDevicePropertyDeviceIsRunningSomewhere`. That is a notification, not polling. When it drops to 0 and the
   chain's tails have rung out, stop the IOProc with `AudioDeviceStop`, but keep the IOProc ID and the shared block.
   Start it again when the property goes back to 1. Nothing is lost, because no client is playing.
   `b->ioRunning` already marks this point inside the driver.
2. **Optional "deep idle" (a setting, off by default).** Browsers and some apps keep a stream open in silence, so
   step 1 never fires for them. After N seconds of digital silence in the ring, stop the device. A resume costs the
   first 100 to 300 ms (more on Bluetooth), which is why it has to be the user's choice. The driver can raise a flag in
   the block and ring a semaphore when non-silent audio arrives, so the app wakes without polling.

**Watch out for:** the watchdog in `Core::timerCallback` restarts an engine whose `cycles` stopped. It has to know
about the idle state. The safety tuner must skip idle periods, and the clock model needs a new epoch on resume.
`start()` already handles that through `bumpEpoch()`.

## 2. Hidden windows keep working

**Where:** `Core::timerCallback()` ends with `changed()`, so every second a change broadcast reaches every listener:

- `MainComponent::changeListenerCallback` → `refresh()`. It updates the header and every section, then calls
  `resized()` and a full `repaint()`. There is no `isShowing()` check.
- `SettingsContent::changeListenerCallback` → `pages[current]->sync()` + `resized()` + `repaint()`, again with no
  visibility check. The window is created on first use (`MainView.cpp:2163`) and never destroyed. After the first time
  Settings opens, `GeneralPage::sync()` calls `platform::launchAtLogin()` every second, forever. That is a synchronous
  XPC round trip to `smd`, and the profile shows 140 ms per 5 s, about 28 ms per call. The Audio page enumerates
  devices in its `sync()`.
- `Tray::Panel::changeListenerCallback` returns early when hidden. That one is fine.

There are also timers, and JUCE keeps them firing whether or not the component shows. `SignalSection` (30 Hz),
`Levels` (30 Hz), `Tray::Panel` (30 Hz), `MasterVolume` ×2 (15 Hz) and the tray icon (20 Hz) all run all the time.
Most return at once with `if (!isShowing()) return;`, but each one still wakes the JUCE timer thread and posts a message
to the main thread.

**Fix:**

- Start and stop each timer in `visibilityChanged()`, or in the window's `onVisible`, which already exists
  (`window->onVisible`).
- Gate `refresh()` and `SettingsContent::sync()` on visibility, and run one full refresh when the window shows.
- Cache `launchAtLogin()`. Read it when Settings opens and after the user flips it, never on a timer.
- `Core::changed()` once a second is a blunt tool. Send it only when something the UI shows has changed. The timer
  already knows which state it touched.
- In `refresh()`, call `repaint()` on the areas that changed instead of the whole window. The `Levels` timer should
  repaint only when a quantised meter value moved.

## 3. 186 MB of backing stores for closed windows

**Where:** `MainWindow`, `SettingsWindow` and the tray panel are hidden, not destroyed. On Apple Silicon, each
layer-backed window keeps Retina-size IOSurfaces and Metal resources. `footprint` attributes 122 MB to IOAccelerator
and 64 MB to IOSurface, against about 30 MB of malloc.

**Fix:** when a window closes, drop its peer and content. Either `removeFromDesktop()` and re-add it on show, or reset
the `unique_ptr` and rebuild it. The main window is cheap to rebuild because all its state lives in `Core`. Do the same
for the Settings window, plug-in browser, latency card and tray panel. Plug-in editors are already closed with their
windows. My estimate for the steady footprint in the menu bar is 60 to 80 MB; measure it after the change.

## 4. Polling where CoreAudio can notify

**Where:** `Core::timerCallback()`:

- Every second it **spawns a new `std::thread`** that walks every CoreAudio process (`platform::runningAudioApps`).
  The earlier audit measured about 10 ms per scan, with spikes to 100 ms. That is roughly 1 % of a core, all the time,
  plus a thread creation every second.
- `conflictingApps()` (0.4 ms) runs on the main thread every second.
- `engine_.syncVolume()` runs 4×/s. It does HAL reads of 0.1 to 0.5 ms each, up to 3.4 ms on Bluetooth.

**Fix:**

- Listen to `kAudioHardwarePropertyProcessObjectList` on the system object, plus `kAudioProcessPropertyIsRunningOutput`
  on each process object. Rescan only the processes that changed, on one long-lived worker, or none at all.
- Listen to the volume property you sync (`'vmvc'`, or the channel's `kAudioLevelControlPropertyScalarValue`) on the
  device, and to the driver's volume control. Then `syncVolume` runs on change, not 4×/s.
- `NSWorkspaceDidLaunchApplicationNotification` and `DidTerminateApplicationNotification` cover `conflictingApps()`.
- Keep a slow safety poll, every 10 to 30 s, in case a listener is missed.

## 5. Plug-ins process digital silence

**Where:** `Engine::runSlots()` calls `processBlock` on every active slot every cycle. Lanes even run "also while
silent: tails ring out", with no end.

**Cost:** zero with today's empty chain, and the largest item for a heavy chain. A convolution room correction, or two
Pro-Q 4 instances in linear phase, cost several percent of a core each. They keep that cost while a browser holds a
silent stream open, which is most of the day for many people.

**Fix:** a silence gate per slot. When the slot's input has been exactly 0 for longer than
`plugin->getTailLengthSeconds()` (capped, e.g. 2 s when the plug-in reports infinity) **and** its output has been below
-120 dBFS for some blocks, skip `processBlock` and output zeros. On the first non-zero input block, process again. A
plug-in that is told nothing for a while loses no state, because its filters held zeros anyway. Some plug-ins add noise
or dither by design, so a per-slot "never sleep" override is worth having. The peak scans the engine already does tell
you whether a block is silent.

## 6. A small buffer held all the time

**Where:** `Engine::start()` sets `kAudioDevicePropertyBufferFrameSize` to `config.bufferFrames` (32 in your state) and
holds it "for as long as this process lives".

**Cost:** at 48 kHz, 32 frames is 1,500 callbacks/s against 94 at 512. That is 16× the wakeups in the app,
`coreaudiod` and the driver. Each cycle has a fixed cost too: plug-in call overhead, meters and the ring reads. Holding
the device at 32 frames also raises the interface's own interrupt rate. Low latency matters while you play an
instrument through a DAW. It does not matter while Spotify plays.

**Fix:**

- Never ask a Bluetooth or AirPlay device for a small buffer. It is ignored (the AirPods reported 512), and asking
  costs a reconfiguration.
- Offer an "adaptive" choice. Use the small buffer only while an app the user marked latency-sensitive is playing
  (Live, REAPER and the other pinned DAWs are the obvious defaults). Otherwise use the device default or 512. Switch
  only at silence, because a buffer change causes a dropout.
- Show in Settings what each buffer size costs (callbacks per second).

## 7. The menu-bar meter

**Where:** `Tray::Tray` starts `iconTimer` at 50 ms (20 Hz), and nothing stops it. `animateIcon()` swaps 2 atomics
even when `trayMeter` is off. When the quantised level changes, `StatusItem::setLevels()` calls `makeIcon()`, which
builds a new `NSImage` with a drawing block and looks up and configures the SF Symbol again
(`imageWithSystemSymbolName` + `imageWithSymbolConfiguration`). While music plays, the level changes nearly every tick,
so the menu bar redraws at up to 20 fps.

**Fix:**

- Cache the configured symbol image in `Impl` when the device changes.
- Draw the two bars as `CALayer`s inside the status button, or pick from a pre-rendered table of 12×12 images. Then a
  change only updates a layer frame or swaps a cached image.
- Use 10 to 12 Hz. The bars have 12 steps, so 20 Hz adds no information.
- Stop the timer when `trayMeter` is off, or when the output has been silent for a second. Restart it from the engine's
  signal flag (`health.signalCycles` advancing) or from the 1 Hz title timer.

## 8. Fixed work on the audio thread

**Where:** `Engine::process()` and `runSlots()`. Per 512-frame cycle, measured with the real headers:

- `readRing` on **all 8 lanes**, each followed by two `peakOf` scans: **6.2 µs, all spent on lanes nobody uses**. The
  per-sample bounds check in `readRing` also blocks vectorisation.
- The input and output loudness meters run on every cycle, even when no LUFS display is visible: **5.9 µs**. Both are
  double-precision biquad cascades.
- Duplicate peak scans. `iconL`/`iconR` scan `mainL_`/`mainR_` right after `outL`/`outR` scanned the same buffers.
  `runSlots` scans the input and output of every slot (2 × 2 scans per slot per cycle).

Together that is about 15 µs per 10.7 ms cycle, or 0.14 % of a core. The number is small, but it sits on the real-time
thread, so it counts against the deadline at small buffers.

**Fix:**

- Have the driver keep a `laneMask` (an atomic bitmask of the lanes written in the last cycle) and read only those lanes.
  Lanes with a chain stay in the mask while their tails ring out.
- Split `readRing` into at most two contiguous spans with the bounds check hoisted, then deinterleave with
  `vDSP_ctoz` or a strided `vDSP_mmov`.
- Run the loudness meters only while a LUFS display is showing or a match is running. Add a "UI wants loudness" atomic,
  set by the visible views.
- Compute the output peak once and feed `outL`, `iconL` and `panelOut` from it. Use `vDSP_maxmgv` for peaks.
- With `bypass` on, skip the per-slot meters along with the plug-ins.

## 9. The driver inside `coreaudiod`

**Where:** `Source/driver/ZeroHijackDriver.cpp`.

- `watchThread` wakes every 250 ms **forever**, as long as the driver is installed. That includes when the app is not
  running. Fix: when no block is attached, block on a semaphore that the attach path signals. Once the device is
  hidden, there is nothing to watch.
- `clearIdleLanes` memsets all 8 lanes on every `WriteMix`, even when no app has a lane. Fix: track which lanes were
  ever assigned, from `gains[].lane`, and clear only those. This also stops the driver dirtying 2 MB of shared pages.
- `GetZeroTimeStamp` takes `gMutex` on the IO thread. `SetPropertyData` and the configuration paths take the same
  mutex, so a property write can delay an IO cycle (priority inversion). Fix: keep the free-run state in atomics, and
  keep the slaved path lock-free. It already reads the clock model with a seqlock.
- `processClient` scans 64 client slots and then 64 gain entries for every client on every cycle. Fix: cache the gain
  index per client, and invalidate it when the app bumps a "routes version" counter.

## 10. The crash marker is written every second

**Where:** `Core::timerCallback()`:
`markerFile().setLastModificationTime(juce::Time::getCurrentTime())`. That is one metadata write to APFS every second,
86,400 a day, and it keeps the disk path from idling.

**Fix:** write it once a minute, which is enough for "crash time reference". Even better, write it at start and read
the crash time from `last-crash.txt` or the system crash report.

## 11. Small items

- `DriverLink` pulse thread: 4 wakeups/s. 1 Hz would do if the driver's `kAppStaleSeconds` allows it.
- Plug-in latency is polled every second for every slot. It could be read when a plug-in calls
  `audioProcessorChanged` with `latencyChanged`.
- `Tray::Panel::rebuild()` runs on every broadcast while the panel is open and lists the chains directory. It gets
  cheaper for free once #2 cuts the broadcasts.
- `plugins.xml` (800 KB) is parsed at launch and kept as a `KnownPluginList`. That is fine at today's size.
- Disk: the app bundle is 12 MB and the shared block is 2.3 MB. Nothing to gain there.

## Suggested order

1. #2 and #3 together. They are mostly UI plumbing (visibility gates, timers in `visibilityChanged`, dropping peers),
   carry little risk, and cover the most CPU and memory you can see right now.
2. #10 and #7. Each is a short change.
3. #1 step 1 (stop when no client plays). It is the biggest energy change, and it needs care around the watchdog and
   the safety tuner.
4. #4, then #5, then #6.
5. #8 and #9 when you next touch the engine and the driver. The driver changes need a reinstall.

After each step, re-measure with the same commands: `top -l 2 -s 10 -pid <pid> -stats cpu,idlew,power`,
`footprint <pid>`, and `sample <pid> 5` with the window open and closed.
