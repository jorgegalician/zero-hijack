# Saved chains and strip menus

The chain button of each strip (`<strip>: No chain`, `<strip>: Unsaved chain` or `<strip>: <name>`) opens a menu: saved chains, Save, "Save as new chain…" and "Match loudness with a Gain at the end". The route button (`System: To N outputs`, `Output 1/2: From System`) opens a menu that lists the routes.

## Sub-features
- Save the current chain under a name. Load, switch and delete saved chains. Files are written to `<data>/chains/<name>-<hash>.json`.
- Match loudness (adds a Gain).
- Route menus. For System and Main their items are informational (disabled).
- Scene menu: `Scene: <name>` in the header.

## How to get to it (user POV)
Click the chain or route text in a strip, then pick an item.

## Driving it with zhv
```sh
Z=Tools/verify/zhv
$Z click "Output 1/2: No chain"        # real click: menus close at once if the app is not frontmost
$Z read-text --window menu             # "No saved chains yet / v No chain / Save / Save as new chain... / Match loudness..."
$Z click-text "Save as new chain"      # not yet driven past this point: the name prompt that follows is unmapped
$Z key escape
```
Proof for save (to write): the chain label becomes the name, `ls <data>/chains` shows the file, and `zhv state chainName` equals it.

## Gotchas
- JUCE popup menus expose no accessibility items here. Use OCR (`read-text`, `click-text`) or the keyboard.
- `zhv press` on a menu button opens the menu only when the app is frontmost, and even then it closes before it can be read. Always use `click`.
- Painted text that is not in the accessibility tree, such as "To 1 outputs", can only be checked with `read-text` or a `shot`.
