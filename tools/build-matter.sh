#!/bin/sh
# Builds the Matter bridge (integrations/matter) as one JavaScript file for the box: Debian's Node 20 runs it.
# Usage: sh tools/build-matter.sh <output file>      (needs Node.js and npm on this machine)
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:?output file}"
cd "$ROOT/integrations/matter"
[ -d node_modules/@matter/main ] && [ -d node_modules/esbuild ] || npm ci --no-audit --no-fund >/dev/null
node build.mjs "$OUT"
# the bundle must load without its node_modules
node --check "$OUT"
echo "$OUT"
