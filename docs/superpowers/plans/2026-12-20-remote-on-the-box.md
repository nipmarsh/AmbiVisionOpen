# The remote, served by the box: implementation plan

**Goal:** `http://ambivision.local` opens the web remote, served by the box itself.

**Architecture:** the existing `server/` and `public/` bundled into one file, run by its own systemd service on
port 80 in a "box mode" tied to 127.0.0.1. `systemd-resolved` announces the name.

**Tech stack:** Node 20 (Debian), esbuild (already used for Matter), C++20 updater, systemd.

**Spec:** [the design](../specs/2026-12-20-remote-on-the-box-design.md)

## Global constraints

- No runtime npm dependency in `server/` and `public/`.
- Same UI on every platform; new strings have a French entry in `public/i18n.js`.
- `.ambi` files stay installable by older firmware and through older desktop apps.

## Review focus

- A bridge server reached by a local name (`http://nas.lan:8080`) must keep working: filter only public names.
- The firmware restarting must not make the box mode pick another box on the network.
- An address shown for the projector must never be 127.0.0.1.
- The web service must not restart in the middle of the update it is serving.
- A release without its `web` file reachable (404) must still install the firmware; a bad signature must not.

## Tasks

### 1. Server: site filter and box mode
Files: `server/guard.js` (new), `server/index.js`, `server/ambivision.js`, `public/net-client.js`,
`test/server-box.test.js` (new).

- [ ] Tests: `refusal({ method, host, origin }, extra)` returns null or a reason. Allowed hosts: IP addresses,
  `localhost`, names without a dot, `.local`, `.lan`, `.home`, `.internal`, `.home.arpa`, `AMBI_HOSTS`. Refused:
  public names; a non-GET request with another `Origin`, or `Origin: null`.
- [ ] Tests: `NetClient({ ip, fixed: true })` pings only its IP, never changes device, sends Wi-Fi to its IP.
- [ ] `AMBI_ON_BOX=1`: fixed client on 127.0.0.1; `snapshot()` gains `onBox` and `address` (LAN IPv4).

### 2. Remote on the box
Files: `public/app.js`, `public/index.html`.

- [ ] Shown addresses use `status.address || status.ip`; device search, manual address and the two buttons of the
  connection card are hidden when `status.onBox`.

### 3. One-file bundle
Files: `tools/build-web.mjs`, `tools/build-web.sh` (new), `server/index.js`, `test/server-box.test.js`.

- [ ] `sh tools/build-web.sh <out.mjs>`; `public/` is embedded. Named `ambi-web_<n>.mjs`, it stops when a newer
  one is present and no update is running.
- [ ] Test: the bundle, alone in a temporary folder, serves `/`, `/app.js` and `/api/status`.

### 4. Updates
Files: `firmware/src/updater.{h,cpp}`, `server/index.js`, `tools/release-firmware.sh`.

- [ ] `latest.json` `"web": {"file": "ambi-web_<build>.mjs", "sha256"}`; 404 skips it, anything else wrong
  refuses the update; the two newest are kept.

### 5. Box
Files: `os/rootfs/**` (service, start script, resolved and NetworkManager settings), `tools/make-armbian-sd.sh`,
`tools/install-web.sh` (new).

### 6. Docs, full tests, trial on the box
README, CLAUDE.md, `docs/ARMBIAN.md`; `npm test`; firmware build and tests; then the checks of the design's
"On the box" list.
