#!/bin/sh
# Installs the Zero Hijack menu-bar app into /Applications and launches it. Local development use; releases are
# built by Tools/release.sh.
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)/build/ZeroHijackApp_artefacts/Release/Zero Hijack.app"
[ -d "$SRC" ] || { echo "build first: cmake --build build --config Release --target ZeroHijackApp"; exit 1; }
osascript -e 'tell application "Zero Hijack" to quit' >/dev/null 2>&1 || true
# Terminate it for real or the old build keeps running (SIGTERM is a normal quit: the system output goes back).
pkill -TERM -f "/Zero Hijack.app/Contents/MacOS/Zero Hijack" >/dev/null 2>&1 || true
for _ in 1 2 3 4 5 6 7 8 9 10; do pgrep -f "/Zero Hijack.app/Contents/MacOS/Zero Hijack" >/dev/null 2>&1 || break; sleep 0.5; done
# An app installed by the .pkg belongs to root and a user cannot delete it: ask for the administrator password then.
if ! rm -rf "/Applications/Zero Hijack.app" 2>/dev/null; then
    osascript -e 'do shell script "rm -rf \"/Applications/Zero Hijack.app\"" with administrator privileges'
fi
cp -R "$SRC" "/Applications/Zero Hijack.app"
# A stable identity keeps macOS privacy permissions (Documents, microphone…) across rebuilds; ad hoc signatures change
# with every build, so macOS would ask again each time. ZH_SIGN_ID overrides the choice.
"$(dirname "$0")/sign.sh" "/Applications/Zero Hijack.app"
open "/Applications/Zero Hijack.app"
echo "Installed in /Applications. If the driver is missing or outdated the app offers to install it (or: sh Tools/install-driver.sh)."
