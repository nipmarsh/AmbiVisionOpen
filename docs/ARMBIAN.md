# Armbian on the AmbiVision Pro camera unit

The camera unit is an Orange Pi Zero Plus 2 H3 derivative. `tools/make-armbian-sd.sh` builds a
**microSD** image with a recent, maintained system (Armbian, mainline kernel) without touching the
eMMC: the H3 BootROM boots from microSD before eMMC, so removing the card brings back the original
system (Armbian 5.75, kernel 3.4).

## 1. Base image

| | |
|---|---|
| Armbian board | Orange Pi Zero+ 2 H3 (`orangepizeroplus2-h3`), community support — [page](https://www.armbian.com/orange-pi-zero-plus-2-h3/) |
| Image | `Armbian_community_26.11.0-trunk.137_Orangepizeroplus2-h3_trixie_current_6.18.64_minimal.img.xz` |
| System | Debian 13 trixie minimal, kernel 6.18.64-current-sunxi, U-Boot 2026.07 |
| Source | [armbian/community release 26.11.0-trunk.137](https://github.com/armbian/community/releases/tag/26.11.0-trunk.137) |
| SHA-256 | `84ba45e3f92d90ed9f24af9f78217b24de8512a485b5efa394261be0351393b9` |
| Signature | `.asc` checked against the Armbian image key `DF00FAF1C577104B50BF1D0093D6889F9F0E78D5` |

Community images for this board are nightly builds only, so the version and its checksum are
pinned in the script; another image must be passed explicitly with `AMBI_ARMBIAN_URL`. If the image
disappears, rebuild it with [armbian/build](https://github.com/armbian/build):
`./compile.sh BOARD=orangepizeroplus2-h3 BRANCH=current RELEASE=trixie BUILD_MINIMAL=yes BUILD_DESKTOP=no KERNEL_CONFIGURE=no`.

The mainline device tree of this board already matches the original `script.fex` for the eMMC,
the SD card, the AP6212 Wi-Fi and the front LEDs.

## 2. Device tree overlays (`os/overlays/`)

Compiled with `dtc -@`, installed in `/boot/overlay-user/` and listed in `armbianEnv.txt`
(`user_overlays=ambi-audio ambi-bt ambi-ir ambi-leds ambi-ov5640`). ⚠️ If **one** overlay fails,
Armbian's `boot.scr` falls back to the plain dtb with **no** overlays ("Error applying DT overlays"
on the serial console).

### Camera — `ambi-ov5640.dts`

Mainline drivers `sun6i-csi` + `ov5640`.

| Item | `script.fex` (`[csi0]`) | Overlay |
|---|---|---|
| Data / sync | PCLK PE0, HSYNC PE2, VSYNC PE3, D0..D7 PE4..PE11 | `csi_pins` from the dtb |
| MCLK | PE1 | `csi_mclk_pin`, `clocks = <&ccu 107>` (CLK_CSI_MCLK), parent `osc24M`, 24 MHz |
| I2C (SCCB) | PE12/PE13, TWI 2 | `&i2c2`, 100 kHz |
| Address | 0x78 (8-bit) | `reg = <0x3c>` |
| Power | PD14 enable, 2.8 / 2.8 / 1.8 V, no PMU | `regulator-fixed` on PD14 + three fixed rails |
| Reset | PE14 | `reset-gpios = <&pio 4 14 1>` (active low) |
| Power down | PE15 | `powerdown-gpios = <&pio 4 15 0>` (active high) |
| Orientation | vflip = hflip = 1 | `rotation = <180>` |
| Bus | parallel, 8 bits | `bus-width = <8>`, `data-shift = <2>` |
| Polarities | in the BSP driver | `hsync-active = <1>`, `vsync-active = <1>`, `pclk-sample = <1>` |

The video node of `sun6i-csi` is media-controller centric: the pipeline is configured with
`media-ctl` by `ambi-start.sh` before the firmware starts, and the sensor controls (gain, exposure,
white balance) are set on the `ov5640` sub-device (`/dev/v4l-subdevN`). Of the useful modes, only
640×480 and 1280×720 produce an image on this parallel bus.

### Other overlays

| Overlay | `script.fex` | Content |
|---|---|---|
| `ambi-leds` | green_led PL10, red_led PA17 | renames the dtb LEDs to `green_led` / `red_led` (same `/sys/class/leds/…` paths as the original) |
| `ambi-ir` | ir_rx PL11 | `&ir` (sunxi-cir); input device `sunxi-ir`; key map `/etc/rc_keymaps/ambivision.toml` (NEC, address 0x3B) loaded by `ir-keytable` |
| `ambi-audio` | audio / codec | `&codec` enabled; microphone routing already in the dtb (capture gain: `amixer`, see `ambi-hwcheck.sh`) |
| `ambi-bt` | uart1 (PG6–PG9), bt_rst PA10, bt_wake PA20, host_wake PL2 | `&uart1` + `brcm,bcm43438-bt` node, LPO from the RTC; needed for the MagicLink (Bluetooth Classic, `rfcomm`) |

## 3. What the script adds

- Root partition grown by 768 MiB (Armbian expands it to the whole card on first boot). The work is
  done in a privileged Docker container with `losetup` on a copy inside the container.
- Packages installed offline (emulated ARMv7 chroot): `v4l-utils`, `ir-keytable`, `evtest`,
  `i2c-tools`, `bluez`, `rfkill`, `network-manager` + `dnsmasq-base` (Wi-Fi, setup access point),
  `wireless-tools`, `sudo`, `cron`, `alsa-utils`. Networking is handled by NetworkManager.
- Accounts: `lufa` (uid 1000) with **no usable password**, `root` locked, Armbian first-login wizard
  removed. sshd: keys only, `PermitRootLogin no`, plus password login for `lufa` once a password
  is chosen from the remote. With `AMBI_SSH_KEY`, the key is authorised for `lufa` with full sudo.
  SSH host keys are regenerated on first boot.
- Optional Wi-Fi (`AMBI_WIFI_SSID` / `AMBI_WIFI_PSK` → a NetworkManager connection, mode 600).
- `/home/lufa/runtime/` with the firmware and the update public key, `ambivision.service` (starts
  the newest `runtime/ambivision_<n>`, restarts it, reboots the box after 100 restarts in 10 min).
- `ambi-web.service`: the remote at `http://ambivision.local` (port 80), the newest `runtime/ambi-web_<n>.mjs` run by
  Debian's Node. The name is mDNS from systemd-resolved (`resolved.conf.d/ambivision.conf`, and `connection.mdns=2` in
  the NetworkManager configuration). A box installed before it: `sh tools/install-web.sh`.
- sudoers `ambivision`: only the commands the firmware runs with `sudo -n` (rfcomm, evtest,
  timedatectl, reboot/shutdown, ssh start/stop, LED `tee`, nmcli, hardware check).
- `/usr/local/sbin/ambi-hwcheck.sh`: hardware check (overlays, camera probe and test capture, front
  LEDs, IR, microphone, Wi-Fi, Bluetooth) writing a report to `/home/lufa/hwcheck-<date>.txt`.

## 4. If something does not work

- Serial console: UART0 (PA4/PA5, 115200 baud) shows U-Boot applying the overlays.
- `sudo ambi-hwcheck.sh`, then read the report in order: overlays in `/proc/device-tree`, camera
  (sensor probe, `media-ctl -p` graph, 30-frame capture: constant 0 or 255 means no data, try
  `vsync-active = <0>` on both ends, then `pclk-sample`), LEDs, IR, microphone, Wi-Fi, Bluetooth
  (the MagicLink must show up in a scan).
- No network access: power off, read the card on a computer (`/var/log`, `journalctl --directory`).
