# AmbiVision Pro network protocol

Documented from the original *AmbiVision PRO Wizard* 2.1 app, for interoperability. The reference
implementation is [`public/protocol.js`](../public/protocol.js) (frame builders and parser, tested
in `test/protocol.test.js`).

## Transport

| | |
|---|---|
| Port | **45457**, UDP (default) and TCP |
| Encoding | ASCII / latin-1 text |
| Discovery | `AmbiVisionPing` broadcast on UDP 45457; reply: `AmbiVision(<name>)` |
| Presence | the same ping is sent periodically to the selected box (every 4 to 15 s in the original app) |
| Access point mode | the box creates the Wi-Fi network `ambivisionpro` and takes the IP **10.42.0.1** |

The client binds a random local port; the box replies to the source port.

## Frame

```
"AmbiVision" + <command code> + <payload>
```

| Code | Name | Example |
|---|---|---|
| 0 | BLINK_LIGHT_UNDER_SETTING | `AmbiVision0<id>{<n>}\n` (blinks a Hue light) |
| 1 | SET_COLOR | `AmbiVision1R{255} G{120} B{40}\n` |
| 2 | SET_MODE | `AmbiVision21`: 1 capture, 2 ambience, 3 audio, 4 off |
| 3 | SET_SUBMODE | `AmbiVision33` |
| 4 | SET_SETTINGS | `AmbiVision4 KEY={v}\n …` (several lines allowed) |
| 5 | GET_ALL_SETTINGS | `AmbiVision5`, returns all `KEY=…` lines |
| 6 | UPDATE_FIRMWARE | *(in practice: `4 UPDATE_FIRMWARE\n`)* |
| 7 | SET_DEFAULT | *(in practice: `4 SET_DEFAULT\n`)* |
| 8 | CALIB_1 | `81` screen detection, `82` colour assistant (never implemented in the original), `83` reset |
| 9 | CALIB_RESULT | `9\n` |

### Sub-modes

- **Capture**: 1 Smart, 2 Soft, 3 Fast, 4 Average, 5 User (the rewritten firmware folds them into the profile once
  and then ignores a capture sub-mode: `fx::foldCaptureStyle`)
- **Ambience**: 1 Relax, 2 Manual, 3 Disco, 4 Rainbow, 5 Nature
- **Audio**: 1 Levels, 2 Mixed, 3 Lamp, 4 Strobe, 5 Frequencies

### Settings (`4 …`)

| Line | Values |
|---|---|
| ` OVERALL_BRIGHTNESS={0-100} \n` | |
| ` BRIGHTNESS= l{}\n t{}\n r{}\n b{}\n` | -10..+10 per side, sent as `v*5+50` |
| ` LEDS_TYPE={1\|2}\n` | 1 = RGBW, 2 = RGB (a wrong type garbles the whole strip) |
| ` LEDS_COUNT= u{0/1} l{} t{} r{} b{} o{}\n` | LEDs per side and start offset |
| ` WALL_SELECTED_COLOR={0-17}\n` + ` GAMMAS=r{} g{} b{}\n` + ` SCALE=r{} g{} b{}\n` | presets in `WALL_COLORS` |
| ` SCREEN_TYPE={n}\n` | 0 LCD, 1 OLED, 2 projector, 3 not specified |
| ` TRACKING_POINTS=J{n}\n` | orientation: 1 = 0°, 2 = 90°, 3 = 180°, 4 = 270° (index + 1) |
| ` TRACKING_POINTS=A{x} Z{y} B{x} Y{y} C{x} X{y} D{x} V{y}\n` | corners in the 640×480 camera frame, sorted like the original `sortCoordinates` (the last letter is **V**) |
| ` CAPTURE_AREAS= Q{} W{} E{} R{}\n` | side offset and width, top/bottom offset and height, in %. Width 1–60 %, **0 = up to the centre**; default 2 % / 23 % |
| ` CAMERA_EXPERIMENTAL= r{} g{} b{} l{} h{}\n` | colour gains -100..+100 (sent +100); gain min and max 5..250 (min = max locks the gain) |
| ` GAIN_SMOOTH= {0-10}\n` | |
| `UPDATE_CAMERA_VIEW\n` | take a camera photo (see below) |
| ` GENERAL_PR_…` / ` USER_PR_…`: `EYESTRAIN_DEADZONE={0-250}`, `SMOOTHING={x*30}`, `MIX_RATIO={x*100}`, `FPS={24…60}` | capture profiles |
| ` THRESH_OFF= {}\n THRESH_ON= {}\n THRESH_LIGHT= {}\n` | -10..+10 around a factory threshold (0 = factory), sent as `(v+10)*5` |
| ` MOOD_SPEED= {0-200}\n` | |
| ` NIGHT_LIGHT= {}\n STANDBY_IN_DAYLIGHT= {}\n APPLY_AUTOMATION_TO_ALL= {}\n SWITCH_TO_MOOD= {}\n` | booleans 0/1 |
| ` PROGRAM_REMOTE_START\n` | learn an IR remote |
| ` NETWORK_PING= n{0/1} i{0/1} \n` | |
| ` CONNECTION_PROP={ssid}{password} \n` | sent over UDP **and** TCP to 10.42.0.1 |
| ` CONNECTION_SEALED={pub}{iv}{data} \n` | AmbiVision Open: the same, encrypted for the box key `WIFI_SEAL` (see `firmware/README.md`) |
| ` SET_CURRENT_TIME={YYYY-M-D} \n SET_CLOCK={H:M} \n` | reply to `NEED_SYSTEM_TIME` |
| ` HUE_ENABLED={0/1}\n`, ` HUE_BRIGHT_VAL= {x*100}`, ` HUE_DEAD_VAL= {x*145}`, ` HUE_SMOOTHING_VAL= {x*20}` | enabling starts pairing: press the bridge button |
| `HUE_LIGHTS=h{name}{id}{start}{end}{x×1000}{y×1000}\n…` (**no space** after the `4`) | one line per light; start/end = 5 % segment of the perimeter, from the angle around the screen centre; AmbiVision Open uses the position (x, y): average colour of the picture zone around it, whose size may follow: `{w×1000}{h×1000}` of the picture |
| ` FIRMWARE_AUTO_UPDATE={0/1}\n`, ` UPDATE_FIRMWARE\n`, ` SET_DEFAULT\n`, ` SEND_DUMP_FILES={}\n`, ` DEBUG_OUTPUTS_ON_NOW\n` | |

## Camera photo

`AmbiVision4UPDATE_CAMERA_VIEW\n` then `AmbiVision9\n`: the box replies `Calib_resultJ{n} A{x} Z{y}…`
then **`IMAGE` followed by the raw bytes of a JPEG**. `UPDATE_CAMERA_VIEW` takes the photo in the
background and `9` returns the image **in memory**: wait at least 300 ms between the two, or you
get the previous photo. The camera only runs in capture mode: switch to mode 1 first.

`AmbiVision81\n`: the box searches for the screen itself (up to 90 s); poll the result with `5`.

## Calibration and extensions (AmbiVision Open firmware)

Keys added by the open firmware, absent from the original:

| Line | Direction | Role |
|---|---|---|
| `AmbiVision4CALIBRATE={camera\|colours\|exposure\|screen\|lens\|continue\|cancel\|undo\|hold\|release}` | remote → box | start a calibration step, continue after a prompt, cancel, restore the previous snapshot (`undo`); `hold`/`release` keep the box awake during a remote-driven step (expires after 3 min) |
| ` CALIBRATION= a{0\|1} s{step} {%} c{code} w{0\|1}\n` | box → remote | state: `a{1}` running, `a{0}` just finished (final code); `w{1}` waiting for the user. Codes: 0 ok, 1 screen saturated, 2 gains without effect, 3 partial neutrality, 4 failure / no convergence, 5 cancelled, 6 corners not set |
| ` CALIBRATION_ASK= {text}\n`, ` CALIBRATION_LOG= {l1\|l2…}\n` | box → remote | prompt shown while waiting; last 30 log lines |
| ` CALIB_DONE= {0..255}\n` | both | completed steps (bits: 1 exposure, 2 camera), stored by the box so every client sees the same state |
| ` CAMERA_EXPOSURE= {50..1000}\n` | both | exposure time in ‰ of the frame (default 887). An integer number of DLP colour-wheel cycles removes coloured bands |
| ` CAMERA_HD={0/1}\n` | both | 1 = 1280×720 capture (default; central 16:9 band at double resolution), 0 = 640×480. Corners stay in the logical 640×480 frame: 720p pixel = (2x, 2y − 120) |
| ` LENS_DISTORTION= k{0..1300} x{2200..4200} y{1400..3400}\n` | both | fisheye: `k = (n − 1000) / 1000` (k < 0: barrel), optical centre `(x/10, y/10)`. Division model `p_real = c + (p_photo − c) / (1 + k·ρ²)`, ρ normalised by the half-diagonal (400). See `public/lens.js` / `firmware/src/lens.h` |
| ` ZONE_GAINS= l{r}{g}{b} t{…} r{…} b{…}\n` | both | per-side output gains in % (100 = neutral) |
| ` MOTION_STANDBY= t{1..20} s{10..600}\n` | both | moving-picture standby: motion threshold (default 6) and delay without motion (s, default 60). Replaces `THRESH_*` |
| ` DARK_FLOOR= {0..40}\n` | both | residual white in dark scenes (` DARK_BOOST=`, removed: accepted and ignored) |
| ` DEVICE_TIME= {epoch} {tz} {ntp}\n` | box → remote | box clock, time zone, NTP-synced flag |

See `firmware/README.md` for the maintenance keys (SSH, updates, MagicLink, WLED output, debug log) and
for the test pattern (`MIRE=`, and `MIRE_WANT=`, `CAST_SCAN=`, `CAST_DEVICE=`, `CAST=` to show it on a Cast device).

## Replies from the box

- `AmbiVision(<name>)`: presence.
- Reply to `5`: `KEY=… {n} {n}` lines. The original parser looks each key up with `indexOf`, then
  takes the `{\d+}` groups up to the end of the line. Notable keys: `CURRENT_MODES=dddd` (mode, then
  capture, ambience and audio sub-modes), `MOOD_COLORS`, `LINK_QUALITY`, `NETWORK_NAME={…}`,
  `HUE_LIGHTS=…`, `SCREEN_CALIB_STATE=`, plus all the settings above.
- `NEED_SYSTEM_TIME`: the client replies with the date and time.
- Anything else is treated as a confirmation.
