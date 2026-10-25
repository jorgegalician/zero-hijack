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
codesign --force --deep --sign - "/Applications/Zero Hijack.app"
open "/Applications/Zero Hijack.app"
echo "Instalada en /Applications. Actívala para el arranque con el sistema desde la ventana."
