#!/bin/sh
# Quick start of the AmbiVision web remote.
# Prints the local address (for the phone), opens the browser, then starts the server.
#
# Usage:
#   sh tools/start.sh                 # automatic device discovery
#   AMBI_IP=192.168.1.50 sh tools/start.sh
#   AMBI_TRANSPORT=tcp PORT=9090 sh tools/start.sh
#   AMBI_NO_OPEN=1 sh tools/start.sh  # do not open the browser
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

command -v node >/dev/null 2>&1 || { echo "node not found: install Node.js >= 18 (https://nodejs.org)"; exit 1; }

PORT="${PORT:-8080}"
export PORT

# IPv4 address of this machine on the local network (to open it from the phone).
lan_ip() {
    if command -v ipconfig >/dev/null 2>&1; then          # macOS
        for ifc in en0 en1 en2; do
            ip=$(ipconfig getifaddr "$ifc" 2>/dev/null) && [ -n "$ip" ] && { echo "$ip"; return; }
        done
    fi
    if command -v hostname >/dev/null 2>&1; then           # Linux
        ip=$(hostname -I 2>/dev/null | awk '{print $1}') && [ -n "$ip" ] && { echo "$ip"; return; }
    fi
    ip route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src"){print $(i+1); exit}}'
}
IP="$(lan_ip || true)"

echo ""
echo "AmbiVision Web -> http://localhost:$PORT"
[ -n "${IP:-}" ] && echo "From the phone (same Wi-Fi) -> http://$IP:$PORT"
[ -n "${AMBI_IP:-}" ] && echo "Device forced: $AMBI_IP (${AMBI_TRANSPORT:-udp})"
echo ""

# Opens the local browser once the server is ready, without blocking (disable with AMBI_NO_OPEN=1).
if [ -z "${AMBI_NO_OPEN:-}" ]; then
    if command -v open >/dev/null 2>&1; then OPENER=open
    elif command -v xdg-open >/dev/null 2>&1; then OPENER=xdg-open
    else OPENER=""; fi
    [ -n "$OPENER" ] && ( sleep 1; "$OPENER" "http://localhost:$PORT" >/dev/null 2>&1 || true ) &
fi

exec node server/index.js
