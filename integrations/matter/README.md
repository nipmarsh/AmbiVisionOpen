# Matter bridge: Google Home, Alexa, Apple Home, Home Assistant

The box speaks only its own protocol (UDP 45457). This bridge publishes it as a **Matter** device on the local
network, so every assistant that supports Matter drives it locally, with no cloud account and no skill:

| Device in the app | Type | On | Off |
|---|---|---|---|
| **Ambilight** | dimmable light | capture mode (the LEDs follow the screen) | off, if capture was running |
| **Ambiance** | colour light | mood mode, with the chosen colour (fixed colour) | off, if mood was running |
| **Musique** | plug | audio mode | off, if audio was running |

The modes are exclusive: switching one device on switches the others off. Switching a device off only stops its
own mode ("turn off Ambiance" does not stop a running capture). The brightness of both lights is the overall
brightness of the box. Changes made from the remote or the IR remote show up in the apps within 30 s.

Examples: "Hey Google, turn on Ambilight", "Alexa, set Ambiance to blue", "Hey Google, Ambilight at 40 %", or a
"good night" routine that switches Ambilight off.

## On the box (default)

Images built by `tools/make-armbian-sd.sh` carry Node.js and the bridge (`ambi-matter.service`, which runs the newest
`/home/lufa/runtime/ambi-matter_<build>.mjs` and talks to the firmware on 127.0.0.1). Firmware updates (`.ambi`) bring
new versions of it. Pairing data stays in `/home/lufa/.ambi-matter` (private; a factory reset clears it).
The remote shows the pairing code in **Settings > Google Home, Alexa (Matter)**: type it in the app
("Set up without a QR code"). A box flashed before needs it once: `sh tools/install-matter.sh` (asks for lufa's
password, for sudo).

`npm run build` makes that single file (`build.mjs`, esbuild; SQLite drivers stubbed so Debian's Node 20 loads it);
`sh tools/build-matter.sh <file>` is what the image and the releases use.

## Run it on another machine

It also runs on any always-on machine of the same network as the box (Mac, Raspberry Pi, NAS), Node 20 or later
(not both at once: each would be a separate device):

```bash
cd integrations/matter
npm install
npm start                    # AMBI_IP=192.168.1.2 npm start to skip the discovery of the box
```

The first start prints a **QR code** and an 11-digit **code**. Keep the bridge running (a terminal, `pm2`,
a systemd or launchd service): the assistants talk to it, not to the box.

| Variable | Default | |
|---|---|---|
| `AMBI_IP` | discovery | address of the box |
| `AMBI_TRANSPORT` | `udp` | `tcp` to use the TCP transport |
| `AMBI_MATTER_PORT` | 5540 | Matter port of the bridge |
| `AMBI_MATTER_DIR` | `.local/` | pairing data (keys of the controllers): private, never commit it |

Delete `.local/` to forget every pairing and get a new code.

## Pair it

- **Google Home**: needs a Google speaker, display or TV streamer as Matter hub. The bridge is not certified (test
  vendor `0xFFF1`, product `0x8000`): register it once in the
  [Google Home Developer Console](https://console.home.google.com/) (*Create a project → Add Matter integration*
  with these two IDs), then in the Google Home app: *Add → Matter-enabled device*, scan the QR code.
- **Alexa**: needs an Echo with Matter support. Alexa app: *Devices → + → Add device → Other → Matter*, scan the QR
  code. Alexa warns that the device is not certified; accept.
- **Apple Home**: *Add accessory*, scan the QR code, accept the "uncertified accessory" warning.
- **Home Assistant**: Matter integration, *Add device*, enter the code.

Once paired with one assistant, add it to another one from the first app (*Linked Matter apps & services* in
Google Home, *Other Matter assistants* in Alexa): Matter lets several assistants share the device.

## Code

- `mapping.js`: pure mapping between the box state and the Matter attributes (modes, brightness, colour
  conversions hue/saturation, CIE xy and colour temperature). Tested by `npm test` at the root of the repository.
- `bridge.js`: the Matter node ([matter.js](https://github.com/matter-js/matter.js)), a bridge with three
  bridged devices, and the AmbiVision client of `server/ambivision.js`. Every command waits for the box's
  confirmation; the state the box reads back puts the Matter attributes right.

This folder has its own dependencies (`@matter/main`): the server and the remote stay free of npm dependencies.
