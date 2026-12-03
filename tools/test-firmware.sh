#!/bin/sh
# Firmware tests: pure modules on the host (native compiler), then the target tests (OpenCV, core, Hue)
# built for ARM and run in an emulated armhf Debian trixie container (qemu through Docker).
# Usage: sh tools/test-firmware.sh [bench]   (bench: also runs bench_capture)
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
make -C "$ROOT/firmware/tests"
make -C "$ROOT/firmware/tests/core" portable
sh "$ROOT/tools/build-firmware.sh" tests-cross all
T="$ROOT/firmware/build/tests"
docker run --rm --platform linux/arm/v7 -v "$T:/t:ro" -v "$ROOT/firmware/build:/b:ro" debian:trixie-slim sh -c '
    set -e
    grep PRETTY_NAME /etc/os-release
    /t/test_magiclink && /t/test_remote && /t/test_audio
    /t/test_core_portable && /t/test_core_linux && /t/test_hue && /t/test_seal && /t/test_bt_finder
    /t/test_ledmapper && /t/test_screen
    '"$([ "${1:-}" = bench ] && echo '/t/bench_capture 50')"
