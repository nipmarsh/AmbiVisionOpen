#!/bin/sh
# Starts the newest Matter bridge of /home/lufa/runtime (ambi-matter_<n>.mjs, numeric sort): installed by the image
# and by firmware updates. The bridge stops by itself when a newer one arrives; systemd then starts it here.
# "check": exit code 0 if there is a bridge and Node.js (ExecCondition), 1 otherwise (service skipped, no error).
set -eu
DIR=/home/lufa/runtime
JS=$(ls "$DIR"/ambi-matter_*.mjs 2>/dev/null | sort -n -t _ -k 2 | tail -n 1)
if [ "${1:-}" = check ]; then
    [ -n "$JS" ] || { echo "no $DIR/ambi-matter_*.mjs: Matter bridge not installed"; exit 1; }
    command -v node >/dev/null 2>&1 || { echo "Node.js missing: Matter bridge not started"; exit 1; }
    exit 0
fi
[ -n "$JS" ] || exit 1
mkdir -p "${AMBI_MATTER_DIR:-/home/lufa/.ambi-matter}"
chmod 700 "${AMBI_MATTER_DIR:-/home/lufa/.ambi-matter}"
# 512 MB of RAM shared with the firmware: a small heap, the bridge needs ~60 MB
exec node --max-old-space-size=96 "$JS"
