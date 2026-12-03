# AmbiVision Open

An open replacement for the software of the **AmbiVision Pro** camera-based ambilight box:

- **Firmware** for the camera unit (`firmware/`): a full rewrite of the original `ambivision35`
  program in C++20 (no Qt), shipped as a single static ARM binary.
- **Operating system** (`os/`, `tools/make-armbian-sd.sh`): a recent, maintained Armbian (Debian
  trixie, mainline 6.18 kernel) that boots **from a microSD card**. The internal eMMC is never
  touched: remove the card and the box boots its original system again.
- **Web remote** (`public/`, `server/`): replaces the abandoned *AmbiVision PRO Wizard* mobile
  app. It runs in any browser (phone, tablet, computer), in English or French.

It speaks the original network protocol (UDP/TCP port 45457), so the web remote also drives a box
that still runs the original firmware (with fewer features).

> **Status:** hobby project, used daily on one box. No warranty. The box works with the original
> LED controller ("MagicLink") over Bluetooth; reprogramming the MagicLink itself is out of scope.

## What you get

| | Original firmware | AmbiVision Open |
|---|---|---|
| Phone app | abandoned, no longer installs | web remote, any browser, EN/FR |
| Screen corners | manual | automatic detection by the box, fine-tune with a finger on the camera photo |
| Fisheye lens | ignored | lens distortion measured and corrected (capture zones follow the curved edges) |
| Colour calibration | "Not supported yet" | guided exposure + camera calibration, run by the box |
| Capture | 640×480 | 1280×720, ~30 frames/s |
| Standby | brightness thresholds | moving-picture detection (no false wake-ups from a lit room) |
| Dark scenes | | adjustable dark-scene boost and residual white |
| Philips Hue | broken pairing | guided pairing, light placement, light state restored after sync |
| Setup | | Wi-Fi access point for 10 min when unconfigured, full factory reset |
| Maintenance | | SSH (password chosen in the remote), signed updates with automatic rollback |

## Contents

1. [Requirements](#1-requirements)
2. [Build the SD card image](#2-build-the-sd-card-image)
3. [Write the image to the card](#3-write-the-image-to-the-card)
4. [First boot and Wi-Fi setup](#4-first-boot-and-wi-fi-setup)
5. [Run the web remote](#5-run-the-web-remote)
6. [Set up the picture: step by step](#6-set-up-the-picture-step-by-step)
7. [Everyday use and settings](#7-everyday-use-and-settings)
8. [Updates, SSH, factory reset](#8-updates-ssh-factory-reset)
9. [Troubleshooting](#9-troubleshooting)
10. [Development](#10-development)

---

## 1. Requirements

**Hardware**

- An AmbiVision Pro box (camera unit + MagicLink LED controller + LED strip).
- A **microSD card**, 4 GB or more (class 10 / A1 recommended) and a card reader.
- A 2.4 GHz Wi-Fi network (the box does not support 5 GHz).

**Software on your computer**

| | macOS | Windows | Linux |
|---|---|---|---|
| Build the image | [Docker Desktop](https://www.docker.com/products/docker-desktop/) or [colima](https://github.com/abiosoft/colima) | [WSL 2](https://learn.microsoft.com/windows/wsl/install) (Ubuntu) + [Docker Desktop](https://www.docker.com/products/docker-desktop/) with WSL integration | Docker Engine |
| Write the card | `tools/write-sd.sh`, [balenaEtcher](https://etcher.balena.io/) or [Raspberry Pi Imager](https://www.raspberrypi.com/software/) | balenaEtcher or Raspberry Pi Imager | `tools/write-sd.sh`, balenaEtcher or Raspberry Pi Imager |
| Web remote | [Node.js](https://nodejs.org/) 18+ | Node.js 18+ | Node.js 18+ |

You also need `git`, `curl` and `openssl`. They are already installed on macOS and in WSL/Ubuntu.
On Windows, run every `sh …` command below **inside the WSL terminal**, in a clone of the
repository that lives in the WSL file system (`~/…`, not `/mnt/c/…`).

On Apple Silicon with colima, give it some room: `colima start --cpu 4 --memory 6`.

```bash
git clone https://github.com/<you>/ambivision-open.git
cd ambivision-open
```

## 2. Build the SD card image

The image is built from the **official Armbian image** for the Orange Pi Zero Plus 2 H3 (the board
inside the camera unit). The script downloads it, checks its SHA-256 and GPG signature, then adds
the device tree overlays (camera, LEDs, IR, microphone, Bluetooth), the packages the firmware
needs and the firmware itself. Everything runs in Docker; nothing is installed on your computer.

### 2.1 Build the firmware (once, then after each change)

```bash
sh tools/build-toolchain.sh   # first time only: cross compiler + libraries (~30-60 min)
sh tools/build-firmware.sh    # -> firmware/build/ambivision (static ARM binary)
```

The toolchain goes to `~/.ambi-toolchain` and is reused afterwards.

### 2.2 Build the image

```bash
sh tools/make-armbian-sd.sh
```

Optional variables, set in front of the command:

| Variable | Effect |
|---|---|
| `AMBI_WIFI_SSID=… AMBI_WIFI_PSK=…` | pre-configures your Wi-Fi (never printed, stored mode 600). Without it, the box opens its setup access point (see §4) |
| `AMBI_SSH_KEY=~/.ssh/id_ed25519.pub` | authorises your SSH key for user `lufa` (with full sudo). Without it, SSH only works once you have chosen a password in the remote |
| `AMBI_SETTINGS=path/to/ambivision.ini` | restores a settings backup taken from the box before reflashing (it contains your Hue key: keep it private) |
| `AMBI_NO_FIRMWARE=1` | image without the firmware (OS only) |

Example:

```bash
AMBI_WIFI_SSID="MyHome" AMBI_WIFI_PSK="secret" AMBI_SSH_KEY=~/.ssh/id_ed25519.pub sh tools/make-armbian-sd.sh
```

Result: `~/.ambi-armbian/armbian-ambi.img` (about 2 GB). The first run downloads ~300 MB and
builds a tools container; later runs take a few minutes.

> The first build also creates an update signing key in `~/.ambi-keys/` (see §8). Back it up:
> boxes flashed with this image only accept updates signed with it.

## 3. Write the image to the card

**Everything on the card is erased.**

### balenaEtcher or Raspberry Pi Imager (macOS, Windows, Linux)

- **balenaEtcher**: *Flash from file* → choose `armbian-ambi.img` → choose the card → *Flash*.
- **Raspberry Pi Imager**: *Choose OS* → *Use custom* → choose `armbian-ambi.img` → choose the card
  → *Next* → **No** to OS customisation → *Yes*.

On Windows, the image is in the WSL file system: open `\\wsl$\Ubuntu\home\<user>\.ambi-armbian\`
in Explorer, or copy it first: `cp ~/.ambi-armbian/armbian-ambi.img /mnt/c/Users/<user>/Downloads/`.

### Command line (macOS and Linux)

```bash
diskutil list        # macOS: find the card, e.g. disk4
lsblk                # Linux: find the card, e.g. /dev/sdb
```

```bash
sudo sh tools/write-sd.sh disk4       # macOS
```

```bash
sudo sh tools/write-sd.sh /dev/sdb    # Linux
```

The script refuses system disks and non-removable devices.

## 4. First boot and Wi-Fi setup

1. Unplug the camera unit, insert the card, plug it back in. The H3 boots from the microSD before
   the eMMC. The first boot takes about 2 minutes (the card is expanded, SSH host keys are created).
2. The green front LED means the firmware is running; red means a problem (see §9).
3. **If you pre-configured Wi-Fi**, the box joins your network: go to §5.
4. **Otherwise**, about 90 s after boot the box opens an open Wi-Fi network named
   **`ambivisionpro`** for **10 minutes**:
   - connect the computer that will run the web remote to `ambivisionpro`;
   - start the remote (§5) with `AMBI_IP=10.42.0.1 npm start`;
   - in *Settings → Connection → Set up the device Wi-Fi*, enter your 2.4 GHz network name and
     password, then *Send to the device*;
   - reconnect your computer to your home network; the box joins it within a minute.

   The same access point comes back after a factory reset, or whenever the box cannot reach a known
   network 90 s after boot. Power-cycle the box to get another 10 minutes.

## 5. Run the web remote

The remote is a small Node.js server (no dependencies) that serves the web page and relays
commands to the box. Run it on any machine on the same network as the box: your computer, a
Raspberry Pi, a NAS…

```bash
npm start
```

Open **http://localhost:8080** on that machine, or **http://&lt;its-IP&gt;:8080** from your phone.
`npm run go` (macOS/Linux) prints the address to type on the phone and opens the browser.

The server finds the box automatically (broadcast). If discovery is blocked on your network, give
the address (Windows PowerShell: `$env:AMBI_IP="192.168.1.50"; npm start`):

```bash
AMBI_IP=192.168.1.50 npm start
```

Tips:

- On a phone, *Add to Home Screen* turns the remote into an app (PWA).
- *Settings → Language* switches between English and French (default: your browser language).
- No box at hand? `npm run demo` starts a simulated box, and `npm run build:demo` builds a
  standalone demo in `dist-demo/` that runs entirely in the browser.

## 6. Set up the picture: step by step

Open the **Capture** tab. The steps are numbered; steps 1 to 3 only need to be redone if the camera
or the screen moves.

### Before you start: LED strip

In the **LED** tab, check the LED type (**RGB** or **RGBW**: a wrong type garbles the whole strip),
the number of LEDs on each side and where the strip starts, then *Send to the device*. *Auto-distribute a
total* computes the sides from a total count. The box switches off while the layout is sent: switch
it back on afterwards.

### 1. Locate the screen

Show a **bright** picture full screen: the white [test pattern](public/mire.html) (link in the
step) or a bright video. Press **Detect the screen**: the box switches the LEDs off, finds the
screen corners, then measures the lens distortion. Check the result on the photo: the outline must
follow the screen edges. If needed, drag the 4 points onto the corners and press *Send the corners*.
*Rotate 90°* fixes the orientation if the camera is mounted sideways.

### 2. Lens distortion (fisheye)

The camera lens is very wide: straight screen edges look curved on the photo. The distortion is
measured automatically by step 1. *Measure automatically* redoes it; the slider fine-tunes it. The
curved outline drawn on the photo must hug the screen edges.

### 3. Zones read for the LEDs

Each LED takes the colour of a small area along the screen edge facing it. Adjust the offset and
depth of these zones; they are drawn on the photo as the box reads them.

### 4. Colour calibration

Two steps, **in order**, measured by the box's own camera on your setup. Follow the instructions
on screen (they ask you to show the white or dark-grey test pattern):

- **0. Exposure**: sets the exposure time to the projector's colour wheel (removes coloured bands on
  DLP projectors) and the camera gain range.
- **1. Camera**: makes the camera see the white screen as a true white, then evens out the tint of
  each side.

*Reset* goes back to the factory camera colours. Do not use the remote for something else while a
calibration runs.

## 7. Everyday use and settings

- **Home**: power, brightness, mode (**Screen** = follows the picture, **Ambience** = mood effects
  or a fixed colour, **Music** = reacts to sound) and the style of each mode.
- **Profile**: how the LEDs follow the picture (smoothing, mix with the average screen colour,
  eye-strain dead zone, dark-scene boost and residual white).
- **Settings**:
  - *Connection*: find the box, reload its settings, manual IP, language, box Wi-Fi;
  - *LED pace (MagicLink)*: *Original* (safe), *Fast*, or *Auto* (speeds up while the Bluetooth link
    keeps up);
  - *Automatic on and off*: the LEDs switch off after a minute without a moving picture and come
    back as soon as the picture moves again; motion threshold adjustable;
  - *Philips Hue*: enable, **press the bridge button**, then place each light around the screen
    (a light not placed around the screen follows nothing);
  - *Device*: name, time, updates, SSH, factory reset;
  - *Console & log*: everything exchanged with the box, and a raw command field.

## 8. Updates, SSH, factory reset

**Updates.** Build a signed release, then install it from the remote (*Settings → Device → Install
an update…*):

```bash
sh tools/build-firmware.sh && sh tools/release-firmware.sh   # -> firmware/release/ambivision-<version>-<build>.ambi
```

The box checks the SHA-256 and the RSA signature (`~/.ambi-keys/update_key.pem`, created on first
use, **never publish it**), installs the new version and restarts. If the new version fails to
start 3 times in a row, the box automatically goes back to the previous one. The release folder
can also be served over HTTP and set as the update URL for automatic updates.

**SSH.** In *Settings → Device → Maintenance access (SSH)*, choose a password for user `lufa`, then
`ssh lufa@<box-IP>`. The log is in `~/runtime/Logs/ambivision-libre.log`; `sudo ambi-hwcheck.sh`
runs a hardware check (camera, LEDs, IR, microphone, Wi-Fi, Bluetooth). For development, the
firmware can be pushed without rebuilding the card (key or password required):

```bash
sh tools/deploy-firmware.sh <box-IP>
```

**Factory reset** (*Settings → Device*) erases **everything**: LED setup, calibration, Hue pairing,
saved Wi-Fi networks and the SSH password. The box then opens its setup access point (§4), as when
new. Use it before giving the box away.

**Back to the original system**: power off and remove the card.

## 9. Troubleshooting

| Symptom | What to check |
|---|---|
| The remote does not find the box | same network? Try `AMBI_IP=<IP>`; find the IP in your router's client list (host name `ambivision`) |
| No `ambivisionpro` network | wait 90 s after boot; it stays 10 min only, then power-cycle the box |
| Red front LED | something is missing (camera, MagicLink…): look at *Console & log*, or SSH + `sudo ambi-hwcheck.sh` |
| LEDs stay off | Bluetooth link to the MagicLink (MagicLink powered? in range?); mode not *Off*; brightness above 0; standby after a still picture is normal |
| Wrong colours on the whole strip | LED type (RGB / RGBW) and LED counts in the **LED** tab |
| LEDs do not match the screen sides | screen corners and orientation (step 1), strip start and direction |
| Coloured bands / flicker with a DLP projector | redo *0. Exposure* |
| LEDs switch on with the projector off | raise the motion threshold in *Automatic on and off* |
| Box unreachable after a change | power-cycle; remove the card to get the original system back |

## 10. Development

```
public/      web remote (vanilla JS, PWA, no framework); protocol.js = protocol source of truth
server/      Node HTTP server + REST API + SSE stream, zero npm dependencies
firmware/    camera firmware (C++20, static binary), see firmware/README.md
os/          Armbian overlays and root file system additions, see os/README.md and docs/ARMBIAN.md
tools/       build, image, release and reference scripts; mock-device.js = fake box
test/        Node tests (protocol, detection, lens, calibration references)
docs/        PROTOCOL.md (network protocol), ARMBIAN.md (OS details)
```

```bash
npm test                         # web/protocol tests
npm run demo                     # fake box + server
make -C firmware/tests           # pure firmware modules on the host
sh tools/test-firmware.sh        # all firmware tests in an emulated ARM Debian (Docker)
```

Conventions: the server and the web page have no npm dependencies; any protocol change comes with
a test in `test/protocol.test.js`; after changing `public/`, run `npm run build:demo` and check the
demo. Interface strings are written in English in the code; translations live in
`public/i18n.js` (`t('English text')`, `data-i18n` in HTML).

**Never commit** signing keys (`~/.ambi-keys`), SD images, or settings backups taken from a box
(they contain Wi-Fi passwords and the Hue key).

## Disclaimer

Not affiliated with the maker of AmbiVision. The network protocol was documented for
interoperability with hardware the author owns. Flashing a card does not modify the box; use at
your own risk.

## License

[MIT](LICENSE) © 2026 Nicolas Maréchal.

The firmware binary statically links third-party libraries under their own licenses: OpenCV
(Apache 2.0), libjpeg-turbo (BSD-style / IJG), musl (MIT) and alsa-lib (LGPL 2.1). If you
distribute a built binary or SD image, include their notices; for alsa-lib, the LGPL is satisfied
because this repository and `tools/build-toolchain.sh` let anyone rebuild and relink the binary.
Armbian/Debian packages in the SD image keep their own licenses.
