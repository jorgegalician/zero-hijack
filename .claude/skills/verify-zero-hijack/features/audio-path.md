# Audio through the driver

Apps play into the Zero Hijack output device. The System strip shows what arrives there, and each output strip shows what leaves its chain.

## Sub-features
- System strip input level (driver to engine).
- Main output (`Output 1/2` in `base`) level after its chain.
- Loudness (LUFS) next to the peak.
- Dropout counter in the footer.

## How to get to it (user POV)
Play any sound to the "Zero Hijack" output. The console strips show the peak (held) and the loudness under the meter. Clicking that readout resets it.

## Driving it with zhv
```sh
Z=Tools/verify/zhv
$Z press "Reset peak and loudness: System"; $Z press "Reset peak and loudness: Output 1/2"
$Z tone --db -40 --secs 1
$Z expect "Reset peak and loudness: System" --db -40 --tol 0.1
$Z expect "Reset peak and loudness: Output 1/2" --db -40 --tol 0.1     # no chain: same level
$Z expect "Reset dropout count" --desc-contains "0 "                     # footer: "0 dropouts"
$Z get "Buffer size"                                                     # desc: "48 kHz · 512 smp"
```
Proof: both readouts equal the tone level within 0.1 dB, and dropouts stay 0. Measured 2026-11-02: −50.0 and −40.0 exactly.

## Gotchas
- The readouts are pre-fader. A −30 dB main fader still reads the tone level.
- A sine's LUFS is about the peak level minus 0.3 to 3 dB here. Assert on the peak and treat LUFS as information.
- `takeDefault` is false in `base`, so other apps keep playing to hardware and never pollute the System strip. A fixture that takes the default output loses that isolation.
