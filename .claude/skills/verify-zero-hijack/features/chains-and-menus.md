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
$Z press "Add plug-in: System"; $Z press "Add Gain"; $Z expect "System: Gain" --checked
$Z menu "System: Unsaved chain"                  # "No chain", "Save as new chain…", "Match loudness with a Gain at the end"
$Z press "Save as new chain…" --role menuitem
$Z type "Room S"; $Z key return
$Z expect "System: Room S"; ls "$($Z status | awk '/^data/{print $2}')/chains"   # Room S-<hash>.json
$Z expect-state systemChain '"Room S"'
$Z restart; $Z expect "System: Room S"; $Z expect "System: Gain" --checked
```
Driven 2026-11-02 for System. Output and input strips use the same menu. Not yet driven: loading a saved chain into another strip, the main output's chain list, scenes.

## Gotchas
- Menus need the app frontmost: use `zhv menu`, not `press`. Disabled items are not `MenuItem`s; `read-text --window menu` shows them.
- The name dialog's field is not in the accessibility tree, but it has focus: type, then return.
- Painted text that is not in the accessibility tree, such as "To 1 outputs", can only be checked with `read-text` or a `shot`.
