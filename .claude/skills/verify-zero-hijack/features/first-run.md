# First run

A fresh install shows a setup sheet: it chooses the output device and whether Zero Hijack takes the system output, then marks `onboarded`.

## Sub-features
- Output device choice.
- "Take the system output" option.
- Completion writes `onboarded: true` and the chosen `deviceUID`.

## How to get to it (user POV)
Open the app with no saved state.

## Driving it with zhv
Not yet driven.
```sh
Z=Tools/verify/zhv
$Z start --fixture first-run
$Z tree                     # map the sheet's controls first and record their titles here
$Z shot first-run
# finish the sheet, then:
$Z expect-state onboarded true
$Z stop
```

## Gotchas
- With the default `takeDefault`, finishing the sheet makes Zero Hijack the system output. Other apps' audio then reaches the System strip, and `stop` hands the output back when the app quits.
- `start` does not wait for the console on this fixture. Wait on a sheet control with `zhv expect "<title>"`.
