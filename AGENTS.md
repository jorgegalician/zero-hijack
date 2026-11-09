## Design Context

**Master design direction: `docs/DESIGN.md`** (approved 2026-10-29). It and its canvas page win over anything below or in
older docs. Read it before any UI work.

### Users
Technical Mac users of two kinds:
- **Listeners** running headphone or room correction. They set a chain up once and then mostly glance at the menu bar.
- **Home-studio people** who want their DAW-style plug-in chains on everything the Mac plays, often on several outputs
  at once (two pairs of monitors with different corrections, headphones, an analyzer), plus a processed mic for calls.

Both use it while listening, often on headphones, often in the evening. The jobs:
- trust that sound flows and never goes silent;
- see every input and output at a glance;
- edit one endpoint's chain;
- switch scenes;
- bypass or solo-listen quickly.

### Brand Personality
**Minimal, exact, calm.** It's simple and quiet, close to Notion in restraint, with the precision of an instrument: grey
surfaces, hairlines, numbers set like a spec sheet. It says nothing when all is well and is unmistakable when something
is off. The copy is short and literal, in English and Spanish; there are no keyboard hints or explanatory sentences
on screen.

### Aesthetic Direction
- **Layout:** a console of channel strips (every input and output is a strip) with a drawer that opens the endpoint's
  full page.
- **Look:** "Datasheet", softened toward Notion: a dark grey surface (not black) and soft white text, with 1 px hairlines
  instead of panels.
- **Type:** Schibsted Grotesk for words, Spline Sans Mono for numbers.
- **Colour has fixed meanings:**
  - violet accent: selection, add actions, check marks;
  - green: signal lamps;
  - **yellow: bypass and nothing else**;
  - pink: altered listening;
  - red: problems.
- **Theme:** dark only. There is no light theme; its code was removed.
- **Anti-references:** skeuomorphic plug-in UIs, neon-on-black "audio app" clichés, cards inside cards, generic
  dashboards.

### Constraints
- Native JUCE 8 app (C++). Everything is drawn in `Source/ui/Look.*` and the views. Fonts are embeddable OFL TTFs.
- English and Spanish; Spanish runs about 30% longer.
- Numbers use the locale's decimal separator.
- WCAG AA contrast.
- State is never shown by colour alone: there is always a shape or a word too.
- VoiceOver names for icon-only buttons.
- Motion only for state changes. Respect Reduce Motion.
- `Zero Hijack --preview <dir>` renders every window for checking.
- To prove behaviour in the running app, use the `verify-zero-hijack` skill (`Tools/verify/zhv`). It needs accessibility titles on every
  control, so a new custom-drawn control needs a VoiceOver title.

### Design Principles
1. **Quiet when fine, loud when not.** There's no word for the normal state, only a lamp. Every other state has its own
   colour, shape and word.
2. **One model for inputs and outputs.** Each endpoint has a route, an optional chain and a level, drawn the same way.
3. **Everything at a glance, detail on demand.** The console shows all; the drawer shows one.
4. **Numbers are first-class.** Monospace with same-width digits, units, and a meaning on hover.
5. **Hairlines, not boxes; icons, not chatter.**
