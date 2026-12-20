# The remote, served by the box: design

Status: approved on 2026-12-20.

## Intent

Open `http://ambivision.local` in Chrome, on the same network as the box, and get the web remote: no computer
running the bridge server, no app to install.

## Goals

- The same remote as today (`public/`), unchanged in look and features, firmware upload included.
- Works without Internet, and on the setup access point (`http://10.42.0.1`), so Wi-Fi setup needs no app.
- Part of new images; follows the `.ambi` updates afterwards.
- The LEDs never suffer from it: the firmware keeps the CPU priority.

## Non-goals

- `ambivision.pro`, HTTPS, access from the Internet.
- A login. Anyone on the local network can already drive the box through port 45457.
- Replacing the desktop and phone apps, or the bridge server on a computer.

## Approaches

| | For | Against |
|---|---|---|
| **1. Separate Node service (chosen)** | Reuses `server/` as is; a crash touches neither the LEDs nor Matter | One more Node process (memory to be measured; 316 MB available today) |
| 2. Inside the Matter service | Saves one process | A crash or restart takes both down |
| 3. In the C++ firmware | Lightest | The API is written and maintained twice |

## Design

**One file.** `tools/build-web.sh` bundles `server/` and the files of `public/` into `ambi-web_<build>.mjs`, with
the esbuild already used for the Matter bridge. No new runtime dependency.

**Service.** `ambi-web.service` runs the newest `runtime/ambi-web_<n>.mjs` as `lufa`, on port 80
(`CAP_NET_BIND_SERVICE` only), with low priority and a memory limit. Its data is in `/home/lufa/.ambi-web`.
The test pattern stays on port 8080.

**Name.** The host name is already `ambivision`. mDNS is turned on in `systemd-resolved` and in NetworkManager's
connection defaults; both have it off today. No new package. Port 5353 is shared with the Matter bridge and the
WLED search: to be checked on the box.

**Box mode of the server** (`AMBI_ON_BOX=1`):
- always talks to 127.0.0.1; device search and selection are off, and the remote hides them;
- addresses shown to the user (test pattern) use the box's address on the network, never 127.0.0.1 (a projector may not resolve `.local`).

**Protection against other web sites.** A page open in the browser could otherwise send commands to a permanent
address. The server refuses requests whose `Host` is a public name (addresses and local names such as `ambivision.local` or
`nas.lan` pass; `AMBI_HOSTS` adds others), and
`POST` requests whose `Origin` is another site. This applies to every way of running the server.

**Updates.** `latest.json` gains an optional `web` entry, signed and verified like `matter`.
- A wrong checksum or signature refuses the whole update.
- A missing file (404) installs the rest: desktop apps up to 1.1.2 do not pass the new file on.
- The service restarts on a newer file, but waits for the end of an update it is itself serving, so that the
  remote can show the result.

**Existing boxes.** `tools/install-web.sh [ssh host]`, run once: installs the service, the mDNS settings and the
first bundle. The user types the `sudo` password. Images built from now on need nothing.

## Tests

- Node: `Host` / `Origin` filter, box mode, static files served from the bundle, update archive with and without
  `web`.
- Firmware: `latest.json` with `web`, without it, with a 404, with a bad signature.
- On the box: name found from Chrome on the Mac and on a phone, after a reboot too; memory used; LED frame rate
  before and after; Matter and the WLED search still working; Wi-Fi setup through the access point; an update
  installed from `http://ambivision.local`.

## Known limits

- Chrome shows "Not secure": plain HTTP.
- Old Android versions do not resolve `.local`: use the IP address.
- With two boxes on one network, the second gets another name from mDNS; reach it by its IP address.
