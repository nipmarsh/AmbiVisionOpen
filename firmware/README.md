# AmbiVision Open — camera firmware

A full rewrite of `ambivision35`, the program that runs on the AmbiVision Pro camera unit (Orange Pi
Zero Plus 2, Allwinner H3). **No Qt**: C++20 on a small in-house core (`src/core/`: `epoll` loop,
sockets, HTTP client, processes, QSettings-compatible INI, ALSA), plus a trimmed OpenCV 4 (core,
imgproc, imgcodecs JPEG) with NEON. It is a **static binary** (GCC 14 + musl) that runs on the
Armbian trixie image built by `tools/make-armbian-sd.sh`. It reads the original settings file (same
format, byte for byte) and speaks the same protocol on port 45457, so the original app's commands
keep working.

## Features

| Area | From the original | Added |
|---|---|---|
| Capture | 4-corner rectification, capture zones, LED order, auto gain, profiles and sub-modes | mainline V4L2 camera, 1280×720 capture, lens distortion model, letterbox detection, residual white in dark scenes |
| Calibration | — (`82` was never implemented) | box-driven exposure, camera and colour-matrix calibration (`CALIBRATE=`), tint per side (`ZONE_GAINS`) and per LED; test pattern page on port 8080 (`MIRE=`), shown by itself on a Cast device (`MIRE_WANT=`) |
| Screen | photo (`UPDATE_CAMERA_VIEW` + `9`), corner search (`81`) | sub-pixel corner search + lens fit (`CALIBRATE={screen\|lens}`) |
| MagicLink | frames, CRC, 16/24 bits, "half" mode, colour curves, pacing, Bluetooth and Wi-Fi | up to 511 LEDs, sync statistics, low-level colour balance of RGB strips |
| Ambience | 5 effects, auto off (`AUTO_OFF_MOOD`: 180 min, else 24 h) | — |
| Audio | H3 codec microphone, FFT 256, 5 effects | — |
| Standby | night light, switch to ambience | moving-picture standby (`MOTION_STANDBY`) |
| Hue | pairing (bridge button), light placement, blink | each light = average colour of the picture zone around its position, SSDP discovery, light state saved and restored around sync |
| IR | 6-press learning (`PROGRAM_REMOTE_START`), mode / sub-mode / off | `IR_CLEAR` |
| Front LEDs | green = running, red = problem, blinks during IR learning | flash on each IR code |
| System | Wi-Fi (`CONNECTION_PROP`), time, debug outputs, dump files | setup access point, full factory reset, verbose log `DEBUG_LOG` |
| Maintenance | — | SSH with a password chosen from the remote, signed updates with automatic rollback |

## Layout

```
src/magiclink_proto.*  MagicLink protocol (pure, tested)     src/magiclink.*    serial / UDP transport
src/remote_proto.*     port 45457 protocol (pure, tested)    src/app.*          45457 server, wiring
src/audio_fx.*         FFT + audio effects (pure, tested)    src/audio_input.*  microphone (ALSA)
src/effects.*          ambience + smoothing (pure)           src/engine.*       capture thread
src/camera.*, camnode.h  V4L2 capture + media pipeline       src/ledmapper.*    image -> LED colours
src/lens.h, lens_fit.* lens distortion model and fit         src/screenfinder.* screen corner search
src/calib*.*           camera / exposure calibration         src/activity.*     motion standby
src/hue*.*             Philips Hue                           src/ir.*           IR receiver
src/wled.*, ddp.*      WLED output over DDP                  src/mire.*         test pattern page, Cast request
src/updater.*          signed updates                        src/system.*       system commands (nmcli, LEDs…)
src/settings_store.*   original settings file                src/core/*         loop, net, http, process, ini, audio, json, sha256
```

## Build and test

```bash
sh tools/build-toolchain.sh            # once: GCC 14 + musl, libjpeg-turbo, alsa-lib, OpenCV 4 (~/.ambi-toolchain)
sh tools/build-firmware.sh             # static binary firmware/build/ambivision
make -C firmware/tests                 # pure modules on the host (native compiler)
make -C firmware/tests/core portable   # core: INI, JSON, SHA-256 on the host
sh tools/test-firmware.sh              # all tests in an emulated armhf Debian trixie (Docker)
sh tools/smoke-wled.sh                 # WLED output end to end; also smoke-update.sh and smoke-cast.sh (Docker)
sh tools/deploy-firmware.sh <ip>       # push to a running box over SSH
sh tools/bump-build.sh                 # next build number (Updater::BUILD), committed
sh tools/release-firmware.sh           # signed .ambi release in firmware/release/
```

Toolchain (`tools/build-toolchain.sh`, versions and SHA-256 sums pinned in the script):
musl-cross-make (GCC 14.3, binutils 2.44, musl 1.2.6, Linux 4.19 headers) built in an arm64
container, then libjpeg-turbo 3.2 (NEON), alsa-lib 1.2.16 and OpenCV 4.14 (NEON + carotene). musl
rather than static glibc: DNS resolution without dynamic NSS. Static ALSA reads its configuration
from the system's `/usr/share/alsa`.

## Runtime

`ambivision.service` (see `os/`) starts the most recent executable `/home/lufa/runtime/ambivision_<n>`
(numeric sort on `<n>`) and restarts it if it stops. Settings live in the original QSettings file
under `/home/lufa`. Useful environment overrides: `AMBI_DEBUG=1` (verbose log), `AMBI_LOG` (log
path), `AMBI_SETTINGS` (settings file), `AMBI_PORT`, `AMBI_AUDIO_DEV` (microphone, else `default`,
`plughw:0,0`, `hw:0,0`), `AMBI_MAGICLINK_DEV`.

**Log**: `runtime/Logs/ambivision-libre.log`, written by a dedicated thread, 2 MB max (rotated to
`.1`), repeated messages grouped. By default only warnings (W) and errors (E) are written; info (I)
and debug (D: every received command key, never values) appear with `DEBUG_LOG={1}` (persistent),
`DEBUG_OUTPUTS_ON_NOW` (until reboot) or `AMBI_DEBUG=1`.

**Setup access point**: with no saved Wi-Fi, or no connection 90 s after boot, the box opens the
open network `ambivisionpro` (10.42.0.1). With no saved network it stays open; otherwise it closes
after 10 minutes, NetworkManager retries the saved networks, and it reopens 90 s later if still not
connected. The radio cannot be access point and client at once: on new credentials the box closes the
access point, rescans, connects, and reopens the access point if that fails. Wi-Fi requests are handled
one at a time (the remote sends each over UDP and TCP: the twin is ignored).

**Sealed credentials**: the access point is open, so the remote seals the Wi-Fi name and password for
the box (`src/seal.*`, `public/seal.js`): X25519 with a key pair renewed at each start, HKDF-SHA256,
AES-256-GCM. This protects against listening on the open network, not against an active impostor.
Plain `CONNECTION_PROP` stays accepted (original app).

**Factory reset** (`SET_DEFAULT`) erases all settings (LEDs, corners, calibration, IR
codes, Hue pairing) except the MagicLink pairing (the kit's strip controller: its LED count is read again
when it connects), saved Wi-Fi connections and the SSH password (`ambi-ssh-password --reset`), then restarts the box, as if it
had been unplugged: with no saved network, the setup access point opens right after boot.

## Updates

A release (`tools/release-firmware.sh`) is a `.ambi` file (binary + metadata + RSA signature). It
can be uploaded from the remote, or the release folder can be served over HTTP and set with
`UPDATE_URL={http://…}` (checked every 6 h with `FIRMWARE_AUTO_UPDATE={1}`, or now with
`UPDATE_FIRMWARE`). The box checks the SHA-256 and the signature against `runtime/update_pub.pem`,
installs `runtime/ambivision_<n>` and restarts. A release also carries the Matter bridge of the same build
(`latest.json`: `"matter": {"file": "ambi-matter_<n>.mjs", "sha256": …}`, signed the same way; `AMBI_NO_MATTER=1`
leaves it out): it is downloaded and verified with the binary (nothing is installed unless both are), installed as
`runtime/ambi-matter_<n>.mjs` (the two newest are kept), and `ambi-matter.service` restarts on it by itself.
It also carries the remote served by the box (`"web": {"file": "ambi-web_<n>.mjs", …}`, `ambi-web.service`), under the same
rules, except that a source without this file (404: desktop apps up to 1.1.2) does not stop the update.
End-to-end check of all these cases: `sh tools/smoke-update.sh`.

**From GitHub**: the firmware has no TLS, so the web remote of the box (`ambi-web.service`, `server/releases.js`) looks for
a newer `.ambi` in the latest GitHub release, one minute after it starts and every 6 h. It shows it (*Settings → Device*) and
passes it to the updater above, which checks its signature. With `FIRMWARE_AUTO_UPDATE={1}` it does so by itself, but only once the
LEDs have been off or in standby for two minutes, never during a calibration; a build that did not install is not tried
again by itself. Nothing about the box is sent. End to end: `sh tools/smoke-github.sh`.

**Rollback**: a boot counts as successful once the server has started and run for 20 s; a clean stop
(SIGTERM, reboot, restart after an update) does not count. After 3 interrupted boots in a row
(crash, hang, power cut), the version is renamed `bad_ambivision_<n>` and the previous one takes over.

## Protocol extensions

Lines sent with code `4` (see [docs/PROTOCOL.md](../docs/PROTOCOL.md) for the base protocol and the
calibration keys):

| Line | Effect |
|---|---|
| `ZONE_GAINS= l{r}{g}{b} t{…} r{…} b{…}` | per-side, per-channel output gain, in %, set by the camera calibration on the pattern, from the colour the mapper gives each LED (the mean of each side). The rest of the camera's colour shading, along each side and strongest in the corners, is corrected per LED (`calauto::ledShading`, smoothed over ±4 LEDs, kept in `<settings>.shading`, erased by a factory reset): both in capture mode only, before any output (MagicLink, WLED, Hue), never on the fixed colours of the other modes |
| `CALIBRATE={colours}` | colour matrix of the camera, LEDs off: asks for the black, red, green, blue and white patterns in turn (`CALIBRATION_ASK={pattern:<n>}`, `mire.html` numbers; the remote switches them), sweeps the sensor saturation on the primaries and keeps the highest that clips no channel, measures a 3×3 matrix in linear light there at several camera gains (its cross-talk grows with the gain; each picture uses the matrix of its gain), then the tint (`ZONE_GAINS` and per LED) through it. Matrices and saturation kept in `<settings>.colours`, erased by a factory reset; applied in capture mode only, before any output |
| `SSH_ENABLED={0/1}` | sshd running or stopped |
| `SSH_PASSWORD={new}` / `SSH_PASSWORD={new}{old}` | first password for `lufa` (only if none was set this way), then changes, checked against `/etc/shadow` by `ambi-ssh-password` (root). 8–64 printable ASCII characters, no spaces or braces; never stored, logged or echoed. After 3 failures, refused for 5 min |
| `CONNECTION_SEALED={pub}{iv}{data}` | Wi-Fi credentials sealed for `WIFI_SEAL` (hex: remote X25519 key, 12-byte IV, AES-256-GCM ciphertext + tag of `ssid \0 password`) |
| `UPDATE_URL={http://…}` | update source |
| `MAGIC_LINK_WIFI={0/1}` | MagicLink over Wi-Fi (UDP 45450) instead of Bluetooth |
| `MAGIC_LINK_ADDR={aa:bb:cc:dd:ee:ff}` | MagicLink Bluetooth address; `{}` forgets it and starts the controller search |
| `LED_WHITE= k{K} t{tint} r{%} g{%} b{%}` | white balance of the WLED strip, set by eye: a green–magenta tint and a colour temperature (2000..8000, 6600 = neutral; channel gains `kelvinRgb(K) / kelvinRgb(6600)`, WLED's `colorKtoRGB`) times channel gains (15..100 %, 100 by default), in the LED tables; WLED strip only (the MagicLink strip keeps its controller's shaping); sent back by `5` |
| `WLED= e{0/1} a{a.b.c.d} m{mac}` | WLED output (`wled.*`, `ddp.*`) instead of the MagicLink: `e{1}` needs an address (strict IPv4); `e{0}` keeps it. `m{}` (12 hex, optional) identifies the controller; a new address without it forgets the stored one (relearnt from `/json/info`). With WLED, up to 2048 LEDs (511 with the MagicLink; switching back with more spreads 511 over the sides) |
| `MIRE= {0..11}` | colour of the test pattern the device serves over HTTP on port 8080 (`mire.*`: `GET /` the page, `GET /mire/state` `{"c":colour,"at":seq,...}`, polled every 500 ms by the page), numbered like `public/mire.html`; `5` sends `MIRE= {colour} p{8080} a{seq}` while it listens |
| `MIRE_WANT= {1\|0\|2}` | show the pattern on the chosen Cast device (1), close it (0), or keep it (2); expires after 2 min unless kept. A 2 that comes too late does nothing: it must not start the pattern over a film. Done by the web remote of the box (`server/pattern.js`), which reads `want`, `scan` and `device` in `/mire/state` and reports in `AMBI_WEB_DIR/cast.json` (default `/home/lufa/.ambi-web`). While it runs, `5` sends `CAST= d{id} n{name} s{idle\|starting\|shown\|failed\|taken} q{seq shown} e{reason}`: measure only once `q` equals the `a` of `MIRE=`. End to end: `sh tools/smoke-cast.sh` |
| `CAST_SCAN={}` | search for Cast devices with a screen (about 3 s); result `CAST_FOUND= s{searching} d{id\|name\|model}...` |
| `CAST_DEVICE= {id}` | device that shows the pattern (empty: none), kept by the web remote; erased by a factory reset |
| `WLED_SCAN={}` | mDNS search for WLED controllers (`mdns.*`, PTR `_wled._tcp.local`, 3 s), each checked with `GET /json/info`; `5` then sends `WLED_FOUND= s{1 while searching} d{ip\|name\|leds\|mac}…` |
| `IR_CLEAR` | forget learnt IR codes |
| `DEBUG_LOG={0/1}` | persistent verbose log |

The `5` reply adds `SSH_ENABLED`, `SSH_PASSWORD_SET` (marker only, never the secret),
`SSH_PASSWORD_RESULT= {seq}{code}` (requests handled, result of the last one: 0 changed, 3 format, 5 old
password wrong, 7 too many failures, 8 old password required, 9 busy), `BUILD`, `WIFI_SEAL` (X25519
public key for `CONNECTION_SEALED`), `UPDATE_URL`,
`UPDATE_STATE`, `MAGIC_LINK_WIFI`, `MAGIC_LINK_ADDR= {address}` (` s{1}` appended while the device searches for its
controller), `DEBUG_LOG= {saved} a{active}`,
`WLED= e{enabled} a{address} o{answers /json/info} n{its LED count} v{its version}`,
`SYNC_STATS= m{fps}{frameMs}{ageMs}{0}{pause}` (MagicLink or WLED sync over the last ~30 s; with WLED only the frames/s), `IR_CODES`,
`IR_PROGRAMMING`, `VERSION`, and `MATTER= r{running} p{paired} f{assistants} m{11-digit pairing code} q{QR payload MT:…}` when a Matter
bridge is installed (from its `status.json`, trusted while its process is alive). A factory reset makes the bridge
forget every assistant (`.reset` marker, new pairing code).

## Finding the strip controller

With no `MAGIC_LINK_ADDR` (new box, erased settings file) and Bluetooth mode, the device searches for its
MagicLink by itself (`bt_finder.*`, host-tested): `bluetoothctl --timeout 12 scan bredr` then
`bluetoothctl devices` (no sudo: bluez's D-Bus policy lets any user talk to `bluetoothd`), then each device
found, strongest signal first, at most 6 per round, is bound with `rfcomm` for 20 s. The first one that sends
a valid `04 CA` status frame is the controller: its address is saved and logged. Nothing is written to a
device before that frame, so trying a phone or a speaker is harmless. A device tried without success is
skipped for the next 2 rounds; a new round starts at most every 2 minutes. The controller's Bluetooth name
is not used.

## WLED output

With `WLED= e{1} a{…}`, the colours go to an ESP32 running WLED instead of the MagicLink (whose Bluetooth link
caps at ~11 frames/s). `ddp.*` (pure, `tests/test_ddp.cpp`) builds the DDP packets as WLED reads them
(`wled00/e131.cpp`): flags 0x40 (| 0x01 push on the last packet), 4-bit sequence 1..15 per frame, type 0x0B
(RGB24), destination 1, big-endian byte offset and length, at most 1440 bytes (480 LEDs) per packet, UDP 4048.
`Wled` (`wled.*`) applies the MagicLink's side tables (gammas, side brightness, overall, `SCALE`, `ZONE_GAINS`,
8 bits) and strip start, with its output curve 0 (the white balance of the strip: green ~82 %, blue ~78 %, so WLED gets exactly what
the MagicLink controller got), without colour order or hardware smoothing, and sends from the capture thread (non-blocking UDP: a full buffer drops the frame).
Engine emits at least one frame per second, black included, which keeps WLED in realtime mode (it falls back
to its own effect after ~2.5 s without data). `GET /json/info` every 10 s gives presence, LED count and
version; a new LED count is adopted and spread over the sides, like the MagicLink's. While WLED is in use, the
MagicLink port stays closed and the controller search is off. The controller's MAC (`/json/info` or the search)
is saved: after 3 unanswered polls (and every 2 min while it stays silent) the box searches by mDNS and, if
that MAC answers at another address (DHCP), adopts and saves it. End to end: `sh tools/smoke-wled.sh [LEDs]
[basic|follow]` (firmware in emulated armhf + `tools/fake-wled.py`, which also answers mDNS).

## Accepted without effect

Stored and returned by `5`, but unused: `WORK_IN_DARK`, `COLORS_STABILIZATION` (the MagicLink and
profile smoothing is used instead), `WALL_COLOR` / `WALL_SELECTED_COLOR` (never read by the original
either), and the brightness thresholds `THRESH_*` (replaced by motion standby).
