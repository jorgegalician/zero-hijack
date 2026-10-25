#!/bin/sh
# Installs the Zero Hijack menu-bar app into /Applications and launches it.
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)/build/ZeroHijackApp_artefacts/Release/Zero Hijack.app"
[ -d "$SRC" ] || { echo "compila primero: cmake --build build --config Release --target ZeroHijackApp"; exit 1; }
osascript -e 'tell application "Zero Hijack" to quit' >/dev/null 2>&1 || true
sleep 1
rm -rf "/Applications/Zero Hijack.app"
cp -R "$SRC" "/Applications/Zero Hijack.app"
codesign --force --deep --sign - "/Applications/Zero Hijack.app"
open "/Applications/Zero Hijack.app"
echo "Instalada en /Applications. Actívala para el arranque con el sistema desde la ventana."
