#!/bin/sh
# Deploys the freshly built firmware to the device over SSH (key or password set from the remote).
# Usage: sh tools/deploy-firmware.sh <device IP>
# The binary becomes /home/lufa/runtime/ambivision_<build>; the service restarts the most recent one.
set -eu
HOST="${1:?device address}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD=$(sed -n 's/.*int BUILD = \([0-9]*\);.*/\1/p' "$ROOT/firmware/src/updater.h")
sh "$ROOT/tools/build-firmware.sh" >/dev/null
scp "$ROOT/firmware/build/ambivision" "lufa@$HOST:/home/lufa/runtime/.incoming_$BUILD"
ssh "lufa@$HOST" "chmod 755 /home/lufa/runtime/.incoming_$BUILD && mv /home/lufa/runtime/.incoming_$BUILD /home/lufa/runtime/ambivision_$BUILD && (pkill -x ambivision_$BUILD || true)"
echo "ambivision_$BUILD deployed to $HOST; log: ssh lufa@$HOST tail -f /home/lufa/runtime/Logs/ambivision-libre.log"
