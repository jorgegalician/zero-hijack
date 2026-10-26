#!/bin/sh
# Creates the free, self-made code-signing identity "Zero Hijack Release" in its own keychain.
#
# It is not an Apple certificate: Gatekeeper does not trust it (users get past that once with "Open Anyway"). What it gives is
# a signature that stays the same from release to release, so macOS keeps the privacy permissions the user granted, and the
# driver has a certificate to pin the app to (see Tools/sign.sh).
#
# THE PRIVATE KEY IS THE IDENTITY. Back up ~/.zerohijack-signing/ somewhere safe: if it is lost, the next release is signed by
# a different identity, macOS asks for permissions again and old drivers refuse the new app.
set -e
DIR="${ZH_SIGN_DIR:-$HOME/.zerohijack-signing}"
KC="$DIR/release.keychain-db"
NAME="Zero Hijack Release"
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
security create-keychain -p "" "$KC"
security set-keychain-settings "$KC"          # never auto-lock
security unlock-keychain -p "" "$KC"
security import identity.p12 -k "$KC" -P "$PASS" -T /usr/bin/codesign -T /usr/bin/security >/dev/null
security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "" "$KC" >/dev/null
rm -f key.pem openssl.cnf   # the key now lives in the keychain (and, with its password, in identity.p12)
echo "$PASS" > identity.p12.password; chmod 600 identity.p12 identity.p12.password
echo "Created \"$NAME\" in $KC"
security find-certificate -c "$NAME" -Z "$KC" | sed -n 's/^SHA-1 hash: /SHA-1: /p'
cat <<MSG

Two things to do by hand, once:
  1. Let codesign use it. macOS only offers an identity for signing when it is trusted for code signing, which needs your
     password (this script does not change your trust settings by itself). Run:
         security add-trusted-cert -p codeSign -k "$KC" "$DIR/cert.pem"
  2. Back up $DIR (identity.p12 and identity.p12.password) somewhere safe.
Then:  ZH_SIGN_ID="Zero Hijack Release" sh Tools/release.sh
MSG
