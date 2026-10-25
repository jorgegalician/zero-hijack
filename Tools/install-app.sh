#!/bin/sh
# Installs the Zero Hijack menu-bar app into /Applications and launches it.
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)/build/ZeroHijackApp_artefacts/Release/Zero Hijack.app"
[ -d "$SRC" ] || { echo "compila primero: cmake --build build --config Release --target ZeroHijackApp"; exit 1; }
osascript -e 'tell application "Zero Hijack" to quit' >/dev/null 2>&1 || true
# The app only hides on Quit (it lives in the menu bar), so terminate it for real or the old build keeps running.
pkill -TERM -f "/Zero Hijack.app/Contents/MacOS/Zero Hijack" >/dev/null 2>&1 || true
for _ in 1 2 3 4 5 6 7 8 9 10; do pgrep -f "/Zero Hijack.app/Contents/MacOS/Zero Hijack" >/dev/null 2>&1 || break; sleep 0.5; done
rm -rf "/Applications/Zero Hijack.app"
cp -R "$SRC" "/Applications/Zero Hijack.app"
# A stable identity keeps macOS privacy permissions (Documents, microphone…) across rebuilds; ad hoc signatures
# change with every build, so macOS would ask again each time. ZH_SIGN_ID overrides the choice.
ID="${ZH_SIGN_ID:-$(security find-identity -v -p codesigning 2>/dev/null | sed -n 's/.*"\(Apple Development[^"]*\)".*/\1/p' | head -1)}"
codesign --force --deep --sign "${ID:--}" "/Applications/Zero Hijack.app"
[ -n "$ID" ] && echo "Firmada con: $ID" || echo "Firmada ad hoc (macOS volverá a pedir permisos tras cada instalación)"
open "/Applications/Zero Hijack.app"
echo "Instalada en /Applications. Actívala para el arranque con el sistema desde la ventana."
