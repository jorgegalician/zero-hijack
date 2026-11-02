# Plug-in chain

Each endpoint has an ordered chain of AU, VST3 or built-in plug-ins. The browser lists what is installed. Rows in a strip can be enabled or disabled with their check mark, and opened by name.

## Sub-features
- Browser: search field, `All`/`AU`/`VST3` chips, rows titled `<name>, <maker>, <format>`, `Add <name>` buttons, `Close`, `Scan VST3…`, `Scan AU…`.
- Built-in plug-ins: `Gain` and `Equalizer` (maker "Zero Hijack", format "Built-in").
- Chain rows: `<strip>: <plug-in>` check box (active) and `Open <plug-in>` (its window).
- Gain window: slider `Gain` (−60 to +12 dB).

## How to get to it (user POV)
Click "+" under a strip (`Add plug-in: <strip>`), pick a plug-in, then click Add. The row appears in the strip, and its name opens the editor.

## Driving it with zhv
```sh
Z=Tools/verify/zhv
$Z press "Add plug-in: Output 1/2"
$Z press "Add Gain"                                   # browser closes, row appears
$Z expect "Output 1/2: Gain" --checked
$Z press "Open Gain"; $Z set Gain -6 --role slider; $Z expect Gain --role slider --value "-6.0 dB"
$Z press "Reset peak and loudness: Output 1/2"; $Z tone --db -40 --secs 1
$Z expect "Reset peak and loudness: Output 1/2" --db -46 --tol 0.1     # the chain really processes
$Z press "Output 1/2: Gain"; $Z expect "Output 1/2: Gain" --unchecked
$Z press "Reset peak and loudness: Output 1/2"; $Z tone --db -40 --secs 1
$Z expect "Reset peak and loudness: Output 1/2" --db -40 --tol 0.1     # disabled = out of the path
$Z state slots                                         # the slot is persisted with its state blob
```
Measured 2026-11-02: −46.0 with Gain −6, −52.0 with −12, and −40.0 when disabled.

## Gotchas
- Plug-ins load asynchronously. Wait for `expect "<strip>: <plug-in>" --checked` before `press "Open <plug-in>"`: a press that comes too early succeeds but opens nothing.
- A setting changed while nothing plays holds from the first sample of the next sound (the engine resets every plug-in when the device resumes after its idle pause). Proven in the VM 2026-11-02: Gain −10/−20/−6 changed after 4 s of silence measured −50.0/−60.0/−46.0 on the first tone.
- The plug-in window is also titled "Gain". Use `--role slider` for the slider.
- `Add plug-in: System` adds to System's own chain (`System: Gain`). That chain processes every app before the routes. Proof: −40 dBFS in, −50.0 on `Output 1/2` with Gain −10, −40.0 again with `Bypass System` on.
- Do not close the plug-in window with `cmd+w` while the console is key: that hides the console instead. Leave plug-in windows open (`stop` closes everything) or use their close control.
- Third-party plug-ins depend on what is installed on this Mac. Keep proofs on the built-in ones unless the feature is about hosting.
