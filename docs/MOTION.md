# Motion

Motion only for state changes, and always off with Reduce Motion (`docs/DESIGN.md`, CLAUDE.md). Timings: 100–150 ms for
feedback, 200–300 ms for state changes, about 75 % of that on the way out. Ease-out (quart or expo). No bounce, no elastic.

## Built

- Hover fills fade in over 100 ms and out over 75 ms.
- Drawer opening: content slides down 8 px and fades in over 200 ms. The drawer closing is not animated.
- Bypass and mute: the lamp cross-fades colour over 150 ms and the strip dims instead of snapping.
- A problem or altered state gives its lamp one 400 ms ring when it begins. It does not loop.

## Not built

- Scene switch: cross-fade chain names and levels over 200 ms.

## Never animate

- Meters: release smoothing already exists.
- Strip width and fader drag: follow the pointer 1:1.
- Launch: no entrance choreography.

## Implementation

Value tweens (`Anim`) are stepped by a 60 Hz timer that runs only while something moves, so nothing repaints when idle.
Reduce Motion is read once at start (`NSWorkspace.accessibilityDisplayShouldReduceMotion`, through the platform layer);
with it set every tween jumps to its end value.
