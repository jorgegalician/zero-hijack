#!/bin/sh
# Builds a release: build, sign with the release identity, package, checksum, write the version file.
#
#   ZH_DOWNLOAD_BASE=https://example.com/zero-hijack sh Tools/release.sh
#
# Output in dist/:  ZeroHijack-<version>.pkg, ZeroHijack-<version>.pkg.sha256, latest.json
# Publish the three files at ZH_DOWNLOAD_BASE (a GitHub Releases page of a binaries-only repository works). The app's
# update check reads latest.json (build with -DZH_UPDATE_URL=<base>/latest.json).
#
# The identity: ZH_SIGN_ID (default "Zero Hijack Release", see Tools/make-signing-identity.sh).
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
export PATH="/opt/homebrew/bin:$PATH"
VERSION="$(sed -n 's/^set(ZH_VERSION \(.*\))/\1/p' CMakeLists.txt)"
ID="${ZH_SIGN_ID:-Zero Hijack Release}"
BASE="${ZH_DOWNLOAD_BASE:?set ZH_DOWNLOAD_BASE to the URL the files will be published at}"
DIST="$ROOT/dist"
BUILD="$ROOT/build-release"
rm -rf "$DIST"; mkdir -p "$DIST"

# The certificate's hash goes into the build, so the driver knows which app to accept even before signing.
if [ "$ID" = "Zero Hijack Release" ]; then
    KC="${ZH_SIGN_KEYCHAIN:-$HOME/.zerohijack-signing/release.keychain-db}"
    SHA1="$(security find-certificate -c "$ID" -Z "$KC" | sed -n 's/^SHA-1 hash: //p' | head -1)"
else
    SHA1="$(security find-certificate -c "$ID" -Z | sed -n 's/^SHA-1 hash: //p' | head -1)"
fi
[ -n "$SHA1" ] || { echo "no certificate for \"$ID\""; exit 1; }

cmake -S . -B "$BUILD" -G Xcode -DZH_APP_CERT_SHA1="$SHA1" -DZH_UPDATE_URL="$BASE/latest.json" ${ZH_SUPPORT_URL:+-DZH_SUPPORT_URL="$ZH_SUPPORT_URL"}
cmake --build "$BUILD" --config Release --target ZeroHijackApp
APP="$DIST/Zero Hijack.app"
ditto "$BUILD/ZeroHijackApp_artefacts/Release/Zero Hijack.app" "$APP"
sh Tools/sign.sh "$APP" "$ID"

# The signature must be the same for every release: that is what keeps users' permissions and the driver's pin valid.
codesign -dr - "$APP" 2>&1 | sed -n 's/^designated => //p' > "$DIST/designated-requirement.txt"
echo "Designated requirement: $(cat "$DIST/designated-requirement.txt")"

PKG="$DIST/ZeroHijack-$VERSION.pkg"
sh Tools/pkg/build-pkg.sh "$APP" "$VERSION" "$PKG"
HASH="$(shasum -a 256 "$PKG" | cut -d' ' -f1)"
echo "$HASH  $(basename "$PKG")" > "$PKG.sha256"

NOTES="$(cat "docs/release-notes/$VERSION.md" 2>/dev/null || echo "")"
python3 - "$VERSION" "$BASE/$(basename "$PKG")" "$HASH" "$NOTES" > "$DIST/latest.json" <<'PY'
import json, sys
version, url, sha, notes = sys.argv[1:5]
print(json.dumps({"version": version, "url": url, "sha256": sha, "notes": notes}, indent=2))
PY
rm -rf "$APP"
echo "Done: $DIST"
ls -l "$DIST"
