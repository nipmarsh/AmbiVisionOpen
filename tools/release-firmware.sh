#!/bin/sh
# Produces a signed firmware release for device updates.
# Usage: sh tools/release-firmware.sh [output folder]   (default firmware/release)
# New release: raise the build number first with tools/bump-build.sh (this script never edits the sources).
# It stops when ambivision_<BUILD> already exists in the output folder (the device only installs a higher
# build); AMBI_KEEP_BUILD=1 rebuilds the same number anyway.
# Result: firmware/release/ambivision-<version>-<build>.ambi, to install from the remote
# (Settings > Install an update...). The folder can also be served over HTTP and set as UPDATE_URL.
#
# Signing key: ~/.ambi-keys/update_key.pem (created on first run, OUTSIDE the repository).
# The public key (update_pub.pem) is installed on the device by tools/make-armbian-sd.sh: an image built with
# another key refuses your updates (and the other way round).
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/firmware/release}"
KEYS="$HOME/.ambi-keys"
mkdir -p "$KEYS" "$OUT"
chmod 700 "$KEYS"
if [ ! -f "$KEYS/update_key.pem" ]; then
    openssl genrsa -out "$KEYS/update_key.pem" 3072 2>/dev/null
    chmod 600 "$KEYS/update_key.pem"
    echo "New signing key: $KEYS/update_key.pem (back it up, never publish it)"
fi
openssl rsa -in "$KEYS/update_key.pem" -pubout -out "$KEYS/update_pub.pem" 2>/dev/null
sha256() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi; }

UPD="$ROOT/firmware/src/updater.h"
BUILD=$(sed -n 's/.*int BUILD = \([0-9]*\);.*/\1/p' "$UPD")
[ -n "$BUILD" ] || { echo "Updater::BUILD not found in $UPD" >&2; exit 1; }
if [ -e "$OUT/ambivision_$BUILD" ] && [ "${AMBI_KEEP_BUILD:-0}" != 1 ]; then
    echo "Build $BUILD is already released in $OUT: run tools/bump-build.sh first" >&2
    echo "(or AMBI_KEEP_BUILD=1 to rebuild build $BUILD; a device already on it will not install it)" >&2
    exit 1
fi
VERSION=$(sed -n 's/^static constexpr char VERSION\[\] = "\([^"]*\)".*/\1/p' "$ROOT/firmware/src/app.cpp")
sh "$ROOT/tools/build-firmware.sh" >/dev/null
F="ambivision_$BUILD"
cp "$ROOT/firmware/build/ambivision" "$OUT/$F"
openssl dgst -sha256 -sign "$KEYS/update_key.pem" -out "$OUT/$F.sig" "$OUT/$F"
SHA=$(sha256 "$OUT/$F" | cut -d' ' -f1)
openssl dgst -sha256 -verify "$KEYS/update_pub.pem" -signature "$OUT/$F.sig" "$OUT/$F" >/dev/null
# Matter bridge of the same build (integrations/matter, one JavaScript file), signed the same way; the device
# installs it next to the binary. AMBI_NO_MATTER=1 leaves it out.
M="ambi-matter_$BUILD.mjs"
MATTER_JSON=""
if [ "${AMBI_NO_MATTER:-0}" != 1 ]; then
    sh "$ROOT/tools/build-matter.sh" "$OUT/$M" >/dev/null
    openssl dgst -sha256 -sign "$KEYS/update_key.pem" -out "$OUT/$M.sig" "$OUT/$M"
    openssl dgst -sha256 -verify "$KEYS/update_pub.pem" -signature "$OUT/$M.sig" "$OUT/$M" >/dev/null
    MATTER_JSON=$(printf ', "matter": {"file": "%s", "sha256": "%s"}' "$M" "$(sha256 "$OUT/$M" | cut -d' ' -f1)")
fi
# The remote served by the box (http://ambivision.local), signed the same way
W="ambi-web_$BUILD.mjs"
sh "$ROOT/tools/build-web.sh" "$OUT/$W" >/dev/null
openssl dgst -sha256 -sign "$KEYS/update_key.pem" -out "$OUT/$W.sig" "$OUT/$W"
openssl dgst -sha256 -verify "$KEYS/update_pub.pem" -signature "$OUT/$W.sig" "$OUT/$W" >/dev/null
WEB_JSON=$(printf ', "web": {"file": "%s", "sha256": "%s"}' "$W" "$(sha256 "$OUT/$W" | cut -d' ' -f1)")
printf '{"build": %s, "version": "%s", "file": "%s", "sha256": "%s"%s%s}\n' "$BUILD" "$VERSION" "$F" "$SHA" "$MATTER_JSON" "$WEB_JSON" > "$OUT/latest.json"
# Single file for the remote: ustar tar without macOS attributes
PKG="ambivision-$VERSION-$BUILD.ambi"
if [ -n "$MATTER_JSON" ]; then
    (cd "$OUT" && COPYFILE_DISABLE=1 tar --format ustar -cf "$PKG" latest.json "$F" "$F.sig" "$M" "$M.sig" "$W" "$W.sig")
else
    (cd "$OUT" && COPYFILE_DISABLE=1 tar --format ustar -cf "$PKG" latest.json "$F" "$F.sig" "$W" "$W.sig")
fi
echo "Version $VERSION (build $BUILD) ready in $OUT:"
ls -l "$OUT"
echo "File to install from the remote: $OUT/$PKG"
