#!/bin/sh
# Firmware update end to end: the ARM firmware (firmware/build/ambivision, from tools/build-firmware.sh) runs in emulated
# armhf Debian and installs signed releases of fake files (tools/smoke-update.py lists the cases, run side by side).
# Usage: sh tools/smoke-update.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ -x "$ROOT/firmware/build/ambivision" ] || { echo "build the firmware first: sh tools/build-firmware.sh" >&2; exit 1; }
PIDS=""
for c in full plain missing badsig; do
    docker run --rm --platform linux/arm/v7 -v "$ROOT/firmware/build:/b:ro" -v "$ROOT/tools:/tools:ro" python:3.12-slim sh -c '
        mkdir -p /tmp/rt
        AMBI_SETTINGS=/tmp/settings AMBI_LOG=/tmp/ambi.log AMBI_RUNTIME=/tmp/rt AMBI_MAGICLINK_DEV=/dev/null-magiclink /b/ambivision >/dev/null 2>&1 &
        python3 /tools/smoke-update.py '"$c"' /tmp/rt || { tail -20 /tmp/ambi.log; exit 1; }' &
    PIDS="$PIDS $!"
done
R=0
for p in $PIDS; do wait "$p" || R=1; done
exit $R
