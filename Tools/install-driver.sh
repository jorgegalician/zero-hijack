#!/bin/sh
# Installs the Zero Hijack virtual device from the installed app (the same copy Settings › Advanced installs).
# Needs sudo; restarts coreaudiod, which cuts all audio for a second.
set -e
SRC="${1:-/Applications/Zero Hijack.app/Contents/Resources/ZeroHijack.driver}"
DST=/Library/Audio/Plug-Ins/HAL/ZeroHijack.driver
[ -d "$SRC" ] || { echo "cannot find $SRC (install the app first: sh Tools/install-app.sh)"; exit 1; }
[ -f "$SRC/Contents/Resources/AppRequirement.txt" ] || { echo "the driver has no AppRequirement.txt: sign the app with Tools/sign.sh"; exit 1; }
codesign --verify --strict "$SRC"
T=$(sudo mktemp -d /private/var/tmp/zerohijack.XXXXXX)
sudo ditto "$SRC" "$T/ZeroHijack.driver"
sudo rm -rf "$DST"
sudo mv "$T/ZeroHijack.driver" "$DST"
sudo rmdir "$T"
sudo chown -R root:wheel "$DST"
sudo chmod -R go-w "$DST"
sudo killall coreaudiod || true
sleep 3
# launchd sometimes misses the driver's Mach service on the first restart; once more fixes it.
if ! launchctl print system 2>/dev/null | grep -q "\"com.zerohijack.driver\""; then
    sudo killall coreaudiod || true
    sleep 3
fi
if launchctl print system 2>/dev/null | grep -q "\"com.zerohijack.driver\""; then
    echo "Zero Hijack driver installed; its Mach service is registered."
else
    echo "Installed, but the system has not registered the driver's service; check: log show --last 2m --predicate 'process == \"coreaudiod\"' | grep -i hijack"
fi
