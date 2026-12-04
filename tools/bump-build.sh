#!/bin/sh
# Raises the firmware build number (Updater::BUILD in firmware/src/updater.h) by one and commits it as
# "Firmware build <n>". The device only installs a build higher than its own: run this before
# tools/release-firmware.sh for each new release.
# Usage: sh tools/bump-build.sh [--no-commit]
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UPD="$ROOT/firmware/src/updater.h"
COMMIT=1
[ "${1:-}" = --no-commit ] && COMMIT=0

BUILD=$(sed -n 's/.*int BUILD = \([0-9]*\);.*/\1/p' "$UPD")
[ -n "$BUILD" ] || { echo "Updater::BUILD not found in $UPD" >&2; exit 1; }
if [ "$COMMIT" = 1 ] && ! git -C "$ROOT" diff --quiet -- "$UPD"; then
    echo "$UPD has uncommitted changes: commit or revert them first" >&2
    exit 1
fi
NEXT=$((BUILD + 1))
sed "s/int BUILD = $BUILD;/int BUILD = $NEXT;/" "$UPD" > "$UPD.tmp" && mv "$UPD.tmp" "$UPD"
grep -q "int BUILD = $NEXT;" "$UPD" || { echo "Could not set BUILD = $NEXT in $UPD" >&2; exit 1; }
echo "Build number: $BUILD -> $NEXT"
if [ "$COMMIT" = 1 ]; then
    # only this file goes into the commit, whatever else is staged
    git -C "$ROOT" commit -q -m "Firmware build $NEXT" -- "$UPD"
    echo "Committed: $(git -C "$ROOT" log --oneline -1)"
fi
