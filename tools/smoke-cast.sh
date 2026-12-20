#!/bin/sh
# Test pattern on a Cast device, end to end: the ARM firmware (firmware/build/ambivision, from tools/build-firmware.sh) and
# the one-file web remote run in emulated armhf Debian, with a fake Cast device found by mDNS (tools/smoke-cast.mjs).
# Usage: sh tools/smoke-cast.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ -x "$ROOT/firmware/build/ambivision" ] || { echo "build the firmware first: sh tools/build-firmware.sh" >&2; exit 1; }
# under the home folder: the only one colima mounts
TMP="$(mktemp -d "$ROOT/firmware/build/smoke-cast.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT
sh "$ROOT/tools/build-web.sh" "$TMP/ambi-web_1.mjs"
openssl req -x509 -newkey rsa:2048 -nodes -subj /CN=fake-cast -days 2 -keyout "$TMP/k" -out "$TMP/c" 2>/dev/null
docker run --rm --platform linux/arm/v7 -v "$ROOT:/r:ro" -v "$TMP:/t:ro" node:20-slim sh -c '
    mkdir -p /tmp/rt /tmp/web
    AMBI_SETTINGS=/tmp/settings AMBI_LOG=/tmp/ambi.log AMBI_RUNTIME=/tmp/rt AMBI_WEB_DIR=/tmp/web AMBI_MAGICLINK_DEV=/dev/null-magiclink \
        /r/firmware/build/ambivision >/dev/null 2>&1 &
    AMBI_ON_BOX=1 PORT=80 AMBI_DATA=/tmp/web node --max-old-space-size=64 /t/ambi-web_1.mjs >/tmp/web.log 2>&1 &
    node /r/tools/smoke-cast.mjs /t || { tail -20 /tmp/ambi.log /tmp/web.log; cat /tmp/web/cast.json; exit 1; }'
