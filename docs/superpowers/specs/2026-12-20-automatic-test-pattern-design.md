# Automatic test pattern by Google Cast

Rewritten 2026-12-20 for Cast, chosen by the owner after the measurement below. Approved by the owner.

**Why.** During a calibration the remote already switches the colour of the test pattern, but someone has to open its
page on the screen first. A Cast device can show it alone: streaming box, Chromecast, or a TV or projector with Cast
built in, of any brand.

**Result.** Starting a calibration shows the pattern full screen, it follows the colours asked for, and it is closed at
the end. It works from every remote: browser, desktop app, phone app.

## Approaches

| | For | Against |
|---|---|---|
| **The box casts, with its web remote `ambi-web` (chosen)** | one implementation for every remote; Node has the TLS that Cast needs; nothing to install | a new firmware build, to carry the request and the result |
| The remote's own server casts | no firmware change | nothing for the phone app, which has no server |
| The firmware casts | one program | a TLS library to add to the static binary |
| Prism shows the pattern | returns to the previous source by itself | its colours are not those of HDMI (below) |

**Measured 2026-12-20, at night** (box camera, LEDs off, a white patch holding the gain). At the same gain (30), Prism /
HDMI through the streamer: white 170/159/170 vs 159/150/152, skin 116/66/54 vs 88/39/29, orange 121/31/16 vs 102/17/7,
red 90/0/1 vs 84/0/1. Prism repeated within 5 levels. Daylight gave the same gap on white.

## Finding the device

- `ambi-web` sends an mDNS query for `_googlecast._tcp.local`. Each answer gives the name (`fn`), model (`md`),
  identifier (`id`), address and abilities (`ca`). Only devices with a video output (`ca` bit 0) are offered.
- Checked from the box: a Google TV Streamer and a Nest Mini (audio only, left out) answer in 0.1 s,
  and both accept a TLS connection.
- Nothing depends on a brand or model: only the standard Cast protocol and the Default Media Receiver are used.
- The choice is kept by identifier, so a new DHCP address does not lose it.

## Behaviour

1. Setting "Show the test pattern on": Off (default) or a device found. Nothing is ever cast before a device is chosen.
2. A step that needs the screen sends the colour and "wanted" to the box. The remote renews it, for 10 min after the last
   colour; it expires after 2 min, so a remote that disappears does not leave the pattern on screen. A late renewal
   never starts it again.
3. `ambi-web` reads `/mire/state` on 127.0.0.1:8080 every second. When wanted, it starts the Default Media Receiver
   and loads a plain PNG served by itself: no text, no patch. Colours are numbered 0 to 11, as in `mire.html`.
4. It reports to the firmware the colour the receiver has confirmed, or the failure. The state carries it, and the
   remote waits for it before measuring.
5. End, cancel, failure or expiry: `ambi-web` closes its receiver. If someone else has started an application on the
   device meanwhile, it is left alone, and the pattern does not come back until the next request.
6. Off, device not found or failure: the remote says so and shows the page's address, as today.

## Limits

- Whatever is playing on the device is interrupted, and not resumed.
- The device to choose is the one films are watched on: the pattern must take the same path to the screen. A Cast
  receiver built into a TV or projector may not show the colours of its HDMI inputs, as measured with Prism. The
  setting says so.
- Devices without Cast (Apple TV, Fire TV, a computer, a console) keep the page's address, as today.
- Cast confirms what the device shows, not which input the projector is on: the remote says which input is needed.
- Other inputs (Switch 2) may have other colours; not measured.

## Tests

- Firmware: "wanted", its expiry and the report in the state (`test_mire`, `test_remote`).
- Node: mDNS parsing, message encoding, and a fake Cast device (TLS) for start, colours, close, takeover, failure.
- `test/protocol.test.js` for the new keys.
- On the box: one calibration from start to end, with the owner.
