#!/bin/sh
# Builds the remote (server/ + public/) as one JavaScript file for the box: Debian's Node 20 runs it on port 80
# (ambi-web.service, http://ambivision.local). Usage: sh tools/build-web.sh <output file>   (needs Node.js and npm)
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:?output file}"
[ -d "$ROOT/integrations/matter/node_modules/esbuild" ] || (cd "$ROOT/integrations/matter" && npm ci --no-audit --no-fund >/dev/null)
node "$ROOT/tools/build-web.mjs" "$OUT"
node --check "$OUT"
echo "$OUT"
