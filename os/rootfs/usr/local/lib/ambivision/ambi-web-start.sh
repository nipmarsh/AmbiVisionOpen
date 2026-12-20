#!/bin/sh
# Starts the newest web remote of /home/lufa/runtime (ambi-web_<n>.mjs, numeric sort): installed by the image and by
# firmware updates. It stops by itself when a newer one arrives; systemd then starts it here.
# "check": exit code 0 if there is a remote and Node.js (ExecCondition), 1 otherwise (service skipped, no error).
set -eu
DIR=/home/lufa/runtime
JS=$(ls "$DIR"/ambi-web_*.mjs 2>/dev/null | sort -n -t _ -k 2 | tail -n 1)
if [ "${1:-}" = check ]; then
    [ -n "$JS" ] || { echo "no $DIR/ambi-web_*.mjs: web remote not installed"; exit 1; }
    command -v node >/dev/null 2>&1 || { echo "Node.js missing: web remote not started"; exit 1; }
    exit 0
fi
[ -n "$JS" ] || exit 1
# 512 MB of RAM shared with the firmware: a small heap (update files are held outside of it)
exec node --max-old-space-size=64 "$JS"
