# AmbiVision Open

An open replacement for the software of the **AmbiVision Pro** camera-based ambilight box:

- **Firmware** for the camera unit (`firmware/`): a full rewrite of the original `ambivision35`
  program in C++20 (no Qt), shipped as a single static ARM binary.
- **Operating system** (`os/`, `tools/make-armbian-sd.sh`): a recent, maintained Armbian (Debian
  trixie, mainline 6.18 kernel) that boots **from a microSD card**. The internal eMMC is never
  touched: remove the card and the box boots its original system again.
- **Remote** (`public/`, `server/`, `desktop/`, `mobile/`): replaces the abandoned *AmbiVision PRO
  Wizard* mobile app. One interface, in English or French, available as:
  - a **phone app** for Android and iOS that talks to the box directly over Wi-Fi;
  - a **desktop app** for macOS, Windows and Linux;
  - a **web page** served by the box itself at `http://ambivision.local`, for any browser (or by a small Node.js
    server on any machine).

It speaks the original network protocol (UDP/TCP port 45457), so the web remote also drives a box
that still runs the original firmware (with fewer features).

> **Status:** hobby project, used daily on one box. No warranty. The box works with the original
> LED controller ("MagicLink") over Bluetooth; reprogramming the MagicLink itself is out of scope. It can
> also drive a [WLED](https://kno.wled.ge/) controller over Wi-Fi instead, for a denser and faster strip
> ([section 8](#8-hardware-upgrade-a-denser-faster-led-strip-with-wled)).

## What you get

| | Original firmware | AmbiVision Open |
|---|---|---|
| Remote | abandoned phone app, no longer installs | served by the box at `http://ambivision.local`, Android / iOS app, desktop app (macOS, Windows, Linux), EN/FR |
| Screen corners | manual | automatic detection by the box, fine-tune with a finger on the camera photo |
| Fisheye lens | ignored | lens distortion measured and corrected (capture zones follow the curved edges) |
| Colour calibration | "Not supported yet" | guided exposure + camera calibration, run by the box, which can show the test pattern by itself on a Cast device |
| Capture | 640×480 | 1280×720, ~30 frames/s |
| Standby | brightness thresholds | moving-picture detection whose threshold adapts to the camera noise of the room (no wake-ups from sun, clouds, dawn or dusk); live gauge in the remote |
| Dark scenes | | adjustable residual white, no red drift from the LEDs' own reflection on the screen |
| LED strip | MagicLink over Bluetooth: at most ~11 frames/s, 511 LEDs | MagicLink, or a WLED controller over Wi-Fi: ~30 frames/s, up to 2048 LEDs |
| Philips Hue | broken pairing | guided pairing, light placement, light state restored after sync |
| Voice assistants | | Google Home, Alexa, Apple Home and Home Assistant over Matter, locally (optional bridge, `integrations/matter/`) |
| Setup | | runs from a microSD or installs on the eMMC (with a backup of the original system); Wi-Fi access point when unconfigured, Wi-Fi password sent encrypted; full factory reset |
| Maintenance | | SSH (password chosen in the remote), signed updates with automatic rollback |

## Contents

1. [Requirements](#1-requirements)
2. [Get the image](#2-get-the-image)
3. [Write the image to the card](#3-write-the-image-to-the-card)
4. [First boot and Wi-Fi setup](#4-first-boot-and-wi-fi-setup)
5. [Get the remote](#5-get-the-remote)
6. [Set up the picture: step by step](#6-set-up-the-picture-step-by-step)
7. [Everyday use and settings](#7-everyday-use-and-settings)
8. [Hardware upgrade: a denser, faster LED strip with WLED](#8-hardware-upgrade-a-denser-faster-led-strip-with-wled)
9. [Updates, SSH, factory reset](#9-updates-ssh-factory-reset)
10. [Troubleshooting](#10-troubleshooting)
11. [Development](#11-development)

---

## 1. Requirements

**Hardware**

- An AmbiVision Pro box (camera unit + MagicLink LED controller + LED strip), or the camera unit with a
  WLED controller and strip ([section 8](#8-hardware-upgrade-a-denser-faster-led-strip-with-wled)).
- A **microSD card** and a card reader: 4 GB or more to run from the card, **16 GB or more** for the
  eMMC installer (it keeps a backup of the original system). Class 10 / A1 recommended.
- A 2.4 GHz Wi-Fi network (the box does not support 5 GHz).

**Two ways to install** — pick one:

| | Run from the microSD | Install on the internal memory (eMMC) |
|---|---|---|
| Image | `ambivision-<version>-sd.img.xz` | `ambivision-<version>-emmc-installer.img.xz` |
| What happens | the box boots the new system from the card | the card backs up the eMMC, copies the new system to it, checks it and powers off |
| The card | stays in the box | is removed afterwards (keep it: it holds the backup) |
| Original system | untouched: remove the card to get it back | replaced (backup on the card, see §9) |
| Best for | trying it out | permanent use |

**Software on your computer**

| | macOS | Windows | Linux |
|---|---|---|---|
| Write the card | `tools/write-sd.sh`, [balenaEtcher](https://etcher.balena.io/) or [Raspberry Pi Imager](https://www.raspberrypi.com/software/) | balenaEtcher or Raspberry Pi Imager | `tools/write-sd.sh`, balenaEtcher or Raspberry Pi Imager |
| Remote | nothing: a browser is enough (§5) | same | same |
| Run the web remote from the source code (optional) | [Node.js](https://nodejs.org/) 18+ | Node.js 18+ | Node.js 18+ |
| Build the image yourself (optional) | [Docker Desktop](https://www.docker.com/products/docker-desktop/) or [colima](https://github.com/abiosoft/colima) | [WSL 2](https://learn.microsoft.com/windows/wsl/install) (Ubuntu) + Docker Desktop with WSL integration | Docker Engine |

## 2. Get the image

### 2.1 Download a release (easiest)

From the [Releases](../../releases) page, download the image you chose (`…-sd.img.xz` or
`…-emmc-installer.img.xz`) and its `.sha256` file. Release images contain **no Wi-Fi and no SSH
key**: the box opens its setup access point on first boot (§4), and SSH is enabled from the remote.

The image holds the remote too (§5): the source code is only needed to build things yourself.

### 2.2 Or build it yourself

The image is built from the **official Armbian image** for the Orange Pi Zero Plus 2 H3 (the board
inside the camera unit). The script downloads it, checks its SHA-256 and GPG signature, then adds
the device tree overlays (camera, LEDs, IR, microphone, Bluetooth), the packages the firmware needs
and the firmware itself. Everything runs in Docker; nothing is installed on your computer.

You also need `git`, `curl`, `openssl` and `xz` (already there on Linux and WSL; on macOS:
`brew install xz`). On Windows, run every `sh …` command **inside the WSL terminal**, in a clone
that lives in the WSL file system (`~/…`, not `/mnt/c/…`). On Apple Silicon with colima:
`colima start --cpu 4 --memory 6`.

```bash
git clone https://github.com/nipmarsh/AmbiVisionOpen.git
cd AmbiVisionOpen
sh tools/build-toolchain.sh   # first time only: cross compiler + libraries (~30-60 min, ~/.ambi-toolchain)
```

Then build the image you want:

```bash
sh tools/make-armbian-sd.sh sd      # run from the card  -> ~/.ambi-armbian/armbian-ambi.img
```

```bash
sh tools/make-armbian-sd.sh emmc    # eMMC installer     -> ~/.ambi-armbian/armbian-ambi-emmc-installer.img
```

The script builds the firmware first. Optional variables, set in front of the command:

| Variable | Effect |
|---|---|
| `AMBI_WIFI_SSID=… AMBI_WIFI_PSK=…` | pre-configures your Wi-Fi (never printed, stored mode 600). Without it, the box opens its setup access point (§4) |
| `AMBI_SSH_KEY=~/.ssh/id_ed25519.pub` | authorises your SSH key for user `lufa` (with full sudo). Without it, SSH works once you have chosen a password in the remote |
| `AMBI_SETTINGS=path/to/settings` | restores a settings file saved from a box (it contains your Hue key: keep it private) |
| `AMBI_EMMC_NO_BACKUP=1` | (`emmc` only) do not back up the eMMC before replacing it |
| `AMBI_NO_FIRMWARE=1` | OS only, without the firmware |

Example: `AMBI_WIFI_SSID="MyHome" AMBI_WIFI_PSK="secret" sh tools/make-armbian-sd.sh emmc`

Images built with your Wi-Fi or SSH key are personal: do not share them. `tools/package-release.sh`
builds both clean images, the signed firmware update, the demo, the Android app and the license notices for a
public release in `dist/release-<version>/`.

> The first build creates an update signing key in `~/.ambi-keys/` (see §9). Back it up: boxes
> flashed with your images only accept updates signed with it.

## 3. Write the image to the card

**Everything on the card is erased.** `.img.xz` files can be written as they are, no need to unzip.

### balenaEtcher or Raspberry Pi Imager (macOS, Windows, Linux)

- **balenaEtcher**: *Flash from file* → choose the image → choose the card → *Flash*.
- **Raspberry Pi Imager**: *Choose OS* → *Use custom* → choose the image → choose the card →
  *Next* → **No** to OS customisation → *Yes*.

On Windows, a self-built image is in the WSL file system: open `\\wsl$\Ubuntu\home\<user>\.ambi-armbian\`
in Explorer.

### Command line (macOS and Linux)

```bash
diskutil list        # macOS: find the card, e.g. disk4
lsblk                # Linux: find the card, e.g. /dev/sdb
```

```bash
sudo sh tools/write-sd.sh disk4 ~/Downloads/ambivision-1.0-sd.img.xz   # a downloaded release (checks its .sha256)
```

```bash
sudo sh tools/write-sd.sh /dev/sdb emmc   # the eMMC installer you built (or "sd" for the card image)
```

The script refuses system disks and non-removable devices.

### Accessing the microSD slot of the camera unit

The microSD slot is inside the camera unit:

1. **Unplug the camera unit** (power off before opening).
2. Remove the **4 screws** of the case; it then opens easily.
3. **Open it slowly**: the power cables go from one half of the case to the other, and opening too fast
   can pull them out of their connectors.
4. Insert the card, close the case and screw it back. The same steps apply to remove the card
   (after an eMMC install, or to go back to the original system).

### Installing on the eMMC

1. Write the **installer** image to a 16 GB+ card, insert it in the unplugged box (see
   [Accessing the microSD slot](#accessing-the-microsd-slot-of-the-camera-unit)), power it on.
2. The front LEDs alternate red / green while it works: first boot (~2 min), backup of the original eMMC, then the
   copy and its verification — **15 to 30 minutes in all. Do not unplug the box.**
3. **Green steady, then the box powers off**: done. Remove the card and power the box on again: it
   now boots from the eMMC, then goes on with §4.
   **Red steady**: nothing was installed (or the copy failed its check); the log is on the card in
   `/boot/ambi-emmc-install.log` (readable from any computer only on Linux; otherwise boot the card
   again and look at it over SSH). The box still boots its previous system without the card.
4. Keep the card: it holds the backup of the original system (§9). Booted again, an installer card
   that already did its job does nothing.

## 4. First boot and Wi-Fi setup

1. Unplug the camera unit, insert the card (see
   [Accessing the microSD slot](#accessing-the-microsd-slot-of-the-camera-unit); after an eMMC install,
   no card), plug it back in.
   The H3 boots from the microSD when there is one, else from the eMMC. The first boot takes about
   2 minutes (the file system is expanded, SSH host keys are created).
2. The green front LED means the firmware is running; red means a problem (see §10).
3. **If you pre-configured Wi-Fi**, the box joins your network: go to §5.
4. **Otherwise**, about 90 s after boot the box opens an open Wi-Fi network named
   **`ambivisionpro`**:
   - connect your phone or computer to `ambivisionpro`;
   - open **http://10.42.0.1** in its browser: the box serves the remote itself (older images: start the remote of
     §5 on a computer with `AMBI_IP=10.42.0.1 npm start`);
   - in *Settings → Connection → Set up the device Wi-Fi*, enter your 2.4 GHz network name and
     password, then *Send to the device*;
   - reconnect your computer to your home network; the box joins it within a minute or two.

   The network name and password are **encrypted** before they are sent (`ambivisionpro` itself is
   open, so anyone nearby could otherwise read them); the result line says *Sent encrypted*.
   If the box cannot join your network (wrong password, 5 GHz-only network), `ambivisionpro` comes
   back so you can try again. With no saved network it stays open; otherwise it closes after 10
   minutes and the box retries your network. It also comes back after a factory reset, or whenever
   the box cannot reach a known network 90 s after boot.

## 5. Get the remote

### In the browser: http://ambivision.local

Nothing to install: the box serves the remote. On the same network, open **http://ambivision.local** in Chrome (or
any browser), or `http://<IP of the box>`. The browser says "Not secure" because it is plain HTTP on your own
network. There is no password: anyone on your network can use it, as with the original app.

A box installed with a release before 1.2.0 needs it added once. Install the latest update first (§9), then, from a
computer with Node.js and the source code (`git clone https://github.com/nipmarsh/AmbiVisionOpen.git`), over SSH (§9):

```bash
sh tools/install-web.sh lufa@<IP of the box>
```

If it says that Node.js is missing on the box, run `sh tools/install-matter.sh lufa@<IP of the box>` first. Later updates
bring the new versions of the remote by themselves.

### Desktop app (macOS, Windows, Linux)

The easiest way: download **AmbiVision Pro** from the [Releases](../../releases) page and install it
(`.dmg` for macOS, `.exe` for Windows, `.AppImage` or `.deb` for Linux). It contains the remote and its
bridge server: open it, it finds the box on its own. While it runs, a phone on the same Wi-Fi can also
use the remote: *File → Phone address…* shows the address to open.

The apps are not signed with a paid developer certificate, so the first launch is blocked once:
macOS: open the app once (macOS says it cannot verify it, press *Done*), then *System Settings → Privacy &
Security*, *Open Anyway* at the bottom, and confirm; Windows: *More info* → *Run anyway*.

To build them yourself: `cd desktop && npm install && npm run dist` (installers in `desktop/dist/`;
each system builds its own: macOS for `.dmg`, Windows for `.exe`). The GitHub workflow
`.github/workflows/desktop.yml` builds all three and attaches them to the release of a `v*` tag.

**Updates.** The app checks the [Releases](../../releases) page at start-up, then every 4 hours
(*Check for updates…* in the *AmbiVision Pro* menu on macOS, *Help* on Windows and Linux). On Windows
and with the Linux `.AppImage`, a new version downloads in the background (progress bar), then a banner
offers *Restart now*; otherwise it installs when the app is closed. On macOS and with the `.deb`, the
banner only says a new version exists and opens its release page: an unsigned macOS app cannot replace
itself (Apple's updater requires a Developer ID signature and notarization), and a `.deb` needs root.

To publish a version of the desktop app: raise `version` in `desktop/package.json`, commit, then push a
tag of the same number (`git tag v1.2.0 && git push origin v1.2.0`). The workflow refuses a tag that does
not match, builds the three systems and attaches the installers, the `.zip` (macOS), the `.blockmap`
files and `latest.yml` / `latest-mac.yml` / `latest-linux.yml` to the release. The updater reads those
from the **latest** release, so every release marked latest must carry them (firmware files go on the
same release). To try an update without publishing anything, serve a folder holding a `latest*.yml` and
its installer over HTTP and start the app with `AMBI_UPDATE_FEED=http://<host>:<port>/`
(`AMBI_UPDATE_INSTALL=1` also installs in place on macOS, for a locally signed build).

### Phone app (Android, iOS)

**AmbiVision Pro** also exists as a phone app that talks to the box directly over Wi-Fi: no computer
needed. Android: install the `.apk` from the [Releases](../../releases) page (allow installing apps
from your browser or file manager when asked). iOS: build it with Xcode (below); Apple only allows
installing apps through the App Store, TestFlight or Xcode.

The app finds the box on its own (it sweeps the local network) and keeps the last address. On first
launch iOS asks to access the local network: answer **Allow**, otherwise the box cannot be found. To
set up the box's Wi-Fi from the phone, join the `ambivisionpro` network first (§4). Firmware updates
(`.ambi`) are installed from the desktop app or the Node server, not from a phone.

Build them yourself (`mobile/`, Capacitor):

```bash
cd mobile && npm install
npm run android            # needs JDK 21 + Android SDK -> android/app/build/outputs/apk/debug/
npm run ios                # needs Xcode: opens the project, then Run on a simulator or your iPhone
```

An iPhone build with a free Apple ID works for 7 days; a paid Apple Developer account (99 $/year) is
needed for longer or for TestFlight / App Store.

### From the source code (any machine with Node.js)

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
total* computes the sides from a total count. The box applies the new layout without switching off.

### 1. Locate the screen

Show a **bright** picture full screen: the white test pattern or a bright video. The box serves the test pattern
itself: open `http://ambivision.local:8080/` (or `http://<IP of the box>:8080/`) full screen on the projector (Google
TV, a browser on the source...); its colour then follows the remote, from any remote (phone app included).
[public/mire.html](public/mire.html) is the same pattern, changed by hand.

With a Cast device (streaming box, Chromecast, TV or projector with Cast, any brand), the box can do this alone: under
*Show the test pattern on*, search, then choose the device you watch films on (another path to the screen can change
the colours). Each step then opens the pattern, switches its colour and closes it at the end. Whatever the device is
playing stops, and nothing is cast until you choose one. This needs a box that serves the remote (§5). Devices without
Cast (Apple TV, Fire TV, a computer, a console) use the page's address above.

Press **Detect the screen**: the box switches the LEDs off, finds the
screen corners, then measures the lens distortion. Check the result on the photo: the outline must
follow the screen edges. If needed, drag the 4 points onto the corners and press *Send the corners*.
If the camera is mounted upside down or sideways, choose under *Top of the screen on the photo* the side of the
photo where the top of the screen is (Top, Right, Bottom, Left): "Top" is then written along that edge.

### 2. Lens distortion (fisheye)

The camera lens is very wide: straight screen edges look curved on the photo. The distortion is
measured automatically by step 1. *Measure automatically* redoes it; the slider fine-tunes it. The
curved outline drawn on the photo must hug the screen edges.

### 3. Zones read for the LEDs

Each LED takes the colour of a small area along the screen edge facing it. Adjust the offset and
depth of these zones; they are drawn on the photo as the box reads them.

### 4. Colour calibration

Two steps, **in order**, measured by the box's own camera on your setup. Follow the instructions
on screen (they ask for the white test pattern, then its colours, which the box switches by itself):

- **0. Exposure**: sets the exposure time to the projector's colour wheel (removes coloured bands on
  DLP projectors) and the camera gain range.
- **1. Camera**: makes the camera see the white screen as a true white, measures how it sees red, green and blue,
  then evens out the tint around the screen.

*Reset* goes back to the factory camera colours. Do not use the remote for something else while a
calibration runs.

## 7. Everyday use and settings

- **Home**: power, brightness, mode (**Screen** = follows the picture, **Ambience** = mood effects
  or a fixed colour, **Music** = reacts to sound) and the style of Ambience and Music.
- **Profile**: how the LEDs follow the picture, three settings only: smoothing, mix with the average screen
  colour (taken from the centre of the screen, where the LEDs' own light does not reach) and *Residual white in
  the dark*, a faint white added to the LEDs in dark scenes (0 = fade to black). Presets (*Fast*, *Balanced*,
  *Soft*, *Single colour*) set the first two in one tap; values that match none show *Custom*. The original app's
  capture styles were such presets: the box folds the one it was on into the settings once.
- **Settings**:
  - *Connection*: find the box, reload its settings, manual IP, language, box Wi-Fi;
  - *LED strip output*: **MagicLink** (original controller, Bluetooth) or **WLED** (see section 8), and live
    statistics of the link (frames per second, delays);
  - *Automatic on and off*: the LEDs switch off after a delay without a moving picture (1 min by
    default) and come back as soon as the picture moves. A live gauge shows what the camera sees:
    camera noise (hatched), measured motion (bar) and the wake-up threshold (yellow line). Three
    sensitivity presets; the threshold rises by itself when the camera "fizzes" in dim light;
  - *Philips Hue*: enable, **press the bridge button**, then place each light around the screen
    (a light not placed around the screen follows nothing);
  - *Device*: name, time, updates, SSH, factory reset;
  - *Log*: everything exchanged with the box (→ sent, ← received).

**Google Home, Alexa, Apple Home, Home Assistant**: an optional Matter bridge, run on an always-on machine of the
network, shows the box as three devices (*Ambilight*, *Ambiance* with its colour, *Musique*) that the assistants
drive locally: "Hey Google, turn on Ambilight". Set-up and pairing: [integrations/matter](integrations/matter/README.md).

## 8. Hardware upgrade: a denser, faster LED strip with WLED

Optional. The original MagicLink keeps working and stays supported; this replaces it when you want more.

**Why.** The MagicLink receives the colours over Bluetooth, and its radio link caps at about **11 frames
per second** for ~200 LEDs (measured; the limit is the Bluetooth module, not the box). The original strip
also has only 30 LEDs per metre. A [WLED](https://kno.wled.ge/) controller (an ESP32 on your Wi-Fi)
receives the colours from the box over Wi-Fi ([DDP](http://www.3waylabs.com/ddp/), UDP port 4048), at
the camera's ~30 frames/s, for up to 2048 LEDs (for 30 frames/s on one data output, stay under ~900 LEDs:
a WS281x strip needs 30 µs per LED).

**Parts** (example used on a 100" 16:9 screen, about 7 m around: 415 LEDs):

| Part | Choice | Notes |
|---|---|---|
| LED strip | **WS2815, 12 V, 60 LEDs/m**, IP30 (e.g. BTF-LIGHTING, 2 × 5 m) | 12 V: much less voltage drop than a 5 V strip over 7 m; WS2815 has a backup data line (one dead LED does not cut the rest). 96 or 144 LEDs/m also work, with a bigger power supply |
| Controller | an ESP32 board sold **with WLED installed** for 5–24 V strips (e.g. BTF-LIGHTING SP803E) | any ESP32 flashed with WLED does the job |
| Power supply | **12 V, 10 A (120 W)** brick with a 5.5 × 2.1/2.5 mm jack | a 60 LEDs/m WS2815 strip draws up to ~1.2 A per metre at full white; WLED's limiter keeps it below the supply's rating |

**Wiring**

1. Plan the strip around the screen, starting where you like (the start is set in the remote); cut only on
   the marked cut lines, and keep the data arrows pointing away from the controller.
2. Strip → controller: **+12 V**, **GND**, **DI** (data in) to the controller's data output. The WS2815's
   4th wire **BI** (backup in) goes to **GND** at the start of the strip.
3. Over several metres, also bring +12 V and GND from the supply to the far end of the strip (power
   injection), with wires thick enough for the current; all grounds together. If the controller's
   output terminal is not rated for the full current, feed the strip straight from the supply and take
   only data and ground from the controller.

**WLED setup** (once, from a phone or a computer)

1. Power the controller. Join its Wi-Fi network **WLED-AP** (password `wled1234`), open
   <http://4.3.2.1>, and enter your home Wi-Fi (**2.4 GHz**, the same network as the box).
2. **Config → LED Preferences**: LED type *WS281x*, colour order **GRB**, data GPIO as printed on the
   controller (16 on the SP803E), *Length* = your number of LEDs. *Automatic Brightness Limiter*: maximum
   current about **8000 mA** for a 10 A supply, LED current of a WS2815. Save, then check on WLED's main page
   that the whole strip lights up in the right colours (red shows red).
3. **Config → Sync Interfaces → Realtime**: *Receive UDP realtime* on, *Use main segment only* off,
   *Force max brightness* on (the box's brightness setting then rules), *Disable realtime gamma correction*
   left on (the box's colours are already calibrated: a gamma on top, even WLED's recommended 2.8, spoils
   them). Save.
4. Switch WLED **off** on its main page, and untick *Turn LEDs on after power up* (LED Preferences): the box's
   colours still show (WLED's realtime mode works while it is off), and if the box stops sending, the strip
   goes dark after ~2.5 s instead of showing WLED's own effect.
No fixed IP address is needed: the controller can stay on DHCP.

**In the remote:** *Settings → LED strip output → WLED*, *Search for WLED controllers* (the box looks for them
on its network by mDNS), then tap yours. The box remembers it by its MAC address: if your router later gives it
another address, the box finds it again by itself within a minute. Entering the address by hand still works
(a comma typed on a phone keypad counts as a dot). The status line shows its LED count and version; the box adopts WLED's LED count and spreads it
over the sides. Then, in the **LED** tab, set the LEDs per side and the strip start as usual (the RGB / RGBW
type is not used with WLED: the colour order is set in WLED). Redo
*4. Colour calibration* for the new strip, then set the *White balance of the strip* (**LED** tab) by eye: show white on
the strip, look at the light on the wall next to something white, and move the **temperature** (too yellow or too blue)
and the **tint** (too green or too pink, for a coloured wall) until it looks white. This card only shows with WLED: the
MagicLink strip keeps the shaping of its own controller. *MagicLink* in the same place switches back at any time; while WLED is in use the box leaves the
MagicLink alone.

## 9. Updates, SSH, factory reset

**Updates.** Download the `.ambi` file from the [Releases](../../releases) page and install it from the remote
(*Settings → Device → Install an update…*). A box only accepts updates signed with the key of its image: with an image
you built yourself, build the update too:

```bash
sh tools/bump-build.sh && sh tools/release-firmware.sh       # -> firmware/release/ambivision-<version>-<build>.ambi
```

The remote follows the update: download progress, signature check, installation, restart, then
*Updated to build N*. The firmware build number is shown in *Settings → Device*.

The box checks the SHA-256 and the RSA signature (`~/.ambi-keys/update_key.pem`, created on first
use, **never publish it**), installs the new version and restarts. If the new version fails to
start 3 times in a row, the box automatically goes back to the previous one. The release folder
can also be served over HTTP and set as the update URL for automatic updates.

The box also looks for a new version on GitHub every 6 hours. *Settings → Device* of its own remote (`http://ambivision.local`)
shows it with an *Install* button; with *Automatic updates* on, it installs by itself once the LEDs are off or in standby.

**SSH.** In *Settings → Device → Maintenance access (SSH)*, choose a password for user `lufa`, then
`ssh lufa@<box-IP>`. The log is in `~/runtime/Logs/ambivision-libre.log`; `sudo ambi-hwcheck.sh`
runs a hardware check (camera, LEDs, IR, microphone, Wi-Fi, Bluetooth). For development, the
firmware can be pushed without rebuilding the card (key or password required):

```bash
sh tools/deploy-firmware.sh <box-IP>
```

**Factory reset** (*Settings → Device*) erases **everything**: LED setup, calibration, Hue pairing,
saved Wi-Fi networks and the SSH password. Only the pairing with the strip controller (MagicLink) is kept:
when it reconnects, the box reads the LED count from it again. The box then restarts (front LED red for a moment) and
opens its setup access point (§4) as soon as it is up, as when new. Use it before giving the box away.
(Removing the SSH password needs an image from 2026-12-04 or later; on an older card, reflash it.)

**Back to the original system**: running from the card, power off and remove it. After an eMMC
install, the original system is in `/home/lufa/emmc-backup/emmc-<date>.img.gz` on the installer card
(with its `.sha256`). To put it back, boot that card again (it does not reinstall) and, over SSH:

```bash
sudo sh -c 'gzip -dc ~lufa/emmc-backup/emmc-*.img.gz | dd of=/dev/mmcblk2 bs=4M conv=fsync'
```

Check the eMMC name first with `lsblk` (the eMMC is the disk with `boot0`/`boot1` partitions, not
the card). On a Linux computer, the backup file can also be copied from the card directly.

## 10. Troubleshooting

| Symptom | What to check |
|---|---|
| The remote does not find the box | same network? Try `AMBI_IP=<IP>`; find the IP in your router's client list (host name `ambivision`) |
| No `ambivisionpro` network | wait 90 s after boot; if a network is saved, it closes after 10 min: power-cycle the box |
| Red front LED | something is missing (camera, MagicLink…): look at *Settings → Log*, or SSH + `sudo ambi-hwcheck.sh` |
| LEDs stay off with WLED | *Settings → LED strip output* says whether WLED answers; WLED's *Receive UDP realtime* must be on; same Wi-Fi; *Search for WLED controllers* again if it is not listed |
| LEDs stay off | Bluetooth link to the MagicLink (MagicLink powered? in range?); mode not *Off*; brightness above 0; standby after a still picture is normal |
| Wrong colours on the whole strip | LED type (RGB / RGBW) and LED counts in the **LED** tab |
| LEDs do not match the screen sides | screen corners and orientation (step 1), strip start and direction |
| Coloured bands / flicker with a DLP projector | redo *0. Exposure* |
| LEDs switch on with the projector off | *Automatic on and off*: choose *Not very sensitive*; the gauge shows whether the motion bar crosses the line |
| LEDs go to standby during a calm scene | choose *Very sensitive* or lengthen the delay |
| Dark scenes: LEDs too dark or too bright | *Profile → Residual white in the dark* |
| `http://ambivision.local` does not open | type `http://` in full; same network, and no guest network? Some Android phones and corporate networks do not resolve `.local`: use `http://<IP of the box>` |
| The Mac app does not find the box | *System Settings → Privacy & Security → Local Network*: turn *AmbiVision Pro* on (its log shows `EHOSTUNREACH`) |
| The phone app does not find the box | phone on the same Wi-Fi as the box; iOS: *Settings → AmbiVision → Local network* must be on |
| Box unreachable after a change | power-cycle; remove the card to get the original system back |

## 11. Development

```
desktop/     desktop app (Electron) wrapping the web remote and its server
mobile/      Android / iOS app (Capacitor): the web remote + bridge.js + the native AmbiNet UDP plugin
public/      web remote (vanilla JS, PWA, no framework); protocol.js = protocol source of truth,
             net-client.js = network client shared by the Node server and the phone app
server/      Node HTTP server + REST API + SSE stream, zero npm dependencies
firmware/    camera firmware (C++20, static binary), see firmware/README.md
integrations/ optional Matter bridge (Google Home, Alexa, Apple Home, Home Assistant)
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
sh tools/test-emmc-installer.sh  # eMMC installer against a fake eMMC (Docker)
sh tools/smoke-update.sh         # signed updates end to end: emulated firmware + fake releases (Docker)
sh tools/smoke-cast.sh           # test pattern on a fake Cast device, end to end (Docker)
sh tools/package-release.sh      # all the files of a GitHub release except the desktop installers (made by the CI)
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

Copyright © 2026 Nicolas Maréchal. Released under the [GNU General Public License v3.0 or later](LICENSE)
(GPL-3.0-or-later): you may use, study, modify and share this software, and any modified version you
distribute must stay under the GPL with its full source code.

An [app store exception](LICENSE-APP-STORE-EXCEPTION) (GPL section 7 additional permission) allows
distribution through the App Store, Google Play and similar stores despite their terms of use, as long
as the complete source stays available under the GPL.

The author, as the copyright holder, may also offer this software under other terms, including
commercial ones. Contributions are welcome under the GPL; by submitting one, you agree that the author
may also distribute it under such other terms.

The firmware binary statically links third-party libraries under their own licenses: OpenCV
(Apache 2.0), libjpeg-turbo (BSD-style / IJG), musl (MIT) and alsa-lib (LGPL 2.1). If you
distribute a built binary or SD image, include their notices; for alsa-lib, the LGPL is satisfied
because this repository and `tools/build-toolchain.sh` let anyone rebuild and relink the binary.
Armbian/Debian packages in the SD image keep their own licenses.
