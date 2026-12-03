#!/bin/sh
# eMMC installer, run once at boot from the "installer" microSD (tools/make-armbian-sd.sh emmc).
#
#   1. finds the internal eMMC (the MMC disk that is not the card we booted from);
#   2. unless the eMMC already holds AmbiVision Open, saves it to the card first
#      (/home/lufa/emmc-backup/emmc-<date>.img.gz) — skipped only if the image was built with
#      AMBI_EMMC_NO_BACKUP=1;
#   3. writes the system image to the eMMC, reads it back and checks its SHA-256;
#   4. powers off. Remove the card: the box then boots from the eMMC.
#
# Front LEDs: red and green alternating = working; green steady then power off = done; red steady = failed
# (nothing booted from the eMMC is changed before the write itself; log: /var/log/ambi-emmc-install.log,
# also copied to /boot/ambi-emmc-install.log).
# A card that already installed once does not install again (marker /var/lib/ambi-emmc/done): it starts the
# normal firmware instead (setup access point, web remote, SSH), so the log and the backup can be read.
# After a failure, the firmware is also started, 10 min later (the red LED stays visible until then).
set -u
# Paths can be overridden for the tests (tools/test-emmc-installer.sh)
DIR=${AMBI_INST_DIR:-/opt/ambi-emmc}
CONF=$DIR/install.conf
LOG=${AMBI_INST_LOG:-/var/log/ambi-emmc-install.log}
DONE=${AMBI_INST_DONE:-/var/lib/ambi-emmc/done}
BACKUP_DIR=${AMBI_INST_BACKUP:-/home/lufa/emmc-backup}
exec >>"$LOG" 2>&1

say() { echo "$(date '+%F %T') $*"; }
# Front LEDs. The "timer" trigger is a module on the Armbian kernel and is not loaded by writing its name:
# blinking is done here (software loop), red and green alternating every 0.5 s, whatever the kernel.
LEDS=${AMBI_INST_LEDS:-/sys/class/leds}
BLINK=""
ledset() { # ledset <name> <0|1>
    [ -w "$LEDS/$1/brightness" ] || return 0
    echo none > "$LEDS/$1/trigger" 2>/dev/null || true
    echo "$2" > "$LEDS/$1/brightness" 2>/dev/null || true
}
blink_stop() { [ -n "$BLINK" ] && kill "$BLINK" 2>/dev/null; wait "$BLINK" 2>/dev/null; BLINK=""; return 0; }
blink_start() {
    blink_stop
    ( trap 'exit 0' TERM
      while :; do ledset red_led 1; ledset green_led 0; sleep 0.5; ledset red_led 0; ledset green_led 1; sleep 0.5; done ) &
    BLINK=$!
}
led() { # led <name> <0|1>: steady state (stops the blinking)
    blink_stop
    ledset "$1" "$2"
}
finish() { [ -d /boot ] && cp "$LOG" /boot/ambi-emmc-install.log 2>/dev/null; sync; }
firmware() { [ -n "${AMBI_INST_NO_POWEROFF:-}" ] || systemctl --no-block start ambivision.service; }
fail() {
    say "FAILED: $*"
    led green_led 0; led red_led 1
    finish
    [ -n "${AMBI_INST_NO_POWEROFF:-}" ] || systemd-run --quiet --on-active=600 systemctl start ambivision.service
    exit 1
}

[ -f "$DONE" ] && { say "already installed ($(cat "$DONE")): nothing to do, starting the firmware"; firmware; exit 0; }
[ -f "$CONF" ] || fail "missing $CONF"
. "$CONF"   # SIZE, SHA256, BACKUP (1/0)
say "=== AmbiVision eMMC installer: image $SIZE bytes, sha256 $SHA256"
blink_start
trap 'blink_stop' EXIT

# --- 1. Find the eMMC
ROOTPART=$(findmnt -no SOURCE /)
ROOTDISK=/dev/$(lsblk -no PKNAME "$ROOTPART")
say "booted from $ROOTPART (disk $ROOTDISK)"
EMMC="${AMBI_EMMC_DEV:-}"
[ -n "$EMMC" ] || for b in /sys/block/mmcblk*; do
    d=/dev/$(basename "$b")
    case "$d" in *boot*|*rpmb*) continue;; esac
    [ "$d" = "$ROOTDISK" ] && continue
    [ "$(cat "$b/device/type" 2>/dev/null)" = MMC ] || continue
    [ -z "$EMMC" ] || fail "several eMMC candidates ($EMMC, $d)"
    EMMC=$d
done
[ -n "$EMMC" ] || fail "no eMMC found"
ESIZE=$(blockdev --getsize64 "$EMMC")
say "eMMC: $EMMC, $ESIZE bytes"
[ "$ESIZE" -ge "$SIZE" ] || fail "eMMC too small ($ESIZE < $SIZE)"
# Nothing of the eMMC may be mounted
for p in $(lsblk -lno PATH "$EMMC"); do umount "$p" 2>/dev/null || true; done

# --- 2. Backup of the current eMMC content
ALREADY=0
P1=$(lsblk -lno PATH "$EMMC" | sed -n 2p)
if [ -n "$P1" ]; then
    M=$(mktemp -d)
    if mount -o ro,noload "$P1" "$M" 2>/dev/null; then
        [ -f "$M/etc/ambivision-emmc" ] && ALREADY=1
        umount "$M"
    fi
    rmdir "$M"
fi
if [ "$ALREADY" = 1 ]; then
    say "the eMMC already holds AmbiVision Open: no backup"
elif [ "${BACKUP:-1}" = 1 ]; then
    B=$BACKUP_DIR
    mkdir -p "$B"
    FREE=$(df -B1 --output=avail "$B" | tail -n1)
    # gzip of a mostly empty Linux eMMC is far smaller than the raw size; require raw size / 2 + 256 MB
    NEED=$((ESIZE / 2 + 268435456))
    [ "$FREE" -ge "$NEED" ] || fail "not enough room on the card for the eMMC backup ($FREE free, $NEED needed): use a bigger card (16 GB+)"
    F="$B/emmc-$(date +%Y%m%d-%H%M).img.gz"
    say "backing up $EMMC to $F (several minutes)"
    dd if="$EMMC" bs=4M status=none | gzip -1 > "$F.part" || fail "backup failed"
    mv "$F.part" "$F"
    BSUM=$(gzip -dc "$F" | sha256sum | cut -d' ' -f1)
    RSUM=$(dd if="$EMMC" bs=4M status=none | sha256sum | cut -d' ' -f1)
    [ "$BSUM" = "$RSUM" ] || fail "backup verification failed"
    echo "$RSUM  $(basename "$F" .gz)" > "$F.sha256"
    chown -R 1000:1000 "$B"
    say "backup OK ($(du -h "$F" | cut -f1), sha256 of the raw eMMC $RSUM)"
else
    say "backup disabled at build time (AMBI_EMMC_NO_BACKUP=1)"
fi
sync

# --- 3. Write and verify
say "writing the system to $EMMC"
xz -dc "$DIR/payload.img.xz" | dd of="$EMMC" bs=4M conv=fsync status=none || fail "write failed"
sync
echo 3 > /proc/sys/vm/drop_caches
GOT=$(head -c "$SIZE" "$EMMC" | sha256sum | cut -d' ' -f1)
[ "$GOT" = "$SHA256" ] || fail "verification failed (read back $GOT)"
say "written and verified"

# --- 4. Done
mkdir -p "$(dirname "$DONE")"
date '+%F %T' > "$DONE"
led red_led 0; led green_led 1
say "=== done: powering off. Remove the card, then power the box on again."
finish
[ -n "${AMBI_INST_NO_POWEROFF:-}" ] && exit 0
sleep 5
systemctl poweroff
