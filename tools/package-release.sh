#!/bin/sh
# Prepares the files of a public GitHub release in dist/release-<version of package.json>/ (<version> below: firmware):
#   ambivision-<version>-sd.img.xz             bootable card (runs from the microSD, eMMC untouched)
#   ambivision-<version>-emmc-installer.img.xz installer card (backs up then replaces the eMMC)
#   ambivision-<version>-<build>.ambi          signed firmware update (Settings > Device > Install an update)
#   ambi-matter_<build>.mjs, ambi-web_<build>.mjs  Matter bridge and web remote (also inside the three above)
#   ambivision-demo-<app version>.zip          browser demo with a simulated box
#   ambivision-remote-<app version>.apk        Android app, when ~/.ambi-keys/android-release.jks exists (+ .pass)
#   *.sha256, THIRD_PARTY_LICENSES.txt
#
# The images are rebuilt WITHOUT any personal data: no Wi-Fi, no SSH key, no settings (the variables are
# cleared here). They contain the public update key of ~/.ambi-keys: only releases signed with that key
# can update boxes flashed with them.
# Usage: sh tools/package-release.sh
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION=$(sed -n 's/^static constexpr char VERSION\[\] = "\([^"]*\)".*/\1/p' "$ROOT/firmware/src/app.cpp")
[ -n "$VERSION" ] || { echo "version not found in firmware/src/app.cpp"; exit 1; }
APP=$(node -p "require('$ROOT/package.json').version")
for p in desktop mobile; do
    [ "$(node -p "require('$ROOT/$p/package.json').version")" = "$APP" ] || { echo "$p/package.json is not at version $APP"; exit 1; }
done
grep -q "versionName \"$APP\"" "$ROOT/mobile/android/app/build.gradle" || { echo "mobile/android/app/build.gradle is not at version $APP"; exit 1; }
OUT="$ROOT/dist/release-$APP"
W="$HOME/.ambi-armbian"
TC="$HOME/.ambi-toolchain/sources"
sha256() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi; }
rm -rf "$OUT"; mkdir -p "$OUT"

for t in sd emmc; do
    env -u AMBI_WIFI_SSID -u AMBI_WIFI_PSK -u AMBI_SSH_KEY -u AMBI_SETTINGS -u AMBI_NO_FIRMWARE \
        -u AMBI_EMMC_NO_BACKUP -u AMBI_ARMBIAN_URL sh "$ROOT/tools/make-armbian-sd.sh" "$t"
done
echo "Compressing the images..."
xz -T0 -6 -c "$W/armbian-ambi.img" > "$OUT/ambivision-$VERSION-sd.img.xz"
xz -T0 -6 -c "$W/armbian-ambi-emmc-installer.img" > "$OUT/ambivision-$VERSION-emmc-installer.img.xz"

sh "$ROOT/tools/release-firmware.sh" "$OUT/fw" >/dev/null
mv "$OUT"/fw/*.ambi "$OUT"/fw/ambi-*.mjs "$OUT/"; rm -rf "$OUT/fw"

(cd "$ROOT" && npm run -s build:demo >/dev/null && cd dist-demo && zip -qr "$OUT/ambivision-demo-$APP.zip" .)

K="$HOME/.ambi-keys"
if [ -f "$K/android-release.jks" ]; then # needs a JDK 21 (JAVA_HOME) and the Android SDK
    echo "Building the Android app..."
    BT=$(ls -d "${ANDROID_HOME:-$HOME/Library/Android/sdk}"/build-tools/* | sort -V | tail -n 1)
    A="$ROOT/mobile/android/app/build/outputs/apk/release"
    (cd "$ROOT/mobile" && npm run -s sync >/dev/null && cd android && ./gradlew -q assembleRelease)
    "$BT/zipalign" -f -p 4 "$A/app-release-unsigned.apk" "$A/aligned.apk"
    "$BT/apksigner" sign --ks "$K/android-release.jks" --ks-pass "file:$K/android-release.pass" --v4-signing-enabled false \
        --out "$OUT/ambivision-remote-$APP.apk" "$A/aligned.apk"
    "$BT/apksigner" verify "$OUT/ambivision-remote-$APP.apk"
else
    echo "No $K/android-release.jks: no Android app"
fi

# Licenses of the libraries linked into the firmware binary (from the toolchain sources)
L="$OUT/THIRD_PARTY_LICENSES.txt"
X=$(mktemp -d)
part() { # part <title> <tarball> <file in the archive>...
    title=$1; tar=$2; shift 2
    [ -f "$TC/$tar" ] || { echo "missing $TC/$tar (run tools/build-toolchain.sh)"; exit 1; }
    for f in "$@"; do
        tar -xf "$TC/$tar" -C "$X" "$f"
        printf '\n==============================================================================\n%s — %s\n==============================================================================\n\n' "$title" "$f" >> "$L"
        cat "$X/$f" >> "$L"
    done
}
cat > "$L" <<'EOF'
AmbiVision Open is distributed under the GNU GPL v3.0 or later (LICENSE), with an app store
exception (LICENSE-APP-STORE-EXCEPTION). The firmware binary
(runtime/ambivision_<build> in the images, and the .ambi update) statically links the libraries
below, under their own licenses. alsa-lib is LGPL 2.1: its complete source, and everything needed to
rebuild and relink the firmware with a modified alsa-lib, is in the AmbiVision Open repository
(tools/build-toolchain.sh, tools/build-firmware.sh). The SD images also contain Armbian / Debian
packages, each under its own license (see /usr/share/doc/*/copyright in the image).
EOF
part "musl libc 1.2.6 (MIT)" musl-1.2.6.tar.gz musl-1.2.6/COPYRIGHT
part "OpenCV 4.14.0 (Apache 2.0)" opencv-4.14.0.tar.gz opencv-4.14.0/LICENSE
part "libjpeg-turbo 3.2.1 (IJG / BSD)" libjpeg-turbo-3.2.1.tar.gz libjpeg-turbo-3.2.1/LICENSE.md libjpeg-turbo-3.2.1/README.ijg
part "alsa-lib 1.2.16.1 (LGPL 2.1)" alsa-lib-1.2.16.1.tar.bz2 alsa-lib-1.2.16.1/COPYING
part "GCC 14.3.0 runtime libraries (GPL 3 with GCC Runtime Library Exception)" gcc-14.3.0.tar.xz gcc-14.3.0/COPYING.RUNTIME
rm -rf "$X"
cp "$ROOT/LICENSE" "$OUT/LICENSE.txt"
cp "$ROOT/LICENSE-APP-STORE-EXCEPTION" "$OUT/LICENSE-APP-STORE-EXCEPTION.txt"

(cd "$OUT" && for f in *.img.xz *.ambi *.mjs *.zip *.apk; do [ -f "$f" ] || continue; sha256 "$f" > "$f.sha256"; done)
ls -lh "$OUT"
echo "Upload everything in $OUT to the GitHub release."
echo "The desktop installers and the updater's latest*.yml come from .github/workflows/desktop.yml on the tag"
echo "v<version of desktop/package.json>: put these files on that same release (the app reads the latest one)."
