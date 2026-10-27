#!/bin/sh
# Creates the free, self-made code-signing identity "Zero Hijack Release" in its own keychain.
#
# It is not an Apple certificate: Gatekeeper does not trust it (users get past that once with "Open Anyway"). What it gives is
# a signature that stays the same from release to release, so macOS keeps the privacy permissions the user granted, and the
# driver has a certificate to pin the app to (see Tools/sign.sh).
#
# THE PRIVATE KEY IS THE IDENTITY. It is the driver's root of trust: whoever holds it can sign an app the driver accepts.
# So the keychain has a random password and the .p12 has another; both live in your login keychain (Keychain Access, items
# "Zero Hijack signing keychain" and "Zero Hijack signing p12"), never in a file next to the key. Back up
# ~/.zerohijack-signing/identity.p12 AND those two passwords somewhere safe, and keep the folder out of Time Machine and
# synced folders: if the key is lost, the next release is signed by a different identity, macOS asks for permissions again
# and old drivers refuse the new app.
#
#   make-signing-identity.sh            create the identity
#   make-signing-identity.sh --harden   give an identity made by an earlier version (empty keychain password, password file
#                                       beside the .p12) random passwords kept in the login keychain
set -e
DIR="${ZH_SIGN_DIR:-$HOME/.zerohijack-signing}"
KC="$DIR/release.keychain-db"
NAME="Zero Hijack Release"
KC_ITEM="Zero Hijack signing keychain"
P12_ITEM="Zero Hijack signing p12"
if [ "$1" = "--harden" ]; then
    [ -f "$KC" ] || { echo "no signing keychain at $KC"; exit 1; }
    OLD=$(security find-generic-password -a "$USER" -s "$KC_ITEM" -w 2>/dev/null || true)
    security lock-keychain "$KC" >/dev/null 2>&1 || true
    if ! security unlock-keychain -p "$OLD" "$KC" >/dev/null 2>&1; then
        OLD=""   # no stored password that fits: an identity from an earlier version has an empty one
        security unlock-keychain -p "$OLD" "$KC" >/dev/null 2>&1 || { echo "cannot unlock $KC with the stored or the empty password"; exit 1; }
    fi
    NEWPASS=$(/usr/bin/openssl rand -hex 16)
    security set-keychain-password -o "$OLD" -p "$NEWPASS" "$KC"
    security add-generic-password -U -a "$USER" -s "$KC_ITEM" -w "$NEWPASS"
    security set-keychain-settings -t 3600 "$KC"   # locks again after an hour idle; sign.sh unlocks it each time
    if [ -f "$DIR/identity.p12.password" ]; then
        security add-generic-password -U -a "$USER" -s "$P12_ITEM" -w "$(cat "$DIR/identity.p12.password")"
        rm -P "$DIR/identity.p12.password" 2>/dev/null || rm -f "$DIR/identity.p12.password"
    fi
    echo "Done: the keychain password and the .p12 password are in your login keychain; the password file is gone."
    exit 0
fi
if [ -f "$KC" ] && security find-certificate -c "$NAME" "$KC" >/dev/null 2>&1; then
    echo "The identity already exists in $KC"
    security find-certificate -c "$NAME" -Z "$KC" | sed -n 's/^SHA-1 hash: /SHA-1: /p'
    exit 0
fi
mkdir -p "$DIR"; chmod 700 "$DIR"
cd "$DIR"
cat > openssl.cnf <<CNF
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = $NAME
[ext]
basicConstraints = critical,CA:false
keyUsage = critical,digitalSignature
extendedKeyUsage = critical,codeSigning
subjectKeyIdentifier = hash
CNF
/usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -keyout key.pem -out cert.pem -days 9125 -config openssl.cnf
PASS=$(/usr/bin/openssl rand -hex 12)
/usr/bin/openssl pkcs12 -export -inkey key.pem -in cert.pem -name "$NAME" -out identity.p12 -passout "pass:$PASS"
KCPASS=$(/usr/bin/openssl rand -hex 16)
security create-keychain -p "$KCPASS" "$KC"
security set-keychain-settings -t 3600 "$KC"   # locks after an hour idle; sign.sh unlocks it each time
security unlock-keychain -p "$KCPASS" "$KC"
security import identity.p12 -k "$KC" -P "$PASS" -T /usr/bin/codesign -T /usr/bin/security >/dev/null
security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$KCPASS" "$KC" >/dev/null
rm -f key.pem openssl.cnf   # the key now lives in the keychain (and, with its password, in identity.p12)
# Both passwords go to the login keychain, not to a file beside the key.
security add-generic-password -U -a "$USER" -s "$KC_ITEM" -w "$KCPASS"
security add-generic-password -U -a "$USER" -s "$P12_ITEM" -w "$PASS"
chmod 600 identity.p12
echo "Created \"$NAME\" in $KC"
security find-certificate -c "$NAME" -Z "$KC" | sed -n 's/^SHA-1 hash: /SHA-1: /p'
cat <<MSG

Two things to do by hand, once:
  1. Let codesign use it. macOS only offers an identity for signing when it is trusted for code signing, which needs your
     password (this script does not change your trust settings by itself). Run:
         security add-trusted-cert -p codeSign -k "$KC" "$DIR/cert.pem"
  2. Back up $DIR/identity.p12 and the two passwords (Keychain Access, login keychain: \"$KC_ITEM\", \"$P12_ITEM\") somewhere safe.
Then:  ZH_SIGN_ID="Zero Hijack Release" sh Tools/release.sh
MSG
