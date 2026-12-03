#!/bin/sh
# Writes an AmbiVision image to a microSD card (macOS and Linux). On Windows, use balenaEtcher or
# Raspberry Pi Imager ("Use custom"), which also take the .img.xz files of a release directly.
#
# Progress: shown every few seconds (with "pv" installed: a bar with the time left; macOS: brew install pv).
# Usage: sudo sh tools/write-sd.sh <card> [image]
#   <card>   macOS: disk4 (see "diskutil list")    Linux: /dev/sdX (see "lsblk")
#   [image]  .img or .img.xz (release download), or the keyword "sd" / "emmc" for the image built by
#            tools/make-armbian-sd.sh: sd = bootable card (default), emmc = eMMC installer card
set -eu
D="${1:?card expected, e.g. disk4 (macOS) or /dev/sdb (Linux)}"
HOMEDIR="${SUDO_USER:+$(eval echo ~"$SUDO_USER")}"
W="${HOMEDIR:-$HOME}/.ambi-armbian"
case "${2:-sd}" in
    sd)   IMG="$W/armbian-ambi.img" ;;
    emmc) IMG="$W/armbian-ambi-emmc-installer.img" ;;
    *)    IMG="$2" ;;
esac
[ "$(id -u)" = 0 ] || { echo "Run with sudo"; exit 1; }
[ -f "$IMG" ] || { echo "Image not found: $IMG (build it with tools/make-armbian-sd.sh, or download a release)"; exit 1; }
# A release comes with <image>.sha256: check it when present
if [ -f "$IMG.sha256" ]; then
    echo "Checking the SHA-256 of the download..."
    S=$(if command -v sha256sum >/dev/null; then sha256sum "$IMG"; else shasum -a 256 "$IMG"; fi | cut -d' ' -f1)
    grep -q "^$S" "$IMG.sha256" || { echo "SHA-256 mismatch: the download is damaged"; exit 1; }
    echo "SHA-256 OK"
fi
case "$IMG" in
    *.xz) command -v xz >/dev/null || { echo "xz is needed for .img.xz (macOS: brew install xz)"; exit 1; }
          READ="xz -dc" ;;
    *)    READ="cat" ;;
esac
# Size written to the card (uncompressed), for the progress percentage
case "$IMG" in
    *.xz) TOTAL=$(xz --robot --list "$IMG" 2>/dev/null | awk '$1 == "totals" {print $5}') ;;
    *)    TOTAL=$(wc -c < "$IMG" | tr -d ' ') ;;
esac
TOTAL=${TOTAL:-0}
mb() { echo $(( $1 / 1048576 )); }
[ "$TOTAL" -gt 0 ] && echo "Image: $(mb "$TOTAL") MB to write."

# write <destination> <dd block size>: image -> card with a progress display
write() {
    if command -v pv >/dev/null; then
        # pv: bar, rate and time left
        if [ "$TOTAL" -gt 0 ]; then $READ "$IMG" | pv -s "$TOTAL" | dd of="$1" bs="$2" 2>/dev/null
        else $READ "$IMG" | pv | dd of="$1" bs="$2" 2>/dev/null; fi
    elif [ "$(uname)" = Darwin ]; then
        # macOS dd has no progress option: ask it for its counters (SIGINFO) every 5 s
        LOG=$(mktemp)
        $READ "$IMG" | dd of="$1" bs="$2" 2>"$LOG" &
        DD=$!
        T0=$(date +%s)
        while kill -0 "$DD" 2>/dev/null; do
            sleep 5
            kill -INFO "$DD" 2>/dev/null || break
            sleep 0.2
            N=$(grep 'bytes transferred' "$LOG" | tail -n 1 | awk '{print $1}')
            [ -n "$N" ] || continue
            EL=$(( $(date +%s) - T0 )); [ "$EL" -gt 0 ] || EL=1
            if [ "$TOTAL" -gt 0 ]; then
                printf '\r  %s / %s MB  (%d %%)  %d MB/s   ' "$(mb "$N")" "$(mb "$TOTAL")" $(( N * 100 / TOTAL )) $(( N / EL / 1048576 ))
            else
                printf '\r  %s MB written  %d MB/s   ' "$(mb "$N")" $(( N / EL / 1048576 ))
            fi
        done
        wait "$DD" || { echo; tail -n 3 "$LOG"; rm -f "$LOG"; return 1; }
        rm -f "$LOG"
        echo
    else
        $READ "$IMG" | dd of="$1" bs="$2" conv=fsync status=progress
    fi
}

case "$IMG" in *emmc-installer*) echo "NOTE: this is the eMMC INSTALLER: the box's internal memory will be backed up, then replaced.";; esac

if [ "$(uname)" = Darwin ]; then
    case "$D" in /dev/*) D=${D#/dev/};; esac
    case "$D" in disk0|disk1|disk2|disk3) echo "Refused: $D (system disk)"; exit 1;; esac
    diskutil info "$D" | grep -q 'Removable Media: *Removable\|Protocol: *Secure Digital\|Device Location: *External' \
        || { echo "Refused: $D is not a removable medium"; exit 1; }
    echo "Writing $IMG to /dev/r$D — everything on the card will be replaced."
    diskutil unmountDisk "/dev/$D"
    write "/dev/r$D" 4m
    echo "Flushing to the card..."
    sync
    diskutil eject "/dev/$D"
else
    [ -b "$D" ] || { echo "Not a block device: $D"; exit 1; }
    [ "$(lsblk -dno RM "$D")" = 1 ] || [ "$(lsblk -dno TRAN "$D")" = usb ] || { echo "Refused: $D is not removable"; exit 1; }
    echo "Writing $IMG to $D — everything on the card will be replaced."
    for p in $(lsblk -lno PATH "$D" | tail -n +2); do umount "$p" 2>/dev/null || true; done
    write "$D" 4M
    echo "Flushing to the card..."
    sync
fi
echo "Done: insert the card into the box and power it on."
