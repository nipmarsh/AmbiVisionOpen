#!/bin/sh
# Adds the Matter bridge (Google Home, Alexa) to a box running an image built before it: Node.js (Debian package),
# ambi-matter.service and its start script. Images built since then already carry all of it, and firmware updates
# bring the bridge itself (runtime/ambi-matter_<build>.mjs). Run it once, from this machine:
#
#   sh tools/install-matter.sh [ssh host]        (default: ambi-debug; e.g. lufa@192.168.1.2)
#
# sudo asks for lufa's password (the one chosen in the remote, Settings > Maintenance access): type it yourself.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
H="${1:-ambi-debug}"
# The bridge itself, when no update brought it yet
if ! ssh "$H" 'ls ~/runtime/ambi-matter_*.mjs' >/dev/null 2>&1; then
    BUILD=$(sed -n 's/.*int BUILD = \([0-9]*\);.*/\1/p' "$ROOT/firmware/src/updater.h")
    TMP=$(mktemp -d)
    sh "$ROOT/tools/build-matter.sh" "$TMP/ambi-matter_$BUILD.mjs" >/dev/null
    scp -q "$TMP/ambi-matter_$BUILD.mjs" "$H:runtime/.incoming_matter"
    ssh "$H" "chmod 644 ~/runtime/.incoming_matter && mv ~/runtime/.incoming_matter ~/runtime/ambi-matter_$BUILD.mjs"
    rm -rf "$TMP"
    echo "bridge copied: runtime/ambi-matter_$BUILD.mjs"
fi
scp -q "$ROOT/os/rootfs/etc/systemd/system/ambi-matter.service" "$ROOT/os/rootfs/usr/local/lib/ambivision/ambi-matter-start.sh" "$H:/tmp/"
ssh -t "$H" 'sudo sh -ec "
apt-get update -qq
apt-get install -y -qq --no-install-recommends nodejs
install -o root -g root -m 644 /tmp/ambi-matter.service /etc/systemd/system/ambi-matter.service
install -o root -g root -m 755 /tmp/ambi-matter-start.sh /usr/local/lib/ambivision/ambi-matter-start.sh
systemctl daemon-reload
systemctl enable --now ambi-matter.service
"; rm -f /tmp/ambi-matter.service /tmp/ambi-matter-start.sh; sleep 15; systemctl --no-pager --lines=0 status ambi-matter.service | head -5'
echo "Done: the pairing code shows in the remote, Settings > Google Home, Alexa (Matter)."
