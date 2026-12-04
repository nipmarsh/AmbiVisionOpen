#!/bin/sh
# Tests os/installer/ambi-emmc-install.sh against a fake eMMC (loop device in a privileged container):
# backup of the original content, write + verification of the payload, "already installed" cases.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
docker run --rm --privileged --platform linux/arm64 -v "$ROOT/os/installer:/inst:ro" debian:trixie-slim sh -eu -c '
apt-get update -qq >/dev/null && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends e2fsprogs fdisk xz-utils util-linux >/dev/null
T=/tmp/t; mkdir -p $T/opt $T/backup; cd $T
ok() { echo "  ok: $*"; }
# no udev in a container: create the partition nodes of a loop device by hand
nodes() { for q in /sys/block/$(basename $1)/$(basename $1)p*; do [ -e /dev/$(basename $q) ] || mknod /dev/$(basename $q) b $(tr ":" " " < $q/dev); done; }
mkpart() { # mkpart <file> <MB> <marker file or ->
    truncate -s ${2}M $1; echo ",,L" | sfdisk -q $1
    L=$(losetup -f --show -P $1); nodes $L; mkfs.ext4 -q ${L}p1; mkdir -p m; mount ${L}p1 m
    echo "content of $1" > m/hello; [ "$3" = - ] || { mkdir -p m/etc; touch m/$3; }
    umount m; losetup -d $L
}
# Original "eMMC" (256 MB, another system) and payload (64 MB, AmbiVision with its marker)
mkpart emmc.img 256 -
mkpart payload.img 64 etc/ambivision-emmc
xz -T0 -c payload.img > opt/payload.img.xz
printf "SIZE=%s\nSHA256=%s\nBACKUP=1\n" $(stat -c %s payload.img) $(sha256sum payload.img | cut -d" " -f1) > opt/install.conf
ORIG=$(sha256sum emmc.img | cut -d" " -f1)
E=$(losetup -f --show -P emmc.img); nodes $E
# fake front LEDs (trigger + brightness files), sampled every 0.1 s while the installer runs
L=$T/leds; for l in red_led green_led; do mkdir -p $L/$l; echo none > $L/$l/trigger; echo 0 > $L/$l/brightness; done
sample() { : > $T/ledlog; while [ -f $T/sampling ]; do echo "$(cat $L/red_led/brightness)$(cat $L/green_led/brightness)" >> $T/ledlog; sleep 0.1; done; }
leds() { cat $L/red_led/brightness $L/green_led/brightness | tr -d "\n"; }
run() { touch $T/sampling; sample & SP=$!; AMBI_INST_LEDS=$L AMBI_EMMC_DEV=$E AMBI_INST_DIR=$T/opt AMBI_INST_LOG=$T/log AMBI_INST_DONE=$T/done AMBI_INST_BACKUP=$T/backup AMBI_INST_NO_POWEROFF=1 sh /inst/ambi-emmc-install.sh; r=$?; rm -f $T/sampling; wait $SP; return $r; }

echo "1. first install"
run || { cat log; exit 1; }
cat log | sed "s/^/    /"
B=$(ls backup/*.img.gz); [ "$(gzip -dc $B | sha256sum | cut -d" " -f1)" = "$ORIG" ] && ok "backup identical to the original eMMC"
[ "$(head -c $(stat -c %s payload.img) $E | sha256sum | cut -d" " -f1)" = "$(sha256sum payload.img | cut -d" " -f1)" ] && ok "payload written"
[ -f done ] && ok "done marker"
grep -q "^10$" ledlog && grep -q "^01$" ledlog && ok "LEDs alternating red / green while working"
[ "$(leds)" = 01 ] && ok "green steady, red off at the end"

echo "2. same card booted again"
run; tail -n1 log | grep -q "nothing to do" && ok "does nothing"

echo "3. new card, eMMC already AmbiVision"
rm -f done backup/*; : > log
run || { cat log; exit 1; }
grep -q "already holds AmbiVision Open: no backup" log && [ -z "$(ls backup)" ] && ok "no backup of an AmbiVision eMMC"

echo "4. corrupted payload"
rm -f done; : > log
sed -i "s/^SHA256=.*/SHA256=0000/" opt/install.conf
if run; then echo "  FAIL: should have failed"; exit 1; fi
grep -q "verification failed" log && ok "verification failure reported" && [ ! -f done ] && ok "no done marker"
[ "$(leds)" = 10 ] && ok "red steady, green off on failure"

echo "5. eMMC too small"
sed -i "s/^SIZE=.*/SIZE=999999999999/" opt/install.conf; : > log
if run; then exit 1; fi; grep -q "too small" log && ok "refused"
losetup -d $E
echo "ALL OK"
'
