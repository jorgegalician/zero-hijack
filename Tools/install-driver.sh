#!/bin/sh
# Installs the Zero Hijack virtual device. Needs sudo; restarts coreaudiod, which cuts all audio for a second.
set -e
SRC="${1:-$(dirname "$0")/../build/Release/ZeroHijack.driver}"
DST=/Library/Audio/Plug-Ins/HAL/ZeroHijack.driver
[ -d "$SRC" ] || { echo "no encuentro $SRC (compila primero)"; exit 1; }
codesign --force --sign - "$SRC"
sudo rm -rf "$DST"
sudo cp -R "$SRC" "$DST"
sudo chown -R root:wheel "$DST"
sudo killall coreaudiod || true
sleep 3
# launchd sometimes misses the driver's Mach service on the first restart; once more fixes it.
if ! launchctl print system/com.zerohijack.driver >/dev/null 2>&1; then
    sudo killall coreaudiod || true
    sleep 3
fi
if system_profiler SPAudioDataType 2>/dev/null | grep -q "Zero Hijack"; then
    echo "Zero Hijack instalado y visible para el sistema."
else
    echo "Instalado, pero el sistema todavía no lista el dispositivo; revisa: log show --last 2m --predicate 'process == \"coreaudiod\"' | grep -i hijack"
fi
