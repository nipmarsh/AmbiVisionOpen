#!/bin/sh
# Produces a signed firmware release for device updates.
# Usage: sh tools/release-firmware.sh [output folder]   (default firmware/release)
# The build number goes up by itself: when ambivision_<BUILD> already exists in the output folder,
# Updater::BUILD (firmware/src/updater.h) is increased before building (commit it afterwards).
# AMBI_KEEP_BUILD=1 rebuilds the same number instead (the device only installs a higher one).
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
    NEXT=$((BUILD + 1))
    sed "s/int BUILD = $BUILD;/int BUILD = $NEXT;/" "$UPD" > "$UPD.tmp" && mv "$UPD.tmp" "$UPD"
    grep -q "int BUILD = $NEXT;" "$UPD" || { echo "Could not set BUILD = $NEXT in $UPD" >&2; exit 1; }
    echo "Build $BUILD already released: build number set to $NEXT ($UPD)"
    BUILD=$NEXT
fi
VERSION=$(sed -n 's/^static constexpr char VERSION\[\] = "\([^"]*\)".*/\1/p' "$ROOT/firmware/src/app.cpp")
sh "$ROOT/tools/build-firmware.sh" >/dev/null
F="ambivision_$BUILD"
cp "$ROOT/firmware/build/ambivision" "$OUT/$F"
openssl dgst -sha256 -sign "$KEYS/update_key.pem" -out "$OUT/$F.sig" "$OUT/$F"
SHA=$(sha256 "$OUT/$F" | cut -d' ' -f1)
printf '{"build": %s, "version": "%s", "file": "%s", "sha256": "%s"}\n' "$BUILD" "$VERSION" "$F" "$SHA" > "$OUT/latest.json"
openssl dgst -sha256 -verify "$KEYS/update_pub.pem" -signature "$OUT/$F.sig" "$OUT/$F" >/dev/null
# Single file for the remote: ustar tar without macOS attributes
PKG="ambivision-$VERSION-$BUILD.ambi"
(cd "$OUT" && COPYFILE_DISABLE=1 tar --format ustar -cf "$PKG" latest.json "$F" "$F.sig")
echo "Version $VERSION (build $BUILD) ready in $OUT:"
ls -l "$OUT"
echo "File to install from the remote: $OUT/$PKG"
if ! git -C "$ROOT" diff --quiet -- firmware/src/updater.h 2>/dev/null; then
    echo "Build number changed: commit firmware/src/updater.h (\"Firmware build $BUILD\")."
fi
