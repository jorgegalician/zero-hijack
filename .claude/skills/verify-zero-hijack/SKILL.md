---
name: verify-zero-hijack
description: Run the installed Zero Hijack macOS app in an isolated session, drive it the way a user does (accessibility tree, real pointer, OCR for menus), play test tones into the driver and prove behaviour from the app's own meters, its saved state and screenshots. Use whenever a change to the app, the driver or the UI must be shown working in the real app, or to reproduce a reported behaviour.
---

# Verify Zero Hijack

The harness is one CLI, `Tools/verify/zhv`. Build it once per checkout with `Tools/verify/build.sh`. Run `Tools/verify/zhv help` for every command.

**Run it in a VM by default.** `Tools/verify/vm.sh` runs the same `zhv` inside a throwaway macOS VM (Tart), so the user's own app and audio are never touched. Use the host only for what a VM cannot show (see [Where to run](#where-to-run)).

## Where to run

| | VM (`vm.sh`) | Host (`zhv` directly) |
|---|---|---|
| The user's app and audio | untouched | quit for the session, then relaunched |
| Start state | the same image every run | a fixture, on this Mac's devices |
| Output device | "Apple Virtual Sound Device", silent (`--no-audio`) | a real device (the user's by default) |
| Proves | UI, accessibility, routing, chains, persistence, levels | the same, plus real hardware |
| Cannot prove | latency and dropout figures, interfaces (Babyface, AirPods), hardware volume, unplug, sleep/wake, third-party plug-ins | — |

```sh
Tools/verify/vm.sh image                 # once: makes "zh-verify" from Cirrus' macOS 15 image (~33 GB first download)
sh Tools/install-app.sh                  # the VM installs the app INSTALLED on this Mac, with its driver
Tools/verify/vm.sh up                    # clone, boot silent and headless, install app + driver, zhv doctor (~20 s)
Tools/verify/vm.sh zhv start             # then every zhv command, unchanged: vm.sh zhv <command> …
Tools/verify/vm.sh zhv tone --db -40 --secs 1
Tools/verify/vm.sh down                  # stop and delete the clone
```

- Evidence goes straight to the host: `~/Library/Caches/ZeroHijackVerify/vm/share/runs/<run-id>/evidence/`. The VM writes there through a shared folder, and `down` keeps it.
- `vm.sh sh "<command>"` runs a shell command in the VM, for example `vm.sh sh "log show --last 2m --predicate 'process == \"Zero Hijack\"'"`.
- Cirrus' image comes with SIP off, auto-login, passwordless `sudo`, and Accessibility and Screen Recording granted to `tart-guest-agent`, which is the process `vm.sh` runs commands under. `vm.sh image` checks all of that.
- The guest uses English with a decimal point, so readouts are `−40.0 dB`.
- One clone at a time (`zh-verify-run`); macOS allows at most two VMs per Mac.
- Tart is installed from its GitHub release (`~/Applications/tart.app`, linked as `/opt/homebrew/bin/tart`): the `cirruslabs/cli` Homebrew tap fails on current Homebrew.

## How it works and why

- **One session per Mac.** There is one driver and one app instance (`InterProcessLock`). `zhv start` quits the user's own instance and starts the installed app with `ZH_DATA_DIR` pointing at a fresh copy of a fixture. `zhv stop` quits it and relaunches the user's instance if it was running. The user's `~/Library/ZeroHijack` is never read or written by the session app. The user's audio pauses for the length of the session. Keep sessions short and always stop them.
- **Handles are accessibility titles.** These are the names VoiceOver reads, such as `Mute Output 1/2`, `Volume Output 1/2` and `Reset peak and loudness: System`. Matching is exact. `~text` matches a substring. `--role slider` and `--nth N` disambiguate. An ambiguous title fails and lists the candidates. Never use coordinates.
- **Audio is proved inside the app.** `zhv tone` plays an exact-level sine into the Zero Hijack device. The description of `Reset peak and loudness: <strip>` holds `<peak> dB, <loudness> LUFS`. This is the strip's held maximum since the last reset. System reads the driver input. Main and Output strips read **after their chain and before their fader**. So a −40 dBFS tone through a −6 dB Gain reads −46.0, whatever the fader is set to.
- **What is persisted.** `zhv state <path>` and `zhv expect-state` read the session's `state.json`.
- **The trail.** Every command appends to `evidence/actions.log` in the run folder.

## Launch

```sh
sh Tools/install-app.sh            # the session runs the INSTALLED app; reinstall after every app change
Tools/verify/build.sh
Tools/verify/zhv doctor            # must be all "ok" before driving
Tools/verify/zhv start             # fixture "base"; prints the run id and the evidence folder
Tools/verify/zhv doctor            # now also checks pid, data folder in use, driver device visible
```

- `start --fixture first-run` starts on the first-run sheet. Its ready check skips the console.
- `start --output <uid|name>` chooses the hardware output that the fixture's `${OUTPUT_UID}` becomes. Run `zhv devices` to list them. By default it uses the user's own output.
- `start` waits until the app writes its marker into the session folder and the `Settings` button exists. If another live session exists, `start` refuses. Use `--takeover` only for a session you own.

Fixtures live in `Tools/verify/fixtures/*.json` as `state.json` documents. The `base` fixture is English, onboarded, with no plug-ins. It does not take the system output (`takeDefault: false`), so only the harness's tones reach the System strip. It uses digital volume and a −30 dB main fader. Give every fixture `"volumeKeysRetired": true`, or a legacy migration resets the main fader to 0 dB.

## Doctor

Run `Tools/verify/zhv doctor`. It is read-only and checks the following:

- Accessibility and Screen Recording permission for the terminal.
- The app is installed and is not older than the Release build. If it is older, run `sh Tools/install-app.sh`.
- The driver is registered with launchd.
- With a session, it also checks:
  - the session's pid is alive;
  - no second instance is running;
  - the app is using the session data folder (an old build ignores `ZH_DATA_DIR`);
  - the Zero Hijack device is in Core Audio.

## Drive

```sh
Z=Tools/verify/zhv
$Z tree                                        # what can be driven right now (titled elements, values, descriptions)
$Z press "Add plug-in: Output 1/2"             # AXPress = the console's own click path (ConsoleView::pressAt)
$Z press "Add Gain"                            # browser rows: "Gain, Zero Hijack, Built-in" with an "Add Gain" button
$Z press "Open Gain"; $Z set Gain -6 --role slider   # plug-in window "Gain" has a slider also titled "Gain"
$Z set "Volume Output 1/2" -20                 # sliders take a number; choice controls take the item label
$Z press "Mute Output 1/2"; $Z expect "Mute Output 1/2" --checked
$Z menu "System: Unsaved chain"                # brings the app forward, opens the menu, lists its enabled items
$Z press "Save as new chain…" --role menuitem  # menu items are MenuItem elements
$Z type "Room S"; $Z key return                # the name dialog focuses its field
$Z expect "System: Room S"
$Z restart                                     # same data folder: proves what survives a relaunch
$Z read-text --window menu                     # OCR, for disabled items or anything painted without accessibility
$Z key escape                                  # close a menu
```

- **Accessibility actions** (`press`, `set`, `focus`) work with the app in the background and do not move the user's pointer. Prefer them.
- **Real events** (`click`, `drag`, `key`, `type`) activate the app and move the pointer. Use them when the proof is about hit-testing or keyboard handling.
- **Menus** go through `zhv menu "<button>"` and then `press "<item>" --role menuitem`.
- **OCR** (`read-text`, `click-text`) is the fallback for anything painted without accessibility, and for disabled menu items. On macOS, Vision reads the tick mark as `v`. `click-text` ignores a leading tick and accepts a prefix.

## Evidence

Each run keeps `~/Library/Caches/ZeroHijackVerify/runs/<run-id>/evidence/`:

- `actions.log`: every command and its result;
- `fixture.json`: the starting state;
- `state-final.json`: the state the app saved when `stop` quit it;
- `<name>.png`: written by `zhv shot <name>` (the front-most app window, captured even when covered).

Use these proof standards:

- Drive the user path: titles from `zhv tree`, never internal setters. A tone through the driver is the real audio path. Nothing in the harness touches engine internals.
- Prove the action **and** the resulting state. Pair a `press` or `set` with:
  - an `expect` on the control;
  - an `expect` on the audio, when the change affects sound;
  - an `expect-state`, when the change must persist, and `zhv restart` followed by `expect` when it must survive a relaunch.
- Measure audio like this:

  ```sh
  $Z press "Reset peak and loudness: Output 1/2"
  $Z tone --db -40 --secs 1
  $Z expect "Reset peak and loudness: Output 1/2" --db -46 --tol 0.1
  ```

  - Reset before each measurement. The readout is a held maximum.
  - The `--db` check needs the reading to hold still for 300 ms.
  - The check refuses to run while the console window is hidden, because hidden readouts are stale.
- Keep tones at −20 dBFS or lower. The session's output is a real device that the user may be wearing. `--loud` overrides this, so only use it on purpose.
- Take a `shot` for anything visual and look at it. Accessibility and OCR do not prove layout, clipping or colour.

## Cleanup

```sh
Tools/verify/zhv stop     # quits only the session's pid, saves state-final.json, relaunches the user's instance if it was running
```

- Run `stop` after every run, including failed ones.
- `stop` keeps the run folder. Delete old runs by hand with `rm -rf ~/Library/Caches/ZeroHijackVerify/runs/<run-id>` when they are no longer needed.
- If the session app crashed, `stop` prints the crash flag (`last-crash.txt`). Read `zhv log --last 5m` and `~/Library/Logs/DiagnosticReports` before trying again.
- Never `pkill` Zero Hijack by name. That kills the user's instance.

## Gotchas

- **Popup menus close at once unless the app is frontmost**, so a background `press` on a menu button shows nothing. Use `zhv menu`. JUCE leaves **disabled items** out of the accessibility tree: a menu whose items are all disabled (the route menus, a chain menu with nothing to save, the buffer menu when the device sets the buffer) shows no `MenuItem`s. `read-text --window menu` still reads them.
- **The name dialog's text field** ("New chain", "New scene") is not in the accessibility tree (a JUCE `AlertWindow` gap). It has keyboard focus when the dialog opens, so `zhv type` then `zhv key return` works.
- **`cmd+w` on the console hides it.** The close button does too, and the app keeps running. Run `zhv show` to bring it back. Close plug-in windows with their own close control, not `cmd+w`.
- **Numbers follow the Mac's locale, not the app language.** On this Mac, readouts are `−40,0 dB` with a Unicode minus and a decimal comma. `expect --db` parses both. `--value` compares exact text, such as `--value "-6.0 dB"`: slider values use a point.
- **System has its own chain** (owner key `system`; its slots are saved with `"app": "system"` and its name as `systemChain`). It runs on the app mix before any output. "Bypass System" bypasses it together with the per-app chains. The System meter reads before this chain, and outputs read after it.
- **Strip meters are pre-fader.** Main and Output faders do not change their own readout. Prove a fader by its value and its persisted state.
- **One session per Mac.** Two agents in two worktrees share it. `start` refuses while another session is live.

## Feature map

See [features/README.md](features/README.md). A proof that drives one convenient entry point is incomplete when the map lists others.
