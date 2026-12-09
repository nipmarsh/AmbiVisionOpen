#!/bin/sh
# WLED output end to end: the ARM firmware (firmware/build/ambivision, from tools/build-firmware.sh) runs in an
# emulated armhf Debian with a fake WLED (tools/fake-wled.py) in the same container. No camera and no MagicLink:
# capture mode then shows a fixed colour, which goes out over DDP.
# Usage: sh tools/smoke-wled.sh [LED count announced by the fake WLED, default 300] [basic|follow]
#   follow: mDNS search (WLED_SCAN), then the controller found again by its MAC after an address change
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LEDS="${1:-300}"
SCENARIO="${2:-basic}"
[ -x "$ROOT/firmware/build/ambivision" ] || { echo "build the firmware first: sh tools/build-firmware.sh" >&2; exit 1; }
docker run --rm --platform linux/arm/v7 -v "$ROOT/firmware/build:/b:ro" -v "$ROOT/tools:/tools:ro" python:3.12-slim sh -c '
    set -e
    mkdir -p /tmp/rt
    AMBI_SETTINGS=/tmp/settings AMBI_LOG=/tmp/ambi.log AMBI_RUNTIME=/tmp/rt AMBI_MAGICLINK_DEV=/dev/null-magiclink /b/ambivision &
    python3 /tools/fake-wled.py --leds '"$LEDS"' --scenario '"$SCENARIO"' --seconds 90 || { tail -30 /tmp/ambi.log; exit 1; }
    grep -E "WLED" /tmp/ambi.log | tail -8
    '
