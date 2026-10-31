# Motion: where animation could help

Status: **built on the `motion` branch: 1, 2 (opening only), 3 and 4. Not built: 7, and the drawer closing.** Motion only for state changes, and always off with Reduce Motion
(`docs/DESIGN.md`, CLAUDE.md). Timings follow the usual ladder: 100–150 ms for feedback, 200–300 ms for state changes,
about 75 % of that on the way out. Easing is ease-out (quart or expo). No bounce, no elastic.

## Cost in this app

Everything is painted by hand in JUCE. A tween needs a small `Anim` value per animated thing, stepped by the console's
existing 30 Hz timer (`ConsoleView`). It repaints only while something is moving. At 30 Hz a 150 ms fade is 4–5
frames, which is coarse. If a fade matters, raise the timer to 60 Hz only while a tween runs.

## Candidates, best value first

| # | Where | What moves | Why | Cost |
|---|---|---|---|---|
| 1 | Hover cues (built, instant today) | Fade the hover fill in over 100 ms and out over 75 ms | Hover reads as polish instead of a flicker | Low: one `hoverMix` per hit rect |
| 2 | Drawer open and close | The drawer content slides down 8 px and fades in over 200 ms. The strips settle into the compact row over 200 ms | Shows that the drawer belongs to the strip you clicked | Medium: the layout changes between two modes, so cross-fade instead of tweening geometry |
| 3 | Bypass and mute | The lamp and the B key cross-fade colour over 150 ms. The strip dims instead of snapping | The state change is visible even when the pointer is elsewhere (Stream Deck, Shortcuts, menu bar) | Low |
| 4 | Problem and altered states | A one-time 400 ms pulse on the lamp when a state starts. It does not loop | "Loud when not fine" without being annoying | Low |
| 5 | Meters | Release smoothing already exists. Keep it, and add nothing | Meters are already motion | None |
| 6 | Strip width and fader height drag | None. Direct manipulation should follow the pointer 1:1 | | None |
| 7 | Scene switch | Strips cross-fade chain names and levels over 200 ms | Makes it clear that everything changed at once | Medium |

## Recommendation

Build 1 and 3 together (a shared `Anim` helper, about 100 lines). Then 2 if the drawer still feels abrupt. Leave 4 and 7 until
they are wanted. Avoid entrance choreography on launch: this is a utility people glance at, not a landing page.

## Reduce Motion

Read the macOS setting once at start (`NSWorkspace.accessibilityDisplayShouldReduceMotion`, through the existing platform
layer) and make every `Anim` jump to its end value when it is set. Hover fills then appear instantly, as they do today.
