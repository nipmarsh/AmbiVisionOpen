# os/ — Armbian additions for the AmbiVision Pro camera unit

Files injected by `tools/make-armbian-sd.sh` into the official Armbian image (Orange Pi Zero Plus 2
H3, Debian trixie, kernel 6.18). Details: [docs/ARMBIAN.md](../docs/ARMBIAN.md).

- `overlays/*.dts` — device tree overlay sources (compiled by the script):
  `ambi-ov5640` (camera on the CSI), `ambi-leds` (`green_led` / `red_led`), `ambi-ir` (sunxi-ir on
  PL11), `ambi-audio` (codec + microphone), `ambi-bt` (AP6212 on UART1, for the MagicLink).
  Manual build: `dtc -@ -I dts -O dtb -o x.dtbo x.dts`; check:
  `fdtoverlay -i sun8i-h3-orangepi-zero-plus2.dtb -o /tmp/m.dtb *.dtbo`.
- `rootfs/` — tree copied as is to the root: `ambivision.service` + `ambi-start.sh` (camera media
  pipeline, starts the newest firmware), `ambi-web.service` (the remote at http://ambivision.local, port 80; the
  name comes from mDNS in systemd-resolved), `ambi-matter.service`, sudoers, udev rules, NetworkManager and netplan config, IR
  key map, `ambi-hwcheck.sh` (hardware check). **No secrets here**: Wi-Fi and SSH keys only come
  from the script's environment variables.
- `installer/` — eMMC installer (`sh tools/make-armbian-sd.sh emmc`): `ambi-emmc-install.sh` + its
  service, run at boot from the installer card. It backs up the eMMC to the card, writes the system
  image (`/opt/ambi-emmc/payload.img.xz`, root file system with its own UUID) to the eMMC, verifies
  its SHA-256 and powers off. Tested against a fake eMMC: `sh tools/test-emmc-installer.sh`.
