#!/bin/sh
# Builds a recent Armbian microSD image (mainline 6.x kernel) for the AmbiVision Pro camera unit, without
# touching the internal eMMC: the H3 BootROM boots from microSD before eMMC; removing the card = back to the
# original system.
#
#   - official Armbian image "Orange Pi Zero Plus 2 H3", Debian trixie minimal, current kernel (downloaded
#     to ~/.ambi-armbian/dl, Armbian SHA-256 and GPG signature checked);
#   - device tree overlays os/overlays/*.dts (OV5640 camera, LEDs, IR, microphone, Bluetooth) compiled,
#     checked with fdtoverlay against the image dtb, installed in /boot/overlay-user;
#   - runtime and diagnostic packages (v4l-utils, ir-keytable, evtest, i2c-tools, bluez, NetworkManager...)
#     installed offline in the image (emulated ARM chroot);
#   - user lufa (uid 1000) WITHOUT a usable password, root locked, Armbian first-boot wizard disabled; sshd
#     with keys only (plus the password chosen from the remote, see below);
#   - /home/lufa/runtime with the firmware + ambivision.service, the Matter bridge (Node.js, ambi-matter.service)
#     and the remote at http://ambivision.local (ambi-web.service);
#   - ambi-hwcheck.sh (hardware diagnostic) in /usr/local/sbin.
#
# Variables (all optional):
#   AMBI_SSH_KEY=~/.ssh/id_ed25519.pub   public key for lufa (with a key, lufa has full sudo). Without a key:
#                                         SSH with the password chosen in the remote (SSH_PASSWORD)
#   AMBI_NO_FIRMWARE=1                    do not install the firmware
#   AMBI_WIFI_SSID=... AMBI_WIFI_PSK=...  home Wi-Fi (NetworkManager connection, mode 600); never printed.
#                                         Without it, the device opens the "ambivisionpro" access point at boot
#   AMBI_ARMBIAN_URL=...                  another Armbian image (default: trixie minimal current)
#   AMBI_SETTINGS=path                    firmware settings file to restore (backup taken on the device
#                                         before reflashing; contains the Hue key: keep it private)
#   AMBI_EMMC_NO_BACKUP=1                 (emmc target) do not back up the current eMMC before installing
#
# Usage: sh tools/make-armbian-sd.sh [sd|emmc]
#   sd   (default)  bootable card: ~/.ambi-armbian/armbian-ambi.img. The box runs from the card; the eMMC is
#                   never touched (remove the card = original system).
#   emmc            installer card: ~/.ambi-armbian/armbian-ambi-emmc-installer.img. At boot it backs up the
#                   eMMC to the card, writes the same system to the eMMC, checks it and powers off; remove
#                   the card and the box runs from the eMMC. Needs a 16 GB+ card for the backup.
# Then write the image with balenaEtcher / Raspberry Pi Imager or tools/write-sd.sh (see README).
set -eu
TARGET="${1:-sd}"
case "$TARGET" in sd|emmc) ;; *) echo "usage: sh tools/make-armbian-sd.sh [sd|emmc]"; exit 1;; esac
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$HOME/.ambi-armbian"
DL="$WORK/dl"
OUT="$WORK/armbian-ambi.img"
[ "$TARGET" = emmc ] && OUT="$WORK/armbian-ambi-emmc-installer.img"
# Pinned image: Armbian community 26.11.0-trunk.137, trixie, kernel 6.18.64, minimal
REL="26.11.0-trunk.137"
NAME="Armbian_community_${REL}_Orangepizeroplus2-h3_trixie_current_6.18.64_minimal.img.xz"
URL="${AMBI_ARMBIAN_URL:-https://github.com/armbian/community/releases/download/$REL/$NAME}"
NAME="$(basename "$URL")"
SHA_URL="https://dl.armbian.com/orangepizeroplus2-h3/Trixie_current_minimal.sha"
ASC_URL="https://dl.armbian.com/orangepizeroplus2-h3/Trixie_current_minimal.asc"
SHA_EXPECTED="84ba45e3f92d90ed9f24af9f78217b24de8512a485b5efa394261be0351393b9"
# Armbian image signing key (not the apt repository key), fingerprint enforced
ARMBIAN_KEY_FPR="DF00FAF1C577104B50BF1D0093D6889F9F0E78D5"
ARMBIAN_KEY_URL="https://keyserver.ubuntu.com/pks/lookup?op=get&options=mr&search=0x$ARMBIAN_KEY_FPR"
TOOLS_IMG="ambi-armbian-tools:1"
GROW_MB=768

PUB="${AMBI_SSH_KEY:-}"
[ -z "$PUB" ] || [ -f "$PUB" ] || { echo "SSH key not found: $PUB"; exit 1; }
SETTINGS="${AMBI_SETTINGS:-}"
[ -z "$SETTINGS" ] || [ -f "$SETTINGS" ] || { echo "Settings file not found: $SETTINGS"; exit 1; }
command -v docker >/dev/null || { echo "Docker is required (Docker Desktop, colima or docker engine)"; exit 1; }
sha256() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi; }
mkdir -p "$DL" "$WORK/tools"

# ---- 1. Download and check
if [ ! -f "$DL/$NAME" ]; then
    echo "Downloading $NAME..."
    curl -fL --retry 3 -o "$DL/$NAME.part" "$URL"
    mv "$DL/$NAME.part" "$DL/$NAME"
fi
[ -f "$DL/$NAME.sha" ] || curl -fsL -o "$DL/$NAME.sha" "$SHA_URL"
[ -f "$DL/$NAME.asc" ] || curl -fsL -o "$DL/$NAME.asc" "$ASC_URL"
[ -f "$DL/armbian-images.key" ] || curl -fsL -o "$DL/armbian-images.key" "$ARMBIAN_KEY_URL"
SUM=$(sha256 "$DL/$NAME" | cut -d' ' -f1)
grep -q "^$SUM " "$DL/$NAME.sha" || { echo "SHA-256 differs from Armbian's .sha file: $SUM"; exit 1; }
if [ -z "${AMBI_ARMBIAN_URL:-}" ] && [ "$SUM" != "$SHA_EXPECTED" ]; then
    echo "Unexpected SHA-256 ($SUM): the image changed since this script was written"; exit 1
fi
echo "SHA-256: $SUM (OK)"

# ---- 2. Tools container (e2fsprogs, dtc/fdtoverlay, gpg, fdisk)
if ! docker image inspect "$TOOLS_IMG" >/dev/null 2>&1; then
    cat > "$WORK/tools/Dockerfile" <<'EOF'
FROM debian:trixie
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends e2fsprogs uuid-runtime device-tree-compiler qemu-system-arm gpg gpgv u-boot-tools xz-utils ca-certificates curl file cpio fdisk dosfstools && rm -rf /var/lib/apt/lists/*
EOF
    docker build --platform linux/arm64 -t "$TOOLS_IMG" "$WORK/tools"
fi

# ---- 3. Files to inject (prepared outside the repository; secrets only go through this temporary folder)
STAGE="$WORK/stage"
rm -rf "$STAGE"; mkdir -p "$STAGE/overlays"
trap 'rm -rf "$STAGE"' EXIT
cp "$ROOT"/os/overlays/*.dts "$STAGE/overlays/"
cp -R "$ROOT/os/rootfs" "$STAGE/rootfs"
[ -z "$PUB" ] || cp "$PUB" "$STAGE/authorized_keys"
# Firmware (static binary), update public key, SSH password script
BUILD=$(sed -n 's/.*int BUILD = \([0-9]*\);.*/\1/p' "$ROOT/firmware/src/updater.h")
[ -n "$BUILD" ] || { echo "build number not found in updater.h"; exit 1; }
if [ "${AMBI_NO_FIRMWARE:-0}" != 1 ]; then
    sh "$ROOT/tools/build-firmware.sh" >/dev/null
    file "$ROOT/firmware/build/ambivision" | grep -q "statically linked" || { echo "binary is not static?!"; exit 1; }
    mkdir -p "$STAGE/runtime"
    cp "$ROOT/firmware/build/ambivision" "$STAGE/runtime/ambivision_$BUILD"
    [ -f "$HOME/.ambi-keys/update_pub.pem" ] || sh "$ROOT/tools/release-firmware.sh" >/dev/null
    cp "$HOME/.ambi-keys/update_pub.pem" "$STAGE/runtime/"
    # Matter bridge (Google Home, Alexa): one JavaScript file run by Debian's Node.js (ambi-matter.service)
    sh "$ROOT/tools/build-matter.sh" "$STAGE/runtime/ambi-matter_$BUILD.mjs" >/dev/null
    # The remote itself, at http://ambivision.local (ambi-web.service)
    sh "$ROOT/tools/build-web.sh" "$STAGE/runtime/ambi-web_$BUILD.mjs" >/dev/null
fi
cp "$ROOT/firmware/scripts/ambi-ssh-password" "$STAGE/"
[ "$TARGET" = sd ] || cp -R "$ROOT/os/installer" "$STAGE/installer"
if [ -n "$SETTINGS" ]; then
    (umask 077; cp "$SETTINGS" "$STAGE/settings")
fi
if [ -n "${AMBI_WIFI_SSID:-}" ]; then
    umask 077
    printf '%s' "$AMBI_WIFI_SSID" > "$STAGE/wifi_ssid"
    printf '%s' "${AMBI_WIFI_PSK:-}" > "$STAGE/wifi_psk"
    umask 022
fi

# ---- 4. Build in a privileged container (losetup on a file inside the container: host files cannot always
#         be used as loop devices, e.g. with colima or Docker Desktop)
docker run --rm --privileged --platform linux/arm64 \
    -v "$DL:/dl:ro" -v "$STAGE:/stage" -v "$WORK:/w" \
    -e NAME="$NAME" -e GROW_MB="$GROW_MB" -e FPR="$ARMBIAN_KEY_FPR" \
    -e TARGET="$TARGET" -e NO_BACKUP="${AMBI_EMMC_NO_BACKUP:-0}" \
    "$TOOLS_IMG" sh -eu -c '
log() { echo "[image] $*"; }
# GPG signature of the image (Armbian key, enforced fingerprint)
export GNUPGHOME=$(mktemp -d)
gpg -q --import /dl/armbian-images.key 2>/dev/null || true
gpg --with-colons --fingerprint 2>/dev/null | grep -q "^fpr:::::::::$FPR:" || { echo "Armbian key $FPR missing"; exit 1; }
# --status-fd: VALIDSIG <primary key fingerprint> required (not just "Good signature")
gpg --status-fd 1 --verify "/dl/$NAME.asc" "/dl/$NAME" 2>/dev/null | grep -q "VALIDSIG .* $FPR\$" \
  || { echo "invalid GPG signature or signed by another key"; gpg --verify "/dl/$NAME.asc" "/dl/$NAME"; exit 1; }
log "valid Armbian GPG signature ($FPR)"

IMG=/tmp/a.img
xz -dc "/dl/$NAME" > $IMG
# Grow the image and partition 1 (Armbian extends it to the whole card at first boot anyway)
truncate -s +${GROW_MB}M $IMG
START=$(sfdisk -d $IMG | sed -n "s/.*1 : start= *\([0-9]*\).*/\1/p")
echo ", +" | sfdisk -q -N 1 --no-reread $IMG >/dev/null 2>&1
log "root partition at sector $START"
LOOP=$(losetup -f --show -o $((START * 512)) $IMG)
e2fsck -fy $LOOP >/dev/null 2>&1 || true
resize2fs $LOOP >/dev/null 2>&1
R=/mnt/r; mkdir -p $R; mount $LOOP $R
cleanup() { for m in dev/pts dev proc sys run; do umount $R/$m 2>/dev/null || true; done; umount $R 2>/dev/null || true; losetup -d $LOOP 2>/dev/null || true; }
trap cleanup EXIT

# Overlays: compiled, checked with fdtoverlay against the dtb of the image kernel
KVER=$(ls $R/boot | sed -n "s/^vmlinuz-//p" | head -n1)
DTB=$R/boot/dtb-$KVER/sun8i-h3-orangepi-zero-plus2.dtb
[ -f $DTB ] || DTB=$R/boot/dtb/sun8i-h3-orangepi-zero-plus2.dtb
mkdir -p $R/boot/overlay-user
OVL=""
for f in /stage/overlays/*.dts; do
    n=$(basename $f .dts)
    dtc -@ -q -I dts -O dtb -o /stage/overlays/$n.dtbo $f
    cp /stage/overlays/$n.dtbo $R/boot/overlay-user/
    OVL="$OVL $n"
done
OVL=${OVL# }
(cd /stage/overlays && fdtoverlay -i $DTB -o /tmp/merged.dtb $(for n in $OVL; do echo $n.dtbo; done))
log "overlays applied without error by fdtoverlay on $(basename $DTB) ($KVER): $OVL"

# armbianEnv.txt: user overlays; no usbhost2/3 (host USB ports absent from the board)
ENV=$R/boot/armbianEnv.txt
sed -i -e "/^user_overlays=/d" -e "s/^overlays=.*/overlays=/" $ENV
echo "user_overlays=$OVL" >> $ENV
grep -q "^extraargs=" $ENV || echo "extraargs=cma=64M" >> $ENV

# Packages (ARMv7 chroot emulated by binfmt/qemu)
cp /etc/resolv.conf /tmp/host-resolv
mv $R/etc/resolv.conf $R/etc/resolv.conf.ambi 2>/dev/null || true
cp /tmp/host-resolv $R/etc/resolv.conf
for m in dev dev/pts proc sys run; do mount --bind /$m $R/$m; done
printf "#!/bin/sh\nexit 101\n" > $R/usr/sbin/policy-rc.d; chmod 755 $R/usr/sbin/policy-rc.d
chroot $R /bin/sh -c "
set -e
export DEBIAN_FRONTEND=noninteractive LC_ALL=C
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    v4l-utils ir-keytable evtest i2c-tools bluez rfkill alsa-utils \
    network-manager dnsmasq-base wireless-regdb wireless-tools sudo cron openssl nodejs >/dev/null
apt-get clean
rm -rf /var/lib/apt/lists/*
" || { log "apt-get failed in the chroot"; exit 1; }
rm -f $R/usr/sbin/policy-rc.d
rm -f $R/etc/resolv.conf; mv $R/etc/resolv.conf.ambi $R/etc/resolv.conf 2>/dev/null || true
for t in v4l2-ctl media-ctl ir-keytable evtest i2ctransfer bluetoothctl btmgmt rfkill nmcli arecord sudo openssl chpasswd node; do
    chroot $R sh -c "command -v $t" >/dev/null || { log "missing tool: $t"; exit 1; }
done
chroot $R sh -c "command -v rfcomm" >/dev/null && log "rfcomm present" || log "WARNING: rfcomm missing from bluez (the firmware needs it)"

# User lufa (uid 1000), no usable password; root locked
chroot $R sh -e -c "
id lufa >/dev/null 2>&1 || useradd -m -u 1000 -U -s /bin/bash lufa
for g in sudo audio video plugdev systemd-journal input netdev bluetooth dialout i2c; do
    getent group \$g >/dev/null && usermod -aG \$g lufa
done
usermod -p \"*\" lufa
passwd -l root >/dev/null
"

# Configuration files of the repository (os/rootfs)
cp -R /stage/rootfs/. $R/
# root owner for the copied files only (not the whole /etc: shadow, ssl... have their groups)
(cd /stage/rootfs && find etc usr -type f) | while read -r f; do chown 0:0 "$R/$f"; done
chmod 440 $R/etc/sudoers.d/ambivision
chmod 755 $R/usr/local/sbin/ambi-hwcheck.sh $R/usr/local/lib/ambivision/ambi-start.sh $R/usr/local/lib/ambivision/ambi-matter-start.sh $R/usr/local/lib/ambivision/ambi-web-start.sh
chmod 600 $R/etc/netplan/*.yaml
chroot $R visudo -cf /etc/sudoers.d/ambivision >/dev/null
# IR keymap: sunxi-ir -> ambivision.toml, at the top of rc_maps.cfg
sed -i "1i sunxi-ir * ambivision.toml" $R/etc/rc_maps.cfg

# Optional Wi-Fi (NetworkManager)
if [ -f /stage/wifi_ssid ]; then
    SSID=$(cat /stage/wifi_ssid); PSK=$(cat /stage/wifi_psk)
    mkdir -p $R/etc/NetworkManager/system-connections
    F=$R/etc/NetworkManager/system-connections/home.nmconnection
    { printf "[connection]\nid=home\ntype=wifi\nautoconnect=true\n\n[wifi]\nmode=infrastructure\nssid=%s\n\n" "$SSID"
      [ -n "$PSK" ] && printf "[wifi-security]\nkey-mgmt=wpa-psk\npsk=%s\n\n" "$PSK"
      printf "[ipv4]\nmethod=auto\n\n[ipv6]\nmethod=auto\n"; } > $F
    chmod 600 $F; chown 0:0 $F
    log "Wi-Fi preconfigured (SSID not shown)"
fi

mkdir -p $R/home/lufa/runtime/Logs
if [ -d /stage/runtime ]; then
    cp /stage/runtime/* $R/home/lufa/runtime/
    chmod 755 $R/home/lufa/runtime/ambivision_*; chmod 644 $R/home/lufa/runtime/update_pub.pem $R/home/lufa/runtime/ambi-*.mjs
    log "firmware installed: $(ls $R/home/lufa/runtime | grep ambivision_)"
else
    log "firmware NOT installed (AMBI_NO_FIRMWARE=1)"
fi
# SSH password chosen from the remote (SSH_PASSWORD): root script limited to lufa
install -o 0 -g 0 -m 0755 /stage/ambi-ssh-password $R/usr/local/sbin/ambi-ssh-password
echo "lufa ALL=(root) NOPASSWD: /usr/local/sbin/ambi-ssh-password" > $R/etc/sudoers.d/ambivision-ssh
chmod 440 $R/etc/sudoers.d/ambivision-ssh; chroot $R visudo -cf /etc/sudoers.d/ambivision-ssh >/dev/null
if [ -f /stage/authorized_keys ]; then
    mkdir -p $R/home/lufa/.ssh
    cp /stage/authorized_keys $R/home/lufa/.ssh/authorized_keys
    chmod 700 $R/home/lufa/.ssh; chmod 600 $R/home/lufa/.ssh/authorized_keys
    echo "lufa ALL=(ALL) NOPASSWD: ALL" > $R/etc/sudoers.d/lufa-admin; chmod 440 $R/etc/sudoers.d/lufa-admin
    log "SSH key installed for lufa (full sudo)"
else
    log "no SSH key: access with the password chosen in the remote (SSH_PASSWORD)"
fi
if [ -f /stage/settings ]; then
    cp /stage/settings $R/home/lufa/ZXY_AmbiVisionPRO_Settings
    chmod 600 $R/home/lufa/ZXY_AmbiVisionPRO_Settings
    log "firmware settings restored (LEDs, MagicLink, Hue...)"
fi
chroot $R chown -R lufa:lufa /home/lufa
# sshd: keys only, no root
mkdir -p $R/etc/ssh/sshd_config.d
printf "PermitRootLogin no\nPasswordAuthentication no\nKbdInteractiveAuthentication no\nX11Forwarding no\n" > $R/etc/ssh/sshd_config.d/10-ambivision.conf
# lufa: password chosen from the remote (account locked before). Match block at the END of the main file
# (in an included file at the top, it would swallow the rest of the configuration)
printf "\n# ambi-ssh-password: password login for lufa\nMatch User lufa\n    PasswordAuthentication yes\n" >> $R/etc/ssh/sshd_config
chroot $R /usr/sbin/sshd -t -f /etc/ssh/sshd_config 2>/dev/null || log "WARNING: sshd -t failed (no host keys? normal before the first boot)"
# SSH host keys: those of the official image are shared by every card -> removed, regenerated at first boot
rm -f $R/etc/ssh/ssh_host_*
mkdir -p $R/etc/systemd/system/ssh.service.d
printf "[Service]\nExecStartPre=\nExecStartPre=/usr/bin/ssh-keygen -A\nExecStartPre=/usr/sbin/sshd -t\n" > $R/etc/systemd/system/ssh.service.d/10-hostkeys.conf
# Armbian first-boot wizard disabled (it would force a root password on the console)
rm -f $R/root/.not_logged_in_yet
# ... and its root autologin on the consoles (serial and tty1), only removed at the end of the wizard:
# otherwise the locked root would stay open on the UART
rm -f $R/etc/systemd/system/serial-getty@.service.d/override.conf $R/etc/systemd/system/getty@.service.d/override.conf
rmdir $R/etc/systemd/system/serial-getty@.service.d $R/etc/systemd/system/getty@.service.d 2>/dev/null || true
echo ambivision > $R/etc/hostname
sed -i "s/^127.0.1.1.*/127.0.1.1\tambivision/" $R/etc/hosts
grep -q "^127.0.1.1" $R/etc/hosts || printf "127.0.1.1\tambivision\n" >> $R/etc/hosts
# Services: NetworkManager instead of systemd-networkd; firmware; sshd
chroot $R systemctl -q disable systemd-networkd.service systemd-networkd-wait-online.service systemd-networkd.socket 2>/dev/null || true
chroot $R systemctl -q enable NetworkManager.service ssh.service ambivision.service ambi-matter.service ambi-web.service bluetooth.service
chroot $R systemctl -q mask wpa_supplicant@wlan0.service 2>/dev/null || true
echo "AmbiVision — Armbian mainline (microSD). Diagnostic: sudo ambi-hwcheck.sh" > $R/etc/motd

# Offline checks
sync; cleanup; trap - EXIT
e2fsck -fn $(losetup -f --show -o $((START * 512)) $IMG) >/tmp/fsck.log 2>&1 && log "fsck: OK" || { cat /tmp/fsck.log; exit 1; }
losetup -D
Q() { debugfs -R "$1" "$IMG?offset=$((START * 512))" 2>/dev/null; }
log "armbianEnv.txt:"; Q "cat /boot/armbianEnv.txt" | sed "s/^/    /"
log "overlays:"; Q "ls -l /boot/overlay-user" | awk "/dtbo/ {print \"    \" \$NF, \$6}"
SH=$(Q "cat /etc/shadow")
echo "$SH" | grep -q "^root:!" && log "root: locked" || { log "root NOT locked"; exit 1; }
echo "$SH" | grep -q "^lufa:\*:" && log "lufa: no usable password" || { log "lufa: password?!"; exit 1; }
Q "stat /root/.not_logged_in_yet" | grep -q Inode && { log "Armbian wizard still active"; exit 1; } || log "first-boot wizard: disabled"
for d in serial-getty getty; do Q "cat /etc/systemd/system/$d@.service.d/override.conf" | grep -q autologin && { log "root autologin still active ($d)"; exit 1; }; done
log "root autologin on the consoles: removed"
Q "cat /etc/passwd" | grep "^lufa:" | cut -d: -f1,3,4,6,7 | sed "s/^/    /"
Q "ls -l /etc/ssh" | grep -q "ssh_host_.*key$" && { log "SSH host keys present in the image?!"; exit 1; } || log "SSH host keys: absent (generated at first boot)"
if [ "$TARGET" = sd ]; then
    cp $IMG /w/armbian-ambi.img
    exit 0
fi

# ---- eMMC installer: the image above becomes the payload written to the eMMC, carried by a second copy
#      of the same system that runs the installer instead of the firmware
log "eMMC installer: preparing the payload"
P=/tmp/payload.img
cp $IMG $P
PL=$(losetup -f --show -o $((START * 512)) $P)
OLD=$(tune2fs -l $PL | sed -n "s/^Filesystem UUID: *//p")
NEW=$(uuidgen)
tune2fs -U $NEW $PL >/dev/null   # distinct from the card: both can be present at boot
mkdir -p /mnt/p; mount $PL /mnt/p
grep -q "$OLD" /mnt/p/boot/armbianEnv.txt || { log "root UUID not found in armbianEnv.txt"; exit 1; }
sed -i "s/$OLD/$NEW/g" /mnt/p/etc/fstab /mnt/p/boot/armbianEnv.txt
date -u +%FT%TZ > /mnt/p/etc/ambivision-emmc
echo "AmbiVision — Armbian mainline (eMMC). Diagnostic: sudo ambi-hwcheck.sh" > /mnt/p/etc/motd
umount /mnt/p; e2fsck -fn $PL >/dev/null 2>&1 || { log "payload fsck failed"; exit 1; }; losetup -d $PL
PSIZE=$(stat -c %s $P); PSUM=$(sha256sum $P | cut -d" " -f1)
log "payload: $PSIZE bytes, root UUID $NEW, compressing (xz)..."
xz -T0 -6 -c $P > /tmp/payload.img.xz; rm -f $P
PX=$(stat -c %s /tmp/payload.img.xz)
truncate -s +$((PX / 1048576 + 128))M $IMG
echo ", +" | sfdisk -q -N 1 --no-reread $IMG >/dev/null 2>&1
LOOP=$(losetup -f --show -o $((START * 512)) $IMG)
e2fsck -fy $LOOP >/dev/null 2>&1 || true
resize2fs $LOOP >/dev/null 2>&1
mount $LOOP $R
mkdir -p $R/opt/ambi-emmc
cp /tmp/payload.img.xz $R/opt/ambi-emmc/
BK=1; [ "$NO_BACKUP" = 1 ] && BK=0
printf "SIZE=%s\nSHA256=%s\nBACKUP=%s\n" $PSIZE $PSUM $BK > $R/opt/ambi-emmc/install.conf
install -o 0 -g 0 -m 0755 /stage/installer/ambi-emmc-install.sh $R/usr/local/sbin/ambi-emmc-install.sh
install -o 0 -g 0 -m 0644 /stage/installer/ambi-emmc-install.service $R/etc/systemd/system/
chroot $R systemctl -q disable ambivision.service ambi-matter.service ambi-web.service
chroot $R systemctl -q enable ambi-emmc-install.service
echo "AmbiVision — eMMC INSTALLER card. Log: /var/log/ambi-emmc-install.log, backup: ~lufa/emmc-backup" > $R/etc/motd
sync; umount $R
e2fsck -fn $LOOP >/dev/null 2>&1 && log "installer fsck: OK" || { log "installer fsck failed"; exit 1; }
losetup -d $LOOP
log "eMMC installer ready (backup of the eMMC first: $BK)"
cp $IMG /w/armbian-ambi-emmc-installer.img
'
sha256 "$OUT" | tee "$OUT.sha256"
echo "Image ready: $OUT"
[ "$TARGET" = emmc ] && echo "INSTALLER card: at boot it backs up then REPLACES the content of the box's internal eMMC."
echo "Flash it with balenaEtcher or Raspberry Pi Imager (\"Use custom\"), or see README for the command line."
