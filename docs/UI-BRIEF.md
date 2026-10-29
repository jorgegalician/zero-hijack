# Design brief: main window and menu bar window

> **Superseded.** The approved direction is in `docs/DESIGN.md` (2026-10-29). This brief records how we got there and
> is kept only for its history; don't build from it.

Date: 2026-10-27. Design context: `.impeccable.md`. Current state: `Zero Hijack --preview <dir>`.

## Decisions (2026-10-28), which replace sections 3–4 where they differ

The final design is the "Final · Datasheet" page of the design canvas (claude.ai/artifact/WkdNyzxruJ9ZdFcCKCqiyD).

- **Model: endpoints.**
  - Every input (System sound, a hardware input, …) and every output (any device pair, a virtual mic) can have its own chain. Routes connect inputs to outputs.
  - System sound holds the per-app mixer. An Analyzer output with no chain replaces the unprocessed copy.
  - Hardware inputs reach apps through a virtual input, "ZH Mic", which needs the driver to publish one.
- **Scenes** save the whole routing plus every chain and replace switching a single chain. Chains are named and can be reused on any endpoint.
- **Main window:** a sidebar of endpoints (Inputs, Outputs). The selected endpoint opens as a page of sections: From/Source → Chain → To/Out.
- **Menu bar window:** scenes, then outputs (mute, plus volume on the output the Mac's volume keys control), then inputs.
- **Look:** "Datasheet", softened toward Notion. Grey, not black, hairlines instead of boxes, Schibsted Grotesk + Spline Sans Mono. Tokens are on the canvas Foundations artboard. Light values are set by hand, not inverted from dark.
- **States:** silent when everything is fine: a lamp and no word. Bypassed, Altered, Problem and Stopped each have a shape and a word. Bypassed and Altered show a banner across the window.
- **Colour of bypass (2026-10-29):** yellow means bypass and nothing else: the whole window, one endpoint or one plug-in.
  Altered (a listen mode is on) moved to pink, with its diamond shape kept.
- **Open:** whether outputs whose latencies differ should be aligned when they play together, and where per-app chains live in the endpoint model.

## 1. Feature summary

This redesign covers the two surfaces people use every day. The **menu bar window** answers "is my sound OK, and which
chain is on?" and offers the quick actions. The **main window** is where chains are built and tuned. Today the two look
like a generic dark dashboard: cards inside cards, every section at the same weight, a Levels column that wastes space,
and a menu bar that is a shrunken copy of the main window. The aim is a layout that reads as precise audio gear and
explains itself.

## 2. Primary user action

- **Menu bar:** read the signal state in under a second, then act: bypass, switch chain, set volume, or leave a listen
  mode.
- **Main window:** see and edit the route the audio takes (apps → chain → output), with latency and level visible where
  they arise.

## 3. Design direction

The look is pro-audio gear made out of structure, not texture, with the crispness of Linear and Raycast. Concretely,
moving away from the AI-made look means:

- **No** rounded panels inside rounded panels, pill controls everywhere, cyan glow, or the same row repeated with
  Open / ⋯ / mini meters. No hero metrics with a label above them.
- **Yes** to:
  - hairline rules and a strict grid instead of boxes;
  - small radii;
  - numbers in tabular figures with fixed widths and units;
  - color kept for signal state, so the accent is rare;
  - a type pairing chosen for this product. Geist, the cyan and the graphite neutrals are all open to change.
- **Dark first.** Light is generated, so every token gets checked in both themes.

## 4. Layout strategy

### Main window (resizable, ~1000×750 typical, ~900×600 minimum)

The window is built around the **signal path**, read left to right: **Sources → Chain → Output.**

- **Sources:** the apps that are playing, each with a volume, mute and solo. Apps that are not routed go in a quiet
  footnote.
- **Chain:** the spine and the widest column. Plug-ins are modules in order, each showing its latency at its place on
  the path. A drag reorders them. The chain picker, save and add sit at its head. Per-app chains are rare: show them as
  a branch on that app, or as a chain the user selects. This needs exploring.
- **Output:** the device, with input and output meters on either side of the chain (they replace the Levels column).
  LUFS, peak and the in/out Δ are readable numbers, not small captions. Total latency accumulates and ends here.
- **Signal state** is drawn on the path itself:
  - **Bypass:** the path routes around the chain.
  - **Missing device or fallback:** the output end shows the substitute device.
  - **Failed plug-in:** shown on that module.
- **Listen modes** (mono, side, L/R, bands) sit behind one control at the output. When one is active, the whole output
  end is flagged as **altered** and can't be missed.
- Meters are important readouts, so they need real room and precision, but not a quarter of the window.

### Menu bar window (fixed ~440px wide)

It is for glancing and acting, not a smaller main window.

1. **State line** (the headline): state word + device + total latency, plus a large Bypass control.
2. **Chain switcher:** saved chains, one click each. The current chain's plug-ins appear as a compact line, and failed or
   off ones are marked.
3. **Master volume** with compact in/out meters and LUFS.
4. **Listen:** collapsed. When active, it becomes a loud "Altered: Mono · Lows" bar with a one-click exit.
5. **Apps:** a collapsed line ("4 apps"). It expands to per-app volumes.
6. Footer: Open Zero Hijack, Quit.

## 5. Key states

Each state has a name, a color **and** a shape or icon, never color alone.

| State | When | Main window | Menu bar |
|---|---|---|---|
| Processing | normal | quiet. The path is drawn as continuous | state word, nothing loud |
| Bypassed | user bypass | the path goes around the chain, which is dimmed | headline changes; Bypass is lit |
| Altered | listen mode ≠ Stereo/Full | output end flagged (current: yellow) | full-width bar with Exit |
| Degraded | plug-in failed, dropouts > 0, fallback output ("USB isn't there, playing through MacBook speakers") | flagged on the module or output that caused it | state word + reason, one line |
| Stopped | no driver, driver busy (another user), no device | path is broken, with one recovery action (install driver, choose output) | headline + the same action |
| First run | not onboarded | separate setup flow (out of scope) | — |
| Empty chain | no plug-ins | the Chain column teaches: what a plug-in does here, plus Add | "No plug-ins" + Add |
| No apps playing | nothing playing | Sources shows the idle state, and meters rest | apps line hidden |
| Unsaved chain | edited since save | a quiet mark on the chain name + Save | same mark |
| Update available | manifest | a footnote, never a banner over the path | footnote |

## 6. Interaction model

- **Main window:**
  - Click a module to select it and show its detail: latency in samples and ms, format, vendor, Open UI, remove.
  - Hover shows secondary actions, so rows don't repeat Open / ⋯.
  - Drag reorders. The power control on each module bypasses it.
  - Total latency opens the existing latency breakdown card.
- **Menu bar:**
  - Everything acts at once with no confirmation, since every action is reversible.
  - Bypass is a single toggle.
  - A chain switch takes one click, with the state line updating immediately.
- **Keyboard:**
  - Space = bypass
  - ⌘1–9 = switch chain
  - ⌘L = cycle listen modes, Esc = back to Stereo/Full
  - ⌘O = open the selected plug-in
- **Motion:** only for state changes, such as the path rerouting on bypass or the altered flag appearing. Meters animate
  because they are data. Reduce Motion is respected.

## 7. Content requirements

- **State words** (en/es, short): Processing / Procesando, Bypassed / En bypass, Altered / Alterado, Problem / Problema,
  Stopped / Detenido. These are placeholders to settle in copy.
- **Ranges:** 3–6 apps and 2–5 plug-ins typical (design for these). Up to ~12 apps and ~8 plug-ins must still fit with
  scrolling. Device names up to ~40 characters. Plug-in names up to ~35 characters (e.g. "Sonarworks SoundID
  Reference").
- **Number formats** follow the locale (comma decimal in es):
  - latency: `0,00 ms`, `2880 samples`
  - levels: `−9,9 dB`, `−16,4 LUFS`, `+3,7 dB` Δ
- **Copy:** an empty-chain teaching line, a recovery line for each Stopped cause, and a degraded reason for each cause.
  Most strings already exist in `Source/app/strings/*.inc`, and new ones go in both languages.

## 8. Recommended references (impeccable)

`spatial-design.md` (the three-column path, density), `typography.md` (pairing, tabular figures), `color-and-contrast.md`
(the state palette in both themes, AA), `interaction-design.md` (selection and detail, keyboard), and `motion-design.md`
(the bypass reroute only).

## 9. Open questions

1. How per-app chains appear on the path: a branch on the app, or a selectable route.
2. Whether plug-in on/off toggles belong in the menu bar, since toggling is arguably editing.
3. Whether the path runs horizontally across the whole window, or vertically inside the Chain column at narrow widths.
4. The final type pairing and accent, to be chosen in the design rounds.
5. Where Settings lives once the header is gone.
