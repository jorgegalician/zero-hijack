#!/bin/sh
# Builds the unsigned installer package: the app into /Applications and the driver into the HAL plug-in folder.
#
#   build-pkg.sh <signed Zero Hijack.app> <version> <output.pkg>
#
# The package is not signed or notarized (no Apple Developer Program): the user gets past Gatekeeper once, by hand, with
# System Settings › Privacy & Security › "Open Anyway" (docs/FIRST-INSTALL.md). Files an installer places carry no
# quarantine flag, so that is the only prompt.
set -e
APP="$1"; VERSION="$2"; OUT="$3"
[ -d "$APP" ] && [ -n "$VERSION" ] && [ -n "$OUT" ] || { echo "usage: build-pkg.sh <app> <version> <output.pkg>"; exit 1; }
HERE="$(cd "$(dirname "$0")" && pwd)"
W="$(mktemp -d /private/var/tmp/zh-pkg.XXXXXX)"
trap 'rm -rf "$W"' EXIT

mkdir -p "$W/app/Applications" "$W/driver/Library/Audio/Plug-Ins/HAL" "$W/scripts" "$W/res"
ditto --noextattr --noqtn "$APP" "$W/app/Applications/Zero Hijack.app"
# The same driver bundle that travels inside the app (it carries the requirement that pins the app's certificate).
ditto --noextattr --noqtn "$APP/Contents/Resources/ZeroHijack.driver" "$W/driver/Library/Audio/Plug-Ins/HAL/ZeroHijack.driver"
cp "$HERE/scripts/postinstall" "$W/scripts/postinstall"
chmod 755 "$W/scripts/postinstall"

pkgbuild --root "$W/driver" --identifier com.zerohijack.driver.pkg --version "$VERSION" \
         --scripts "$W/scripts" --install-location / "$W/driver.pkg"
pkgbuild --root "$W/app" --identifier com.zerohijack.app.pkg --version "$VERSION" \
         --install-location / --component-plist "$HERE/app-component.plist" "$W/app.pkg"

sed "s/@VERSION@/$VERSION/g" "$HERE/distribution.xml" > "$W/distribution.xml"
cp "$HERE/resources/"*.html "$W/res/" 2>/dev/null || true
productbuild --distribution "$W/distribution.xml" --resources "$W/res" --package-path "$W" "$OUT"
echo "Built $OUT"
