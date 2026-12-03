#!/bin/sh
# Writes the Armbian image to a microSD card (macOS and Linux). On Windows, use balenaEtcher or
# Raspberry Pi Imager ("Use custom").
# Usage: macOS  sudo sh tools/write-sd.sh disk4            (diskutil list)
#        Linux  sudo sh tools/write-sd.sh /dev/sdX         (lsblk)
#        optional 2nd argument: image (default ~/.ambi-armbian/armbian-ambi.img)
set -eu
D="${1:?device expected, e.g. disk4 (macOS) or /dev/sdb (Linux)}"
HOMEDIR="${SUDO_USER:+$(eval echo ~"$SUDO_USER")}"
IMG="${2:-${HOMEDIR:-$HOME}/.ambi-armbian/armbian-ambi.img}"
[ "$(id -u)" = 0 ] || { echo "Run with sudo"; exit 1; }
[ -f "$IMG" ] || { echo "Image not found: $IMG (run tools/make-armbian-sd.sh first)"; exit 1; }
if [ "$(uname)" = Darwin ]; then
    case "$D" in disk0|disk1|disk2|disk3) echo "Refused: $D (system disk)"; exit 1;; esac
    diskutil info "$D" | grep -q 'Removable Media: *Removable\|Protocol: *Secure Digital\|Device Location: *External' \
        || { echo "Refused: $D is not a removable medium"; exit 1; }
    echo "Writing $IMG to /dev/r$D — everything on the card will be replaced."
    diskutil unmountDisk "/dev/$D"
    dd if="$IMG" of="/dev/r$D" bs=4m
    sync
    diskutil eject "/dev/$D"
else
    [ -b "$D" ] || { echo "Not a block device: $D"; exit 1; }
    [ "$(lsblk -dno RM "$D")" = 1 ] || [ "$(lsblk -dno TRAN "$D")" = usb ] || { echo "Refused: $D is not removable"; exit 1; }
    echo "Writing $IMG to $D — everything on the card will be replaced."
    for p in $(lsblk -lno PATH "$D" | tail -n +2); do umount "$p" 2>/dev/null || true; done
    dd if="$IMG" of="$D" bs=4M conv=fsync status=progress
    sync
fi
echo "Done: insert the card into the device and power it on."
