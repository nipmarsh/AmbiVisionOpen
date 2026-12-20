#!/bin/sh
# Adds the remote at http://ambivision.local to a box running an image built before it: the web remote file,
# ambi-web.service, its start script and the mDNS name. Images built since then already carry all of it, and firmware
# updates bring the newer remotes (runtime/ambi-web_<build>.mjs). Run it once, from this machine:
#
#   sh tools/install-web.sh [ssh host]        (default: ambi-debug; e.g. lufa@192.168.1.2)
#
# sudo asks for lufa's password (the one chosen in the remote, Settings > Maintenance access): type it yourself.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
H="${1:-ambi-debug}"
FS="$ROOT/os/rootfs"
BUILD=$(sed -n 's/.*int BUILD = \([0-9]*\);.*/\1/p' "$ROOT/firmware/src/updater.h")
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
sh "$ROOT/tools/build-web.sh" "$TMP/ambi-web_$BUILD.mjs" >/dev/null
ssh "$H" 'command -v node >/dev/null' || { echo "Node.js missing on the box: run tools/install-matter.sh first"; exit 1; }
scp -q "$TMP/ambi-web_$BUILD.mjs" "$H:runtime/.incoming_web"
ssh "$H" "chmod 644 ~/runtime/.incoming_web && mv ~/runtime/.incoming_web ~/runtime/ambi-web_$BUILD.mjs && rm -rf ~/.ambi-web-setup && mkdir ~/.ambi-web-setup"
scp -q "$FS/etc/systemd/system/ambi-web.service" "$FS/usr/local/lib/ambivision/ambi-web-start.sh" "$H:.ambi-web-setup/"
scp -q "$FS/etc/systemd/resolved.conf.d/ambivision.conf" "$H:.ambi-web-setup/resolved.conf"
scp -q "$FS/etc/NetworkManager/conf.d/ambivision.conf" "$H:.ambi-web-setup/nm.conf"
# resolvectl: the name works now; nm.conf: and at every later connection. The network is not interrupted.
ssh -t "$H" 'sudo sh -ec "
cd /home/lufa/.ambi-web-setup
install -D -o root -g root -m 644 ambi-web.service /etc/systemd/system/ambi-web.service
install -D -o root -g root -m 755 ambi-web-start.sh /usr/local/lib/ambivision/ambi-web-start.sh
install -D -o root -g root -m 644 resolved.conf /etc/systemd/resolved.conf.d/ambivision.conf
install -D -o root -g root -m 644 nm.conf /etc/NetworkManager/conf.d/ambivision.conf
systemctl restart systemd-resolved
nmcli general reload
for i in /sys/class/net/*; do n=\${i##*/}; [ \$n = lo ] || resolvectl mdns \$n yes || true; done
systemctl daemon-reload
systemctl enable ambi-web.service
systemctl restart ambi-web.service
"; r=$?; rm -rf ~/.ambi-web-setup; exit $r'
echo "Waiting for the remote..."
ssh "$H" 'for i in $(seq 30); do curl -fsS -m 2 -o /dev/null http://127.0.0.1/ 2>/dev/null && exit 0; sleep 1; done; systemctl --no-pager status ambi-web.service | head -15; exit 1'
echo "Done: open http://ambivision.local"
