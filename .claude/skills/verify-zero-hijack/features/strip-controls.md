# Strip controls

Each strip (System, inputs, Main and the extra outputs) has M (mute), B (bypass), a fader, and a peak/loudness readout that resets on click. The header opens the strip's drawer.

## Sub-features
- `Mute <strip>`, `Bypass <strip>` (toggles, value 0/1).
- `Volume <strip>` slider, in dB. System has no fader.
- `Reset peak and loudness: <strip>`.
- `Open <strip>`: the drawer. It shows `Close <strip>`, `Rename <strip>`, `Send level: <source>`, `Mute`, `Bypass`, `Add plug-in` and `Source`/routing rows.
- Global `Bypass` in the header.
- `Width <strip>` and `Fader section height` sliders (layout, in px).

## How to get to it (user POV)
The console is the main window. The keys are under each meter, the fader is to its right, and the number below the fader is the volume.

## Driving it with zhv
```sh
Z=Tools/verify/zhv
$Z set "Volume Output 1/2" -40; $Z expect "Volume Output 1/2" --value "-40.0 dB"
$Z press "Mute Output 1/2"; $Z expect "Mute Output 1/2" --checked
$Z press "Open Output 1/2"; $Z expect "Close Output 1/2"; $Z press "Close Output 1/2"
$Z stop; grep mainGainDb ~/Library/Caches/ZeroHijackVerify/runs/<run>/evidence/state-final.json   # -40.0
```

## Gotchas
- The main fader is saved only when something else saves state, or at quit (`Core::setMainGainDb` does not mark state dirty). Check `state-final.json`.
- While a drawer is open, the strip-row titles change (route, chain and reset buttons disappear from the row). Run `zhv tree` again after opening one.
- The drawer's Listen controls (Stereo/Mono/Side/Left/Right, Full/Lows/Low mids/Mids/Highs) were not in the accessibility tree on 2026-11-02. Use `click-text` (they are painted text) until they are exposed.
- Not yet driven: the effect of mute and bypass on the measured level. Mute is probably post-meter, so measure the downstream output, not the muted strip.
