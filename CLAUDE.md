# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

An open replacement for both halves of the **AmbiVision Pro** ambilight box:

- **The remote**: a web UI (`public/`), served by a zero-dependency Node bridge (`server/`) and also
  shipped as an Electron app (`desktop/`) and a Capacitor app for Android/iOS (`mobile/`).
- **The camera firmware** (`firmware/`): a C++20 rewrite of the original `ambivision35` program. It
  runs as a static musl binary on Armbian trixie (kernel 6.18) on the box's Orange Pi Zero Plus 2
  (Allwinner H3, OV5640 camera). The OS image is built by `tools/make-armbian-sd.sh` from `os/`.

Both sides speak the box's original text protocol on **port 45457** (UDP by default, TCP possible),
so the original app's commands keep working. The protocol is described in `docs/PROTOCOL.md`; firmware
extensions are listed in `firmware/README.md`.

## Commands

```bash
npm start                          # bridge server, auto-discovers the box -> http://localhost:8080
npm run stop / npm run restart     # stop the running server (data/server-<PORT>.pid, else lsof on the port) / replace it
npm run demo                       # fake box (tools/mock-device.js) + server, no hardware needed
npm test                           # Node tests: node --test test/*.test.js
node --test test/protocol.test.js  # a single Node test file
npm run build:demo                 # standalone demo in dist-demo/ (run after changing public/)

make -C firmware/tests                       # pure firmware modules, native compiler, no OpenCV
make -C firmware/tests test_activity && firmware/tests/test_activity   # one firmware test
make -C firmware/tests/core portable         # core INI / JSON / SHA-256 on the host
sh tools/test-firmware.sh [bench]            # everything, incl. OpenCV tests, in emulated armhf Debian (Docker)
sh tools/build-toolchain.sh                  # once: GCC 14 + musl + libjpeg-turbo + alsa-lib + OpenCV (~/.ambi-toolchain)
sh tools/build-firmware.sh                   # -> firmware/build/ambivision (Docker, linux/arm64 container)
sh tools/build-firmware.sh clean all         # make targets are passed through

sh tools/make-armbian-sd.sh [emmc]           # SD image, or eMMC installer image (~/.ambi-armbian/)
sh tools/test-emmc-installer.sh              # installer against a fake eMMC and fake LEDs (Docker)
sh tools/smoke-wled.sh [leds] [follow]       # WLED output end to end: firmware in emulated armhf + fake WLED (follow: mDNS)
sudo sh tools/write-sd.sh <disk> [sd|emmc|file.img.xz]
sh tools/bump-build.sh                       # BUILD + 1 in firmware/src/updater.h, committed
sh tools/release-firmware.sh                 # signed .ambi update (key outside the repo); refuses a released build
sh tools/package-release.sh                  # all files of a GitHub release (images, signed update, demo, APK, licences) except the CI desktop installers

cd desktop && npm install && npm start       # Electron (npm run dist:mac|win|linux to package)
git tag v<desktop version> && git push origin v<desktop version>   # CI attaches installers + latest*.yml (ask first)
AMBI_UPDATE_FEED=http://127.0.0.1:8099/ <app binary>   # desktop updater against a local folder, not GitHub
cd mobile && npm install && npm run android  # or: npm run ios (opens Xcode)
cd integrations/matter && npm install && npm start   # Matter bridge (Google Home, Alexa): prints the pairing QR code
sh tools/smoke-cast.sh                       # test pattern on a Cast device end to end: firmware + ambi-web in emulated armhf + fake device
sh tools/smoke-update.sh                     # signed updates end to end: firmware in emulated armhf + fake releases
sh tools/smoke-github.sh                     # updates from GitHub end to end: firmware + ambi-web + fake GitHub
sh tools/build-web.sh <out.mjs>              # the remote (server/ + public/) as one file for the box; tools/install-web.sh: older box
sh tools/build-matter.sh <out.mjs>           # the bridge as one file (image, releases); tools/install-matter.sh: older box
```

Docker runs through colima on Apple Silicon: tools use `--platform linux/arm64`, the box's rootfs uses
`linux/arm/v7`. Only the home folder is mounted into colima.

Gotcha: `firmware/tests/Makefile` only rebuilds a test when its listed sources change. After editing a
header it does not list (e.g. `tests/reference_ledmapper.h`, `model.h`), delete the test binary first.
`test_ledmapper`, `test_screen` and `test_hue` need OpenCV or Linux and run only through
`tools/test-firmware.sh`.

## Remote architecture

```
browser / Electron / Capacitor WebView
   app.js ──fetch /api/* + EventSource /api/events──▶ server/index.js  (Node)   ──UDP/TCP 45457──▶ box
                                                    └▶ mobile/bridge.js (in-app) ──AmbiNet plugin──▶ box
```

- `public/protocol.js` is the **single source of truth** for the protocol: frame builders (`build.*`),
  the reply parser and state merging. It is a pure ES module shared by the browser, the server and the
  phone app. Any protocol change needs a test in `test/protocol.test.js`.
- `public/net-client.js` (`NetClient`) holds the networking logic: broadcast discovery
  (`AmbiVisionPing`), presence (ping every 5 s, offline after 16 s), sending, and state reception
  (including the raw JPEG photo after `IMAGE`). Platforms subclass it and supply only `udpSend`,
  `interfaces` and optionally `tcpWrite` / `sendWifi`:
  - `server/ambivision.js`: Node `dgram`/`net`;
  - `mobile/bridge.js`: native `AmbiNet` plugin (`AmbiNetPlugin.java` / `.swift`). iOS refuses
    broadcasts without Apple's multicast entitlement, so discovery also sweeps the subnet by unicast.
- `mobile/bridge.js` overrides `window.fetch` and `window.EventSource` to answer the same `/api/...`
  routes as `server/index.js`. As a result, **`app.js` runs unchanged on every platform**. When you add
  an API route to the server, add it to `bridge.js` too, or explain why it is desktop-only (example:
  firmware upload, because the box downloads updates over HTTP from the sender).
- Desktop updates (`desktop/updater.js`, `electron-updater`, `github` provider): checked at start-up and
  every 4 h. The state reaches `app.js` through `desktop/preload.cjs` (`window.ambiDesktop.update`), which
  shows the download progress and the "Restart now" banner. In-place install only on Windows and Linux
  AppImage: the macOS build is unsigned (no Developer ID), so macOS and `.deb` only open the release page.
  The updater reads `latest*.yml` from the **latest** GitHub release; `.github/workflows/desktop.yml`
  attaches them for a tag `v<desktop/package.json version>` and refuses any other tag. Owner/repo come from
  `desktop/electron-builder.config.cjs` (GITHUB_REPOSITORY, AMBI_GITHUB_REPO or the git remote).
- `integrations/matter/` is an optional Matter bridge (matter.js, its own `package.json`: the only place with a
  runtime npm dependency besides the apps). `mapping.js` is pure and tested by `npm test`; `bridge.js` exposes three
  bridged devices (Ambilight = capture, Ambiance = mood colour, Musique = audio) and drives the box with
  `server/ambivision.js`. Its pairing data (`.local/`) holds fabric keys: never commit it.
  On the box it runs as `ambi-matter.service` (Debian's Node 20, the newest `runtime/ambi-matter_<build>.mjs`, data in
  `/home/lufa/.ambi-matter`); releases carry it next to the binary (`latest.json` `matter`), the updater verifies and
  installs both, and the firmware relays its `status.json` to the remote as `MATTER=`.
- **The box serves the remote too** (`http://ambivision.local`, port 80): `ambi-web.service` runs the newest
  `runtime/ambi-web_<build>.mjs`, which is `server/` with `public/` embedded (`globalThis.AMBI_ASSETS`), with `AMBI_ON_BOX=1`:
  the client is `fixed` on 127.0.0.1 (no search) and the status carries `onBox` and `address` (the LAN address: show
  that one, never `ip`). `app.js` shows `ambivision.local` (`boxHost`, `boxLabel`) when the box announces it, with the
  IP beside it. Releases carry it (`latest.json` `web`); it restarts on a newer file once no update is followed.
  The name is mDNS from systemd-resolved. `server/guard.js` refuses public host names and cross-origin POSTs.
- **Updates from GitHub** (`server/releases.js`, on the box only: the firmware has no TLS): `ambi-web` finds the newest `.ambi`,
  reports it as `status.release` and passes it to the firmware's updater through `/update/`. By itself only while the LEDs are
  idle; staged files are removed after a failure, or the firmware's own 6 h check would install them during a film.
- **Test pattern on a Cast device** (`server/cast.js` protocol, `server/pattern.js` follower; on the box only): remotes talk
  only to the firmware (`CAST_SCAN`, `CAST_DEVICE`, `MIRE`, `MIRE_WANT`, renewed, 2 min expiry), `ambi-web` polls
  `/mire/state` and answers through `cast.json`, which the firmware relays as `CAST=`. So it works from the phone app too.
  In `app.js`, `castMire(c)` waits for the confirmed colour before a measurement; a failure falls back on the page opened
  by hand. Never cast before the user has chosen a device, and never take it back from someone else's application.
- `mobile/prepare.js` and `desktop/prepare.js` copy `public/` into the app. `mobile/www/` is generated:
  never edit it.
- The UI is vanilla JS with no framework and no npm dependencies (keep it that way for `server/` and
  `public/`).
  - Strings are written in English in the code and translated to French in `public/i18n.js`, with
    `t('English text')` in JS and `data-i18n` in HTML.
  - Settings are sent as `4KEY={value}` lines through `build.*`; the box answers `5` with the full
    state.
- The remote holds **no calibration or detection logic**: the box runs them (`CALIBRATE={...}`) and the
  remote starts them and shows progress. `tools/*-ref.js` are JavaScript reference implementations,
  used to produce the expected values for the firmware tests.
- **Rule: every send is confirmed before the UI says it worked.** The box answers each frame with
  `AmbiVisionOk`. `NetClient.sendConfirmed` / `runCommands` count those answers (`{sent, acked, expected}`),
  and `/api/cmd` and `/api/raw` return them. In `app.js`, every command goes through `send()` (`cmd`,
  `batch`): it drives the `#syncState` mark in the status pill and toasts on a missing answer. A success
  message ("applied", "set") is shown only when `confirmed(r)` is true, never just after sending. An effect
  the box applies later (SSH password, Wi-Fi, update, calibration, reset) must report a result the remote
  waits for (a sequence number, a phase, a build number, going offline), with a time limit and a message
  when it runs out. To re-read the state, use `readState()`, which resolves when a new state has arrived.
- **Settings are kept to the few that change the result for a user** (2026-12-10 audit, replayed films): no capture
  styles (folded into the profile by `fx::foldCaptureStyle`), anti-flash, output rate, dark boost, wall colour presets
  (replaced by the white balance's tint), brightness thresholds, network monitoring, manual camera gains, Hue change threshold, motion "adapt" toggle.
  The firmware still accepts the original keys. Before adding a setting, measure what it changes.
- **Rule: every job longer than about a second shows that it is running.** Use a progress bar when the
  progress can be measured (`job().set(text, pct)`, `wizard.progress`, the update bar), otherwise a
  spinner (`job(text)`, `wizard.busy`, the `.spin` class). End it with a result message, including on
  failure or timeout.

## Firmware architecture (`firmware/src/`)

The code has no Qt. A small in-house core (`core/`) provides the `epoll` loop, sockets, an HTTP client,
processes, a QSettings-compatible INI reader/writer, ALSA, JSON and SHA-256. OpenCV 4 is trimmed down
(core, imgproc, imgcodecs) and uses NEON.

**Pure modules** have no OS dependency and no OpenCV, and are tested on the host: `magiclink_proto`,
`remote_proto`, `audio_fx`, `effects`, `activity`, `calib`, `calib_auto`, `lens.h`, `lens_fit`,
`hue_state`, `hue_zone.h`, `seal`, `ddp`, `mdns`, `mire` and `camnode.h` (which `/dev/videoN` is the camera: the number changes from boot to boot). Keep new algorithms in this form whenever possible.

**Threads and ownership**:
- `App` (`app.cpp`): main `core::Loop`, the 45457 server, the test pattern page on HTTP 8080 (`mire.cpp`, colour set
  by `MIRE=`: the projector opens the box, so it follows from every remote, the phone app included), and the glue between the modules (MagicLink,
  Hue, microphone, IR, front LEDs, updater). Settings live in `DeviceConfig` (`model.h`), whose field
  names follow the keys of the original settings file. `settings_store` reads and writes that file,
  keeping unknown keys.
- `Engine` (`engine.cpp`) is the real-time capture thread: camera → `LedMapper` → `fx::Smoother` →
  `onLeds` callback, called **in the capture thread**.
  - Slow work runs on worker threads, each on a copy of the picture: JPEG photo, screen search, motion
    analysis (`motionJob_`). Results come back to the main loop through callbacks.
  - Sensor gain writes over I²C run on their own gain thread.
- `MagicLink` (`magiclink.cpp`) is the transport thread to the strip controller (STM32 behind Bluetooth
  RFCOMM at 921600 baud, or UDP 45450 over Wi-Fi).
  - Pacing: a fixed 5 ms pause per 127-byte packet (the original's cumulative pauses halved the rate) and a
    gap before each frame widened by the controller's error counter; "last frame wins": a frame is encoded
    only when its slot opens.
  - Identical frames are resent only as a keep-alive.
  - The Bluetooth link caps at about 11 frames/s for 209 LEDs in 24 bits (~7 kB/s, measured with no pause
    at all): the limit is the radio module, not the STM32 code.
- `Wled` (`wled.cpp`, packets in the pure `ddp.cpp`) is the alternative output (`WLED= e{1} a{ip}`): DDP over
  UDP 4048 to an ESP32 running WLED, sent straight from the capture thread with the MagicLink's side tables
  (no colour order or escaping). While it is enabled the MagicLink is held closed. LED ceiling:
  511 with the MagicLink, 2048 with WLED (`rp::maxLeds`). Controllers are found by mDNS (pure `mdns.cpp`,
  `WLED_SCAN`) and followed by their MAC when DHCP moves them. `sh tools/smoke-wled.sh` runs it end to end.
  The engine also hands it the smoothed colours × 256 (`fine`): `ddp::mapStripFine` goes through float tables
  (`ml::FineLuts`) and rounds once, at the end, with a hysteresis (`ddp::HOLD`, set from the remote:
  `WLED_OUTPUT= h{hundredths}`). An ordered dither (dark fades moving one LED at a time) was removed: by eye it
  disturbed the spatial smoothing. Below 6 levels of blue (the residual white) each LED takes the combination of levels closest to its
  colour, not each channel's nearest: white came out 4, 2, 1, yellow (blue 1.4 rounded to 1).
  It gets the MagicLink's output curve 0 (green ~82 %, blue ~78 %: the strip's white balance), so WLED and the
  MagicLink show the same colours; as the straight line the table rounds (`buildFineLuts`): interpolating the rounded
  table made steps that changed the hue of dark levels. The camera does not judge the LEDs' white like the eye (a camera measurement of
  it, `CALIBRATE={strip}`, gave a green white and was removed): the temperature (`LED_WHITE k{}`) and the green–magenta tint (`t{}`, for a coloured wall, which the temperature cannot correct) are set by eye.

**Per-frame capture pipeline**:
1. The camera captures 1280×720 YU12 at about 30 fps, falling back to 640×480.
   - Everything stored or exchanged uses a **logical 640×480 frame**, the full 4:3 field of the sensor:
     corners (`TRACKING_POINTS`), lens centre and `k`, the photo as placed by the UI.
   - 720p is the central 16:9 band of that field at twice the scale:
     camera pixel = (2x, 2y − 120), and it only sees logical rows 60 to 420.
   - The conversion lives in `LedMapper` (`fs_`, `foy_`), in the engine's lens and screen jobs, and in
     `app.js` (`photoDims`). Never store camera pixels.
2. `LedMapper::map`:
   - Each LED cell of a virtual straightened 320×180 picture is precomputed: lens model + inverse
     homography + bilinear sampling, turned into weighted pixel-row segments.
   - Each frame then performs one weighted YUV→RGB accumulation per cell. It is bit-exact with
     `cvtColor` + `warpPerspective` + `INTER_AREA` and has a NEON path (`AMBI_LED_NEON=0` forces scalar).
   - Cells are rebuilt only when the geometry or black bars move by ≥ 2 px.
   - Black bars: per picture, the first of 3 rows/columns in a row that are picture (the screen's edge line alone can be the wall
     lit by the LEDs, and dropped the bars for a third of a film): mean above 12 and at least a quarter of its
     points above 12, the tenth at each end left out (columns only between the top and bottom bars), so a channel
     logo or subtitles in a bar, or a bit of wall near a corner, do not cancel it; `bars::Tracker` (`bars.h`) shrinks them at once, but only widens them on ~10 s of pictures
     where both sides of a pair agree, each with a sharp edge: dark edges taken for bars (often on one side) put LEDs
     more than 10 % of a side out of place 43 % of the time on a 16:9 film. Dark pictures are not counted.
     In a dark letterboxed film both edges are rarely sharp on the same picture: one side's sharp edge also counts when the
     other side's last one (≥ 12 lines, held 2 s, within 30 s) is at the same place and that side is dark inside it.
   - Statistics come from coarser grids: screen mean, ambient light, band peak (used by the auto gain),
     and the screen average colour taken from the **central** part of the screen only, so the LEDs'
     reflection on the screen edges does not tint it.
3. Auto gain:
   - It aims for the brightest band peak at about 180 and only moves when the peak leaves [110, 225].
   - Each step is capped at ×4 / ÷4.
   - It decides only once the requested gain is actually applied; the sensor applies it with a delay.
4. Dark scenes:
   - No compensation of the colours by the gain (former `DARK_BOOST`, removed): the gain ceiling of the exposure
     calibration keeps dark scenes dark, and any amount of scaling down made the LEDs follow the picture less
     (replayed films: correlation per LED 0.82 without, 0.79 at its strongest) for about one strip level; the
     residual white (`DARK_FLOOR`) sets the light of dark scenes.
   - `gainRef` is the gain measured on the white pattern during calibration.
   - `fx::trustedAverage` fades the average-colour tint to grey at low luminance, so camera noise does
     not turn into red or blue.
5. `fx::spatialSmooth`, in linear light around the whole strip, corners included, sigmas in shares of the strip
   whatever its LED count: the light with sigma `SMOOTH_SHARE` (3 LEDs of 421), the colour wider (`COLOUR_SHARE`,
   6 of 421; each LED keeps its light and takes the colour of its neighbourhood), both set from the remote
   (`LED_SMOOTH= l{} c{}`, 1/10000 of the strip, 0 = off). Small groups of LEDs with a colour
   of their own looked like a garland: 2.66 per picture on a replayed film with 1/4 1/2 1/4, 0.01 with this; live,
   what is left is below r+g+b = 30, where one level of a channel is a large change of hue. Then `fx::toStripEncoding`:
   the camera's colours are sRGB-encoded, the strip raises values to GAMMAS (1.5); read as is they lost a quarter of
   their saturation, so each LED keeps its brightest channel and the others keep the linear ratios. Then `fx::Smoother`: time-based smoothing
   with a fast path for real changes (a difference above
   the noise goes faster than noise, at a pace the smoothing setting still controls, 0 = immediate, 30 = one slow pace), an output hysteresis (`HOLD`, 0.8 level: ±1 shimmer in dark scenes, 22 values per frame, down to 1.3) (frame-rate independent), mixing with the average colour, an
   eye-strain change limit and a residual-white floor. The parameters come from the capture profile
   (`fx::profileFor`). The floor is ADDED to each LED's light in the strip's linear light and fades out at
   `kFloorFade` × itself: when it replaced every LED below it, raising DARK_FLOOR flattened the strip to one white.
   In a dark scene (strip's mean light below `kLiftTarget` × the floor) every LED's light is multiplied, up to `kLiftMax`,
   and the floor's white shrinks to half: the white alone gave every LED nearly the same light (replayed films: 9–21 % of the
   picture's contrast kept on dark pictures, 41–43 % lifted, at the same light; SpongeBob, correlation per LED 0.73 → 0.86).
   The lift rises over 1 s and falls at once (no flash on a cut). A black picture gets about 56 % of the floor's light.
   A dark LED keeps colour only from what the camera sees at THAT LED (not the average mixed in, 50 % by default):
   otherwise dark scenes went red (every black edge showed the average's tint).
   To tune the colour chain on real scenes: the debug raw recording (`RawDump` in `engine.cpp`, `touch
   /tmp/ambi-raw-dump-on` with the detailed log on) replayed on the Mac by `tools/raw-replay.cpp` (bit-exact with the box).

**Other algorithms**:
- **Standby** (`activity.cpp`): content presence from moving pictures, not brightness.
  - `frameMotion` removes the global level and contrast, so the sun, auto-exposure and gain changes do
    not count.
  - `ActivityDetector` sets the threshold to `max(set threshold, noise floor + margin)`. The floor is
    the 10th percentile over about 2 minutes, capped at `kFloorMax` (4.5) so that an action film never
    raises it above real motion.
  - It wakes after 500 ms of sustained motion and sleeps after the idle delay. The UI shows it live.
- **Screen search** (`screenfinder.cpp`):
  - A motion map (temporal std-dev) or a brightness map is computed with the LEDs off, then
    thresholded with Otsu and cleaned with morphology.
  - The most screen-like component's convex hull gives a maximum-area quadrilateral.
  - Corners are refined along tangents, then at sub-pixel precision at full resolution.
- **Lens** (`lens.h`, the same model as `public/lens.js`): division model around a free optical centre,
  `p = c + (p' − c) / (1 + kρ²)`, with a closed-form inverse. `lens_fit` estimates `k` and the centre by
  straightening the sampled screen edges.
- **Calibration** (`calib*.cpp`, driven by `Engine`):
  - Exposure is locked to a whole number of DLP colour-wheel periods, to avoid moving colour bands.
  - The reference gain is measured on a white pattern.
  - Camera colour is solved with ridge and bounded least squares; a tint correction follows, from the colour the
    mapper gives each LED on the pattern: one gain per side (`ZONE_GAINS`) and the rest per LED
    (`calauto::ledShading`, the corners), applied to the captured colours before every output.
  - Then `CALIBRATE={colours}` (chained by the remote, which switches the patterns): on the red, green and blue
    patterns the sensor saturation is swept, and the highest that clips no channel is kept (`calauto::pickSaturation`:
    unclipped channels are straight lines in the saturation). The camera's cross-talk grows with its gain (red seen
    72/0/6 at gain 16, 173/33/39 at 64), so black and the primaries are measured at several gains: one 3×3 matrix in
    linear light per gain (`calauto::colourTable`, white balance from the base gain), interpolated on each picture's
    gain and applied first to the captured colours. Saturation and matrices are kept in `<settings>.colours`. The
    original's saturation 0x65 turned the orange pattern pure red under the laser projector.
  - `GAMMAS` is the strip's output gamma (side tables, MagicLink and WLED): the strip turns values into light
    linearly. The dark-scene floor (`DARK_FLOOR`) is light on the strip, raised through the gamma in `fx::profileFor`.
  - V4L2 only reaches the driver when a control's value changes, and controls outlive the program while the sensor's
    registers do not: `Camera::initSensor` writes every manual value through a different one first. Below gain 16
    the exposure is shortened by whole wheel periods (`setWheelPeriods`), never continuously.
  - The tests in `tests/test_calib*.cpp` hold values from `tools/calib-ref.js`.
- **Hue** (`hue.cpp`):
  - SSDP discovery and pairing with the bridge button. Each light shows the average colour of the picture zone
    around its position in the remote (pure `hue_zone.h`: by default a third of the width × half the height, resized per light in the remote: `{w}{h}` at the end of its
    `HUE_LIGHTS` line, mean in linear light
    from the camera's picture, not the LEDs; `hueZoneFromPosition` in `protocol.js` draws the same zone). A light saved
    without a position still follows its 5 % segment of the strip.
  - At most 10 requests/s. The lights' state is saved and restored around sync (`hue_state`).
- **Updates** (`updater.cpp`):
  - A `.ambi` file, or `UPDATE_URL/latest.json` + binary + RSA signature, checked against
    `runtime/update_pub.pem`.
  - It installs `runtime/ambivision_<n>`. `ambi-start.sh` always launches the highest `<n>`.
  - Rollback happens after 3 interrupted boots in a row.

## OS image (`os/`, `tools/make-armbian-sd.sh`, `docs/ARMBIAN.md`)

The image is the official Armbian image plus:
- device-tree overlays: OV5640 on CSI, front LEDs, IR, audio codec and microphone, AP6212 Bluetooth;
- `rootfs/`: systemd service, start script that sets up the camera media pipeline, sudoers, udev,
  NetworkManager;
- the eMMC installer (`os/installer/`): it backs up the eMMC to the card, writes
  `payload.img.xz` (root file system with its own UUID), checks its SHA-256 and powers off.
  - The front LEDs blink red/green from a software loop, because the `timer` LED trigger is a module on
    this kernel.
  - At the end, green means success and red means failure.

Images contain **no secrets**. Wi-Fi credentials and SSH keys only come from environment variables at
build time, and SSH passwords are set from the remote (`SSH_PASSWORD`). With no known Wi-Fi, the box
opens the open setup access point `ambivisionpro` (10.42.0.1). The radio cannot be access point and client at once, so a Wi-Fi
request closes the access point, rescans, connects, and reopens it on failure (`App::joinWifi`, one
attempt at a time: the remote sends every request over both UDP and TCP). Credentials travel sealed
(`CONNECTION_SEALED`, X25519 + HKDF + AES-256-GCM: `src/seal.*` and `public/seal.js` must stay in step;
`tests/test_seal.cpp` and `test/protocol.test.js` share one vector). A factory reset (`App::factoryReset`) erases the settings (except the MagicLink pairing, `store::factoryDefaults`),
the saved networks and the SSH password, then reboots; with no saved network the access point opens
right after boot.

## Rules and pitfalls

- **Never commit** signing keys (`*.pem`, `~/.ambi-keys`), SD images, or settings backups taken from a
  box: they contain Wi-Fi passwords and the Hue key. `CLAUDE.local.md` and `.local/` are private and
  gitignored.
- **`LEDS_TYPE`** (1 = RGBW, 2 = RGB): a wrong value garbles the whole strip. Never send it without
  reading the current value back first.
- Protocol quirks, all covered by tests:
  - the last corner key in `TRACKING_POINTS` is `V`, not `W`, and orientation is `J{index+1}`;
  - `HUE_LIGHTS=` has no space after the `4`;
  - the photo is a `UPDATE_CAMERA_VIEW`, then `9` at least 300 ms later, otherwise `9` returns the
    previous picture.
- "LEDs off" for a measurement means `OVERALL_BRIGHTNESS={0}`, which fades out over about 2.5 s.
  During a calibration, never re-read "the value to restore" from the state: it holds transient values.
- Hot deploy on a running box:
  1. `scp` the binary to `~/runtime/.incoming_<n>`;
  2. `mv` it onto `ambivision_<n>`;
  3. `pkill -x ambivision_<n>` (systemd restarts it).

  Never use `pkill -f`: it also kills the SSH session. Never script SSH passwords (with `expect` or
  similar): sshd locks out rapid failed attempts.
- `firmware/tests/reference_ledmapper.h` is the slow reference implementation that `LedMapper` must
  match bit for bit. When the mapper's maths changes, update the reference too.
