#!/bin/sh
# Installs the Zero Hijack virtual device from the installed app (the same copy Settings › Advanced installs).
# Needs sudo; restarts coreaudiod, which cuts all audio for a second.
set -e
SRC="${1:-/Applications/Zero Hijack.app/Contents/Resources/ZeroHijack.driver}"   # optional 2nd argument: the app
DST=/Library/Audio/Plug-Ins/HAL/ZeroHijack.driver
[ -d "$SRC" ] || { echo "cannot find $SRC (install the app first: sh Tools/install-app.sh)"; exit 1; }
[ -f "$SRC/Contents/Resources/AppRequirement.txt" ] || { echo "the driver has no AppRequirement.txt: sign the app with Tools/sign.sh"; exit 1; }
# The driver runs inside coreaudiod as root: it must be signed by the same certificate as the app, not merely be a validly
# signed bundle (an ad-hoc copy passes a plain `codesign --verify`).
APP="${2:-/Applications/Zero Hijack.app}"
codesign --verify --strict --deep "$APP" || { echo "the app is not validly signed: $APP"; exit 1; }
CERTDIR=$(mktemp -d)
trap 'rm -rf "$CERTDIR"' EXIT
(cd "$CERTDIR" && codesign -d --extract-certificates=cert "$APP" >/dev/null 2>&1) || true
if [ -f "$CERTDIR/cert0" ]; then
    LEAF=$(shasum -a 1 "$CERTDIR/cert0" | cut -d' ' -f1)
    codesign --verify --strict -R "=identifier \"com.zerohijack.driver\" and certificate leaf = H\"$LEAF\"" "$SRC" \
        || { echo "the driver is not signed by the same certificate as the app: refusing to install it"; exit 1; }
elif [ "${ZH_ALLOW_ADHOC:-}" = 1 ]; then
    echo "WARNING: the app is ad hoc signed; only the driver's integrity is checked"
    codesign --verify --strict "$SRC"
else
    echo "the app has no signing certificate (ad hoc). Sign it with Tools/sign.sh, or set ZH_ALLOW_ADHOC=1 for a local test."
    exit 1
fi
T=$(sudo mktemp -d /private/var/tmp/zerohijack.XXXXXX)
sudo ditto "$SRC" "$T/ZeroHijack.driver"
sudo mkdir -p "$(dirname "$DST")"   # a fresh macOS install can lack it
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
