#!/bin/sh
# Builds the firmware (firmware/): C++20, GCC 14 + musl, STATIC ARMv7 binary for the Armbian microSD system.
# Requires: Docker, and tools/build-toolchain.sh run once (cache ~/.ambi-toolchain).
# The build runs in a linux/arm64 container (native on Apple Silicon and arm64 Linux, emulated elsewhere).
# Output: firmware/build/ambivision (stripped) and firmware/build/ambivision.debug.
# Usage: sh tools/build-firmware.sh [make targets...]   (e.g. "tests-cross", "clean all")
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TC="${AMBI_TOOLCHAIN:-$HOME/.ambi-toolchain}"
[ -x "$TC/arm-linux-musleabihf/bin/arm-linux-musleabihf-g++" ] || { echo "Toolchain missing: run sh tools/build-toolchain.sh"; exit 1; }
docker run --rm --platform linux/arm64 -v "$TC:/opt/ambi:ro" -v "$ROOT/firmware:/src" -w /src \
    ambi-tc-builder:bookworm sh -c "make -j\$(nproc) ${*:-all} && { [ ! -f build/ambivision ] || { file build/ambivision; ls -l build/ambivision; }; }"
