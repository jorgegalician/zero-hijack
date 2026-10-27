# Zero Hijack

Zero Hijack plays **everything your Mac plays** through a chain of AU and VST3 plug-ins (room correction, EQ, a limiter…)
before it reaches the output you listen on. It lives in the menu bar and adds about 1.5 ms of latency with a 64-sample
buffer.

Español: [README.es.md](README.es.md)

## Requirements

- A Mac with **Apple Silicon** (M1 or later) and **macOS 15** or later.
- An audio output: the built-in speakers, a USB or Thunderbolt interface, headphones, AirPods…

## Install

1. Download `ZeroHijack-<version>.pkg` and check its SHA-256 against the `.sha256` file next to it.
2. The installer is not notarized by Apple, so macOS asks you to approve it once. Follow
   [docs/FIRST-INSTALL.md](docs/FIRST-INSTALL.md) (System Settings › Privacy & Security › *Open Anyway*).
3. The installation ends by restarting the macOS audio service: sound stops for a few seconds.
4. Open **Zero Hijack**. On first run it asks which output to use and only takes over the system sound when you confirm.

## How it works

```
apps ──► "Zero Hijack" virtual output ──► shared memory ──► plug-in chain ──► your output
                                                  └─ optional unprocessed copy ──► another pair of channels
```

Zero Hijack installs a small virtual audio device. While the app runs, it is the Mac's sound output; the app reads what
the apps play, runs it through your plug-ins and writes it to the output you chose, at that output's own clock, so
nothing is resampled.

- **You never get stuck without sound.** If the app quits, crashes or is killed, the virtual device hides itself within
  about two seconds and macOS moves the output back to a real device. A normal quit restores the output at once.
- **It follows your choices.** If you pick another output in Control Center, Zero Hijack plays through it and stays the
  system output (Settings › General).
- **Per-app volume**, saved chains, isolated listening (mono, L, R, side, frequency bands), level and loudness meters.
- Shortcuts actions (load a chain, bypass). Shortcuts is the only remote control; the app opens no network port.

## Day to day

- Closing the window hides it; the app keeps working from the menu bar. **Quit** (⌘Q or the menu) really quits and
  puts the sound output back.
- *Open at login* (Settings › General) also relaunches Zero Hijack if it ever quits unexpectedly.
- Settings › Advanced: reinstall the driver, copy diagnostics for a support message, uninstall everything.

## Removing it

Use **Settings › Advanced › Uninstall Zero Hijack**. Dragging the app to the Trash leaves the driver installed (and
hidden). To remove it by hand: `sudo rm -rf /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver && sudo killall coreaudiod`.

## Privacy

Zero Hijack does not collect or send anything. See [Resources/Legal/PRIVACY.txt](Resources/Legal/PRIVACY.txt). The licence
agreement is in [Resources/Legal/EULA.txt](Resources/Legal/EULA.txt).

## For developers

[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) (building, architecture, tests), [docs/LATENCY.md](docs/LATENCY.md),
[docs/VERIFICATION.md](docs/VERIFICATION.md), [docs/RELEASE-CHECKLIST.md](docs/RELEASE-CHECKLIST.md).
