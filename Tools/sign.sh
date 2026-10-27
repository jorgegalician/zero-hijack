#!/bin/sh
# Signs Zero Hijack.app and the driver inside it, and tells the driver which app to accept.
#
#   sign.sh <app> [identity]
#
# The driver only lets an app attach if the app satisfies the code requirement stored in the driver bundle:
#     identifier "com.zerohijack.app" and certificate leaf = H"<sha1 of the signing certificate>"
# so the requirement is derived here from the certificate that signs the app. Identity: argument, then $ZH_SIGN_ID, then
# the first Apple Development identity in the keychain. Release builds use the self-made "Zero Hijack Release" identity
# (Tools/make-signing-identity.sh); its keychain is $ZH_SIGN_KEYCHAIN (default ~/.zerohijack-signing/release.keychain-db).
set -e
APP="$1"
[ -d "$APP" ] || { echo "usage: sign.sh <Zero Hijack.app> [identity]"; exit 1; }
ID="${2:-${ZH_SIGN_ID:-$(security find-identity -v -p codesigning 2>/dev/null | sed -n 's/.*"\(Apple Development[^"]*\)".*/\1/p' | head -1)}}"
KEYCHAIN_ARGS=""
if [ "$ID" = "Zero Hijack Release" ]; then
    KC="${ZH_SIGN_KEYCHAIN:-$HOME/.zerohijack-signing/release.keychain-db}"
    [ -f "$KC" ] || { echo "no release identity: run Tools/make-signing-identity.sh first"; exit 1; }
    # The keychain password is in the login keychain (made by make-signing-identity.sh); an identity from an older version has an empty one.
    KCPASS=$(security find-generic-password -a "$USER" -s "Zero Hijack signing keychain" -w 2>/dev/null || true)
    security unlock-keychain -p "$KCPASS" "$KC" >/dev/null 2>&1 || echo "WARNING: could not unlock $KC; run Tools/make-signing-identity.sh --harden if it predates random passwords"
    KEYCHAIN_ARGS="--keychain $KC"
fi
DRIVER="$APP/Contents/Resources/ZeroHijack.driver"
REQ="$DRIVER/Contents/Resources/AppRequirement.txt"
mkdir -p "$DRIVER/Contents/Resources"
if [ -n "$ID" ] && [ "$ID" != "-" ]; then
    if [ "$ID" = "Zero Hijack Release" ]; then
        SHA1=$(security find-certificate -c "$ID" -Z "$KC" | sed -n 's/^SHA-1 hash: //p' | head -1)
    else
        SHA1=$(security find-certificate -c "$ID" -Z | sed -n 's/^SHA-1 hash: //p' | head -1)
    fi
    [ -n "$SHA1" ] || { echo "cannot find the certificate of \"$ID\""; exit 1; }
    printf 'identifier "com.zerohijack.app" and certificate leaf = H"%s"\n' "$SHA1" > "$REQ"
    echo "Driver accepts: $(cat "$REQ")"
elif [ "${ZH_ALLOW_ADHOC:-}" = 1 ]; then
    # Ad hoc: there is no certificate to pin. Only for a quick local test; the pinned build is the one to install.
    printf 'identifier "com.zerohijack.app"\n' > "$REQ"
    echo "WARNING: ad hoc signature, the driver will accept any process with this identifier"
else
    echo "no signing identity found. Run Tools/make-signing-identity.sh, set ZH_SIGN_ID, or set ZH_ALLOW_ADHOC=1 for a throwaway local build."
    exit 1
fi
# Inside out: the driver first, then the app (no --deep, so each signature is made once, on purpose).
codesign --force $KEYCHAIN_ARGS --sign "${ID:--}" "$DRIVER"
codesign --force $KEYCHAIN_ARGS --sign "${ID:--}" "$APP"
codesign --verify --strict --deep "$APP"
echo "Signed with: ${ID:-ad hoc}"
