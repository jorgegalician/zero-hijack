# Verification

Automated: `ctest --test-dir build -C Release`.

Driving the real app: `Tools/verify/zhv` runs the installed app in an isolated session (`ZH_DATA_DIR` on a fixture), drives
it through its accessibility tree, plays test tones into the driver and checks the strips' peak readouts.
`Tools/verify/vm.sh` runs the same harness in a throwaway macOS VM (Tart), away from the user's own app and audio. How to use it,
and the feature map, are in [`.claude/skills/verify-zero-hijack/SKILL.md`](../.claude/skills/verify-zero-hijack/SKILL.md).

By hand, on a Mac with the driver installed (`build/Release/hal-probe`, `build/Release/attach-probe`):

| Check | How | Expected |
|---|---|---|
| Authenticated attach | `attach-probe` | `refused …`; the app keeps playing |
| Silent-Mac protection | `kill -9` the app, then `hal-probe` every 0.5 s | after ~2 s the default output is a real device and Zero Hijack is hidden |
| Relaunch after a crash | enable *Open at login*, `kill -9` the app | it is back within ~10 s; a normal Quit stays quit |
| Rates | `hal-probe --rate <uid> <hz>` for 44100, 48000, 88200, 96000, 192000 | app running at that rate, no dropouts |
| Follow the system output | `hal-probe --set-default <uid>` | Zero Hijack plays through that device and is the default again |
| Another user | second macOS user opens the app | "Another user is using Zero Hijack"; the first user's audio is untouched |
| Language | switch English/Spanish, force each error | no Spanish in English and the reverse |
| Clean install | `.pkg` on a fresh user / VM | Open Anyway once; first-run sheet; nothing on channels 3/4; buffer untouched |
| Updates | install N, grant Documents access, install N+1 | no new permission prompt |

See [latency-matrix.md](latency-matrix.md) for the device matrix.
