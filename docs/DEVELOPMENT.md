# Development

## Layout

- `Source/driver/` — the AudioServerPlugIn that runs inside `coreaudiod`: a stereo output device whose clock follows the
  physical interface, so the app reads its ring at the interface's own sample numbers (no resampling). It hides itself
  while no live app is attached, and only accepts an attach from an app that satisfies the code requirement stored in its
  bundle (`Contents/Resources/AppRequirement.txt`).
- `Source/shared/ZHShared.h` — the block both sides map (ring, clock model, volume, per-app gains) and the attach protocol.
- `Source/link/` — the app's side of the connection (Mach service, reply port, the pulse thread).
- `Source/engine/` — the real-time path: one IOProc on the output device, `Chain` (plug-in slots, stereo / dual-mono /
  mono layouts), `Latency.h` (pure arithmetic and the safety tuner), metering and loudness.
- `Source/hosting/` — plug-in discovery (in child processes) and loading.
- `Source/app/` — `Core` (everything the UI, the menu bar, HTTP and Shortcuts act through), state migration, strings.
- `Source/control/` — local HTTP server and its request parser.
- `Source/platform/` — what needs AppKit / ServiceManagement / Security (login agent, admin prompt, sleep and wake…).
- `Source/ui/` — window, settings, menu-bar panel, first-run sheet, themes.
- `Tests/` — unit tests (`ctest`). `Tools/` — install, signing, packaging and probe scripts.

## Build

```
brew install cmake
cmake -S . -B build -G Xcode
cmake --build build --config Release            # app, driver, tools, tests
ctest --test-dir build -C Release               # unit tests + the language-table check
```

JUCE 8.0.15 is used from `ThirdParty/JUCE` if present, else fetched. Apple Silicon and macOS 15 only.

## Install for development

```
sh Tools/install-app.sh      # signs with your Apple Development identity, installs in /Applications, opens it
```
The app offers to install the driver (Settings › Advanced, or the banner). `Tools/install-driver.sh` does the same from a
terminal. The driver accepts only the app signed by the same certificate: `Tools/sign.sh` writes the requirement into the
driver from the identity it signs with.

`Zero Hijack --preview <dir>` renders every window with demo data (`ZH_PREVIEW_LANG=en|es`, `ZH_PREVIEW_THEME=light`,
`ZH_PREVIEW_FIRSTRUN=1`).

`Tools/measure.sh` measures the added latency against playing straight into the interface (it needs `vdev-proto` and
`latency-probe`, both built by default, and a physical loopback or the interface's own monitoring).

## Strings

Text lives in `Source/app/strings/<code>.inc`, looked up by key: `tr("key")`. New language: a new `.inc`, one line in
`Strings.cpp`. `python3 Tools/l10n/check.py` (also run by ctest) checks that every language has every key. Low-level modules
return an `Err` code (`common/Error.h`); `Core::describe` turns it into text.

## Release

See [RELEASE-CHECKLIST.md](RELEASE-CHECKLIST.md). `Tools/release.sh` builds, signs, packages and checksums.
