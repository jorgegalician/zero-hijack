# Zero Hijack: master design direction

Status: **approved 2026-10-29**. This file and the canvas page it points to are the source of truth for the main window and
the menu bar window. When code, older docs or older mock-ups disagree with them, they win. Earlier briefs were removed; git history has them.

## 1. Where the design lives

- **Canvas:** https://claude.ai/artifact/WkdNyzxruJ9ZdFcCKCqiyD (private to the owner). It is a Claude Design artifact,
  editable in place.
- **Master page:** "★ Master · Console + drawer". It opens first.

| Row on the master page | Artboard (file) | Shows |
|---|---|---|
| Console | `K-Console` | The overview, with every endpoint as a strip. It is interactive: the check marks work. |
| | `K-States` | Altered (Headphones in Mono · Lows) and a problem (Monitors B with a failed plug-in) |
| Menu bar | `K-MenuBar-xgaz` | Mini console with no strip selected: full-height strips |
| | `K-MenuBar` | A strip selected (Mic), with its chain editable below. It is interactive. |
| Hybrid (the approved main window) | `H-Output` | Headphones open in the drawer. It is interactive (check marks). |
| | `H-Input` | Mic open: Source, Chain, To |
| | `H-System` | System sound open: the app mixer. It is interactive (per-app plug-in dropdown). |
| | `H-Problem` | Monitors B open with a failed plug-in, while Headphones is altered |
| Bypass | `K-BypassAll`, `K-BypassStrip`, `H-Bypass`, `K-MB-Bypass` | Yellow bypass: the whole window, one strip, from the drawer, and in the menu bar |

- **Reference page** ("Reference · Datasheet…"): `F-Foundations` (tokens, type, spacing, states) and `F-Components` are
  still the visual reference. Its other screens use an older sidebar layout and are **not** the layout to build.
- **Archive pages:** the earlier explorations (Signal Line, Faceplate, Patchbay, Buses, Route & Ledger, Matrix, Bench,
  Machined…). Don't build from them.
- `K-Detail` is an earlier version of the drawer, superseded by the Hybrid row.

## 2. Principles

1. **Quiet when fine, loud when not.** The normal state has no headline word, only a green lamp. Bypassed, Altered,
   Problem and Stopped each speak up with their own colour, shape and word.
2. **One model for inputs and outputs.** Every endpoint has a source or destination, an optional chain and a level, and
   is drawn the same way.
3. **Everything at a glance, detail on demand.** The console shows every endpoint. Opening a strip shows its full page in
   a drawer.
4. **Numbers are first-class.** They use a monospace face with same-width digits, a unit, and a meaning on hover.
5. **Hairlines, not boxes.** Surfaces are separated by 1 px lines and spacing. There are no cards, shadows or gradients,
   except the shadow on popovers.
6. **No chatter.** No keyboard hints on screen, no explanatory sentences where a label or an icon will do, and icons
   instead of words for common actions.

## 3. Model

- **Endpoint:** something sound comes from or goes to.
  - **Inputs:** *System* (every app playing through Zero Hijack) and hardware inputs (e.g. *Mic*, USB In 1, mono).
  - **Outputs:** any device pair (Monitors A on USB 1/2, Monitors B on 3/4, Headphones on 5/6, Analyzer on 7/8, other
    devices) and virtual inputs for apps (*ZH Mic*).
- **Devices have roles:** one **main input**, one **main output** (the device the engine plays through, its clock),
  and **secondary** outputs and inputs. Every strip belongs to one device. Only strips on a main or secondary device
  play and appear in the console; the others are kept, with their chain and level, and come back when their device
  has a role again. Adding a strip offers only the channels of devices with a role.
- **Listening strip per device:** each output device keeps its own listening strip (chain, name, level, mute, bypass,
  pair). Switching the main output (Babyface → AirPods) swaps in that device's strip; switching back restores the
  other. A secondary stays playing whatever is main, so an analyzer on the Babyface keeps its feed under AirPods.
- **Route:** connects an input to one or more outputs. Each route has its own level.
- **Chain:** an ordered list of plug-ins on an endpoint. It is named (Room A, HD 650, Voice…), can be reused on other
  endpoints and is optional. An endpoint with no chain passes sound straight through, as an analyzer needs.
- **App chain:** plug-ins on one app inside System (e.g. Spotify: Vocal tilt, Pro-C 2).
- **Scene:** saves the whole routing plus every chain (e.g. *Studio*). Switching scenes replaces the old chain switcher.
- **Latency is per endpoint:** its chain, plus the driver, buffer and device output.
- **Engineering needs:** the driver must publish a virtual *input* device for ZH Mic, and `SideOutput` grows from one
  copy into a list of outputs.

## 4. Main window

Base size is 1100 × 800, and the window is resizable. Top to bottom:

### 4.1 Header (44 px, `side` background, hairline below)

The macOS window controls, then the **scene picker** ("Studio ▾", with the state lamp in front; no "scene" label). After
it:
- a **problem count** when there is one (`✕ 1 problem`, in red);
- on the right, **Bypass all** as an icon only (a hollow square). When it's on it becomes a yellow "Bypassed" pill.
- the **Settings** icon.

### 4.2 Console

A **device row** (30 px, hairline below) sits between the header and the strips, in the full console and the compact
row alike, so opening a drawer moves nothing. Above the inputs: the main input ("Babyface Pro ▾", or "No input" in
faint text). Above the outputs: the main output in bold with a chevron, each secondary in `dim` text after a short
hairline ("· absent" when it is away; a click offers "Stop using"), then a faint + that adds a secondary. A secondary
that is the main device right now is not shown twice. Secondary inputs exist in the model; their picker comes later.

Inputs come first, then a divider, then outputs. A "+" column after each group adds an input or an output; the add-output
picker greys out pairs already in use. Strip anatomy, top to bottom:

1. **Header:** state lamp, name, and a device line ("USB · 1/2 · vol keys"; "4 apps" on System). **Clicking the header
   opens the drawer.** There is no double-click.
2. **Route:** `From System ▾` on outputs, `To ZH Mic ▾` on inputs.
3. **Chain picker:** chain name ▾, or "No chain ▾" in faint text.
4. **Four plug-in slots:**
   - Each starts with an accent **check mark**. Clicking it turns the plug-in off: the mark goes, and the name dims and is
     struck through. There are no numbers.
   - The first empty slot shows a centred **+** icon in accent.
   - A failed plug-in is red, with a reload icon.
5. **Latency:** a number with a dotted underline, then "ms".
6. **Meter and fader:** vertical; a meter per channel with a peak tick, and a fader with a 2 px handle.
   - **Fader law** (every dB fader): linear in dB from −6 dB to the top; a soft curve from −12 to −6 dB; a steep
     fall below −12 dB (power 1.8). Every fader puts −12 dB at 31 % and −6 dB at 49 %, so the top 51 % is the −6…+6 dB
     range (0 dB at 74.5 %). Meters stay linear in dB; the strip fader has its own hairline marks (0, −6,
     −12, −24 dB) on its right, since it no longer shares the meter's scale.
   - **Typed values:** clicking the dB number beside any fader turns it into a field. Return or a click elsewhere
     applies it, Esc cancels. "−3", "−3,5", "+2 dB" and "-inf" all work.
7. **Readout:**
   - The volume number is large (24 px, light) on the right.
   - Top-left, crossing the line above, is a small stack: max peak dB over LUFS-S, faint, 12 px.
   - Hover explains each number.
   - System uses LUFS. Hardware-input strips (Mic) show peak only, no LUFS.
8. **Keys:** M (mute) and B (bypass) on every strip, plus a keyboard key on outputs: the Mac volume keys move that
   strip. One output at most has it; pressing it on another moves it there, pressing it again turns it off. Mute lit is
   white on dark; B lit is yellow; the keyboard lit is violet. Compact strips carry the same keys.

### 4.3 Drawer (opening a strip)

- **Opening:** clicking a strip header shrinks the console to a compact row. Each strip in the row keeps its name, chain
  name · plug-in count, latency, a mini meter and the M/B/L keys. The open strip has the `selected` background.
  The others take the console's header hover, since a click switches the drawer to them.
- **Closing:** Esc, or a click on the open strip in the compact row, closes it and restores the full console. There is no
  close button.
- **Drawer header:**
  - A label line: `Output · USB Audio Interface, 5/6 ▾`. Clicking it changes the device.
  - The endpoint name, 32 px bold.
  - On the right, "Latency" above the 36 px light number with a dotted underline. **Hover** shows the latency breakdown
    (chain with each plug-in, driver, buffer, device, total in samples and ms). **Click** pins it until you click
    anywhere else.
- **Under the header:** Mute and Bypass buttons, and on outputs "Volume keys" (the keyboard glyph, violet when on). Bypass on becomes a filled yellow "Bypassed" and dims the Chain section.
- **Sections:** stacked, each with a 110 px label column and a hairline on top. Which ones appear depends on the endpoint:

| Endpoint | Sections |
|---|---|
| Output | **From** (each routed input with a level fader; "Connect" in accent for unrouted ones, no plus sign) · **Chain** · **Out** · **Listen** |
| Hardware input | **Source** (segmented channel picker In 1 / In 2 / In 1+2 / In 3+4 / …, a peak meter, "Gain is set on the interface. Zero Hijack doesn't change it.") · **Chain** · **To** (routed outputs with level; "Connect" for others) |
| System | **Apps** · **Chain** (empty means just the add button) · **To** |

- **Chain section:**
  - The chain picker sits in the label column.
  - No column header: the rows start under the section line, with ms and smp on the right.
  - Each row has a check mark, the name plus vendor and format, its latency, and **⋯** (move or remove).
  - **Clicking the name opens the plug-in.** There is no Open button.
  - "+ Add plug-in" in accent text ends the list. Inside drawers it's spelled out; in console strips it's only the icon.
  - A failed plug-in is a red row with a **reload icon** (retry) and a **trash icon** (remove), and the text "Plug-in
    error". Keep it that short.
- **From and To sections:** the sends sit in two columns, filled top to bottom, each fader taking its column's width.
- **Out section:**
  - L and R meters (10 px) across the section, with a scale, peak per channel and one LUFS figure on the right.
  - A **Δ meter**: two-sided, so it can show positive and negative values. It compares peak and LUFS with what reaches
    the endpoint.
  - Under the meters: the Volume fader on the meters' width, its number large (24 px, light) in the readout column.
    Every volume number carries its unit small and faint after it, like latency's "ms": "dB", or "%" for a device's
    own volume. In a strip the number steps down in size before it would touch the peak and LUFS pair.
  - When the device is the end of the line and has a volume of its own (built-in speakers or headphone jack, Bluetooth,
    AirPlay, a display; one stereo pair), the fader **is** that volume, shown in % like macOS shows it (Bluetooth devices
    report no real dB), and the device's buttons move it. Interfaces keep a digital fader in dB.
  - With the volume keys on, the Mac's volume (keys, menu bar slider) and mute are this strip's: either one moves the
    other. A device with its own volume takes the system volume one to one; a dB fader follows the driver's curve.
- **Listen section:** always visible, never in a dropdown, so you can check something in the mix in one click. It has two
  segmented controls:
  - Stereo / Mono / Side / Left / Right;
  - Full / Lows / Low mids / Mids / Highs.
  - Anything other than Stereo · Full turns on Altered.
- **Apps section (System):** each app row has:
  - a **chevron**, accent when the app has plug-ins and grey when it has none;
  - the real app icon, its name, a fader, dB, M, and a **pin** (filled accent when pinned, an outline otherwise). A
    pinned app stays listed while it is silent; unpinning a silent app removes its row.
  - for apps with plug-ins, a summary ("2 plug-ins · 0,00 ms") under the name, so the fader keeps the row's width.
  - App faders run from −60 to +6 dB, like every other fader.
  - Clicking the chevron expands the app's plug-ins (same row style) with "+ Add plug-in".
  - "+ Pin app" in accent text ends the list. Its menu lists the apps open in the Dock, then "Other app…" (a file chooser
    in /Applications).
  - Idle apps are dimmed.
  - A footnote names apps that play outside Zero Hijack, with "How to route them".

### 4.4 Footer (26 px)

`48 kHz · 64 smp · 0 dropouts` in mono. No keyboard hints.

## 5. Menu bar window (440 px wide)

- **Header:** state lamp, scene picker, and Bypass all as an icon only (a yellow "Bypassed" pill when on).
- **Mini console:** Inputs, then Outputs. Each mini strip has its name, latency, meter, fader, volume number and an M key.
- **No strip selected:** the strips use the full height (`K-MenuBar-xgaz`).
- **Strip selected** (click its name): the strips get shorter and the strip's **chain** appears below.
  - The chain has a "Chain · Mic" label, the chain picker, and × to close.
  - Each row has a check mark, the name (click to open), latency and ⋯, plus "+ Add plug-in".
  - Clicking the name again closes it.
- **Footer:** Open Zero Hijack, Quit. No shortcut hints.

## 6. States

| State | Shape | Colour | Where it shows |
|---|---|---|---|
| Live | filled square | green `live` | the lamp only; **no word** |
| Bypassed | hollow square, or filled pill | **yellow `bypass`, used for nothing else** | Bypass all → header pill + banner "Bypassed. Every chain is off." + every B key lit + slots dimmed + latencies drop to base. One endpoint → its B key lit, "Bypassed" on its device line, slots dimmed, latency in yellow. Drawer → filled "Bypassed" button, Chain section dimmed |
| Altered | diamond | **pink `altered`** | banner "Altered. Headphones plays Mono · Lows, not what its chain really sends." with "Back to Stereo · Full"; diamond lamp and "Mono · Lows" on the strip; L key lit pink |
| Problem | red text, reload icon | red `problem` | the failed slot or row; "✕ N problem" next to the scene |
| Muted | hollow grey square | `faint` | name dimmed, "muted" on the device line, M key lit |
| Stopped | grey hollow square | — | the page becomes one recovery action. See `F-Stopped` on the Reference page: driver missing / another user / no output / driver from another version |

Colour is never the only signal: each state also has a shape and a word.

## 7. Visual tokens

**Theme:** dark only. **There is no light theme**: the code was removed (October 2026), and the app always uses the dark
window appearance. The light values on the Reference page are parked.

| Token | OKLCH | Use | JUCE `pal::` |
|---|---|---|---|
| bg | 0.22 0.003 270 | window | `bg` |
| side | 0.245 0.003 270 | header, menu bar window | `bar` |
| hover | 0.28 0.004 270 | hover, pressed, meter well | `control` |
| selected | 0.30 0.012 285 | open strip, selected row | `navOn` |
| line | 0.33 0.004 270 | section rules, control borders | `line` |
| line-2 | 0.275 0.003 270 | row and strip dividers | `panelLine` |
| text | 0.90 0.003 270 | primary text, meter fill | `text` |
| dim | 0.74 0.004 270 | secondary text | `dim` |
| faint | 0.64 0.005 270 | labels, units (≥ 4.5:1 on bg) | `faint` |
| accent | 0.74 0.11 285 | selection, check marks, add actions, plug-in chevrons | `accent` |
| live | 0.78 0.11 155 | signal lamps only | `green` |
| altered / -bg | 0.78 0.13 350 / 0.30 0.045 350 | listen modes | `altered` |
| bypass / -bg / on | 0.86 0.14 95 / 0.31 0.045 95 / 0.22 0.04 95 | bypass, and nothing else | new: `bypass`, `bypassBg`, `onBypass` |
| problem / -bg | 0.71 0.14 25 / 0.28 0.035 25 | failures | `danger`, `dangerBg` |

- **Type:**
  - **Schibsted Grotesk** for words and **Spline Sans Mono** for every number. Both are OFL and must be embedded,
    replacing Geist and Geist Mono.
  - Scale: title 32/700 · readout 36/300 mono · state 15/600 · row 14/500 · body 13/400 · label 12/500 · mono values
    11–14.
  - Sentence case everywhere. Decimal comma in Spanish, point in English.
- **Space:** a 4 pt scale. Drawer padding is 40, the section label column is 110, plug-in rows are 40, sidebar or compact
  rows are 32. Radius is 4 on controls, 6 on banners and 8 on popovers.
- **Lines:** 1 px only.
- **Meters:** the fill is the text colour, not green, with a 1 px peak tick. Over 0 dBFS the fill turns red and holds for
  2 s.
- **Icons:** 1.8–2.6 px stroke line icons:
  - × to close;
  - + to add (the icon alone in strips, "+ Add plug-in" in drawers);
  - reload to retry;
  - trash to remove;
  - ⋯ for more;
  - a chevron for app plug-ins;
  - a check mark for plug-in on/off.
- **App rows:** use the real app icons from macOS (`NSWorkspace`), never letter tiles.

## 8. Copy

- Labels are short nouns: Latency, From, To, Source, Chain, Out, Listen, Apps.
- Drop restating text: no "used only here", "Latency to ZH Mic", "Mono, to both sides", "to hear yourself", "No plug-ins",
  or explanations under empty chains.
- Errors are terse: "Plug-in error".
- No keyboard hints anywhere in the UI (no "space", "esc", "⌘…"). The shortcuts still exist; they just aren't printed.
- Every string goes into both `Source/app/strings/en.inc` and `es.inc`.

## 9. Implementation notes (JUCE)

- **Tokens:** replace `Source/ui/Look.h` `pal::` values with §7. Add the three bypass tokens. Retire `setLight()` and
  the inverted light palette while light is dropped.
- **Fonts:** swap the embedded fonts in `CMakeLists.txt` (`ZHFonts`) for Schibsted Grotesk and Spline Sans Mono
  (Regular, Medium, SemiBold, Bold; Mono Light/Regular/Medium/SemiBold).
- **Window structure:** `MainView` becomes the console plus the drawer, and `Tray` becomes the mini console. A strip is
  one reusable component in two densities: full, and compact for the row above the drawer and the menu bar.
- **Latency popover:** opens on hover, pins on click, and closes when you click elsewhere. Reuse the existing
  latency-card data (`1b-latency-card` in `--preview`).
- **Engine and driver:** see §3 (virtual input device; outputs as a list).

## 10. Open questions

- Latency alignment: should outputs playing at the same time with different latencies (Monitors A 9,33 ms vs Monitors B
  4,00 ms) be aligned per scene?
- How many strips fit before the console scrolls sideways, and how scrolling looks.
- The Stopped and first-run screens in the console layout. Today they exist only as `F-Stopped` on the Reference page.
- The settings window hasn't been redesigned in this direction yet.
