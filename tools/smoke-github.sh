#!/bin/sh
# Updates from GitHub, end to end: the ARM firmware (firmware/build/ambivision, from tools/build-firmware.sh) and the
# one-file web remote run in emulated armhf Debian, next to a fake GitHub (tools/smoke-github.mjs lists the cases).
# Usage: sh tools/smoke-github.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ -x "$ROOT/firmware/build/ambivision" ] || { echo "build the firmware first: sh tools/build-firmware.sh" >&2; exit 1; }
# under the home folder: the only one colima mounts
TMP="$(mktemp -d "$ROOT/firmware/build/smoke-github.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
sh "$ROOT/tools/build-web.sh" "$TMP/ambi-web_1.mjs" >/dev/null
PIDS=""
for c in idle badsig; do
    docker run --rm --platform linux/arm/v7 -v "$ROOT:/r:ro" -v "$TMP:/t:ro" node:20-slim sh -c '
        command -v openssl >/dev/null || { apt-get -qq update && apt-get -qq install -y openssl; } >/dev/null 2>&1
        mkdir -p /tmp/rt /tmp/web
        node /r/tools/smoke-github.mjs '"$c"' /tmp/rt || { tail -20 /tmp/ambi.log /tmp/web.log; exit 1; }' &
    PIDS="$PIDS $!"
done
R=0
for p in $PIDS; do wait "$p" || R=1; done
exit $R
