// Matter bridge for the AmbiVision box: Google Home, Alexa, Apple Home and Home Assistant see three devices
// (Ambilight, Ambiance, Musique) and drive the box over its own protocol (UDP 45457), with no cloud.
//
//   cd integrations/matter && npm install && npm start      (AMBI_IP=192.168.x.y to skip discovery)
//
// The first start prints a QR code and an 11-digit code: add a "Matter device" in Google Home / Alexa with it.
// Runs on any always-on machine of the network (Mac, Raspberry Pi, NAS). Pairing data (fabric keys) is kept in
// .local/ next to this file: private, never commit it.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { Environment, ServerNode, Endpoint, VendorId } from '@matter/main';
import { AggregatorEndpoint } from '@matter/main/endpoints/aggregator';
import { BridgedDeviceBasicInformationServer } from '@matter/main/behaviors/bridged-device-basic-information';
import { ColorControlServer } from '@matter/main/behaviors/color-control';
import { DimmableLightDevice } from '@matter/main/devices/dimmable-light';
import { ExtendedColorLightDevice } from '@matter/main/devices/extended-color-light';
import { OnOffPlugInUnitDevice } from '@matter/main/devices/on-off-plug-in-unit';
import { QrCode } from '@matter/main/types';
import { AmbiVisionClient } from '../../server/ambivision.js';
import { matterFromBox, commandsFor, colorFromMatter } from './mapping.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const LOCAL = process.env.AMBI_MATTER_DIR || path.join(here, '.local');
fs.mkdirSync(LOCAL, { recursive: true });
// Factory reset of the box (App::factoryReset leaves .reset): forget every assistant and the pairing code
if (fs.existsSync(path.join(LOCAL, '.reset'))) {
  for (const f of ['storage', 'pairing.json', 'status.json', '.reset']) fs.rmSync(path.join(LOCAL, f), { recursive: true, force: true });
  console.log('Factory reset: Matter pairing forgotten');
}
Environment.default.vars.set('storage.path', path.join(LOCAL, 'storage'));

// Pairing code: random, made once and kept (the Matter test code 20202021 is public)
const INVALID = new Set([0, 11111111, 22222222, 33333333, 44444444, 55555555, 66666666, 77777777, 88888888, 99999999, 12345678, 87654321]);
const pairingFile = path.join(LOCAL, 'pairing.json');
let pairing;
try { pairing = JSON.parse(fs.readFileSync(pairingFile, 'utf8')); } catch { /* first start */ }
if (!pairing) {
  let passcode;
  do passcode = crypto.randomInt(1, 99999999); while (INVALID.has(passcode));
  pairing = { passcode, discriminator: crypto.randomInt(0, 4096), serial: crypto.randomBytes(6).toString('hex') };
  fs.writeFileSync(pairingFile, JSON.stringify(pairing, null, 2), { mode: 0o600 });
}

// Build number when installed by the box (runtime/ambi-matter_<build>.mjs), 0 when run from the sources
const SELF = path.basename(fileURLToPath(import.meta.url));
const BUILD = Number(/^ambi-matter_(\d+)\.mjs$/.exec(SELF)?.[1]) || 0;

// --- The box --------------------------------------------------------------------------------------------------
const client = new AmbiVisionClient({ ip: process.env.AMBI_IP || null, transport: process.env.AMBI_TRANSPORT });
const log = (msg) => console.log(`${new Date().toLocaleTimeString()} ${msg}`);
client.on('log', (e) => { if (e.level === 'error' || (e.level === 'info' && /selected|found/i.test(e.msg))) log(e.msg); });
await client.start();

// --- The Matter node ------------------------------------------------------------------------------------------
const server = await ServerNode.create({
  id: 'ambivision-bridge',
  network: { port: Number(process.env.AMBI_MATTER_PORT || 5540) },
  commissioning: { passcode: pairing.passcode, discriminator: pairing.discriminator },
  productDescription: { name: 'AmbiVision', deviceType: AggregatorEndpoint.deviceType },
  basicInformation: {
    vendorName: 'AmbiVision Open', vendorId: VendorId(0xfff1), productName: 'AmbiVision bridge', productId: 0x8000,
    nodeLabel: 'AmbiVision', serialNumber: `ambi-${pairing.serial}`, uniqueId: `ambi-uid-${pairing.serial}`,
    hardwareVersion: 1, hardwareVersionString: 'AmbiVision Pro',
    softwareVersion: BUILD || 1, softwareVersionString: BUILD ? `build ${BUILD}` : 'dev',
  },
});
const aggregator = new Endpoint(AggregatorEndpoint, { id: 'aggregator' });
await server.add(aggregator);

const bridged = (id, name) => ({
  id,
  bridgedDeviceBasicInformation: { nodeLabel: name, productName: name, reachable: false, uniqueId: `ambi-${pairing.serial}-${id}` },
});
const devices = {
  ambilight: new Endpoint(DimmableLightDevice.with(BridgedDeviceBasicInformationServer), bridged('ambilight', 'Ambilight')),
  ambiance: new Endpoint(ExtendedColorLightDevice.with(BridgedDeviceBasicInformationServer,
    ColorControlServer.with('HueSaturation', 'Xy', 'ColorTemperature')), {
    ...bridged('ambiance', 'Ambiance'),
    // white from 2000 K (500 mireds) to 8000 K (125 mireds), as the strip's own white setting
    colorControl: { colorTempPhysicalMinMireds: 125, colorTempPhysicalMaxMireds: 500, coupleColorTempToLevelMinMireds: 125, colorTemperatureMireds: 250,
      colorMode: 0, enhancedColorMode: 0, remainingTime: 0, currentHue: 0, currentSaturation: 0, currentX: 20542, currentY: 21547 },
  }),
  music: new Endpoint(OnOffPlugInUnitDevice.with(BridgedDeviceBasicInformationServer), bridged('music', 'Musique')),
};
for (const ep of Object.values(devices)) await aggregator.add(ep);

// --- Controller -> box ------------------------------------------------------------------------------------------
// Changes are gathered per device for 250 ms (a colour arrives as hue then saturation, a transition as many
// steps), then sent as one confirmed batch. Changes made by this bridge itself (offline context) are ignored.
const pending = {};
function queue(dev, patch) {
  const p = (pending[dev] ??= { ask: {}, timer: null });
  Object.assign(p.ask, patch);
  clearTimeout(p.timer);
  p.timer = setTimeout(() => flush(dev), 250);
}
async function flush(dev) {
  const { ask } = pending[dev]; delete pending[dev];
  if (ask.color === true) ask.color = colorFromMatter(devices[dev].state.colorControl);
  const list = commandsFor(client.state, dev, ask);
  if (!list.length) return;
  const r = await client.runCommands(list).catch((e) => ({ error: e.message }));
  const ok = r && !r.error && r.acked >= r.expected;
  log(`${dev} ${JSON.stringify(ask)} -> ${list.map((c) => c.name).join(', ')} ${ok ? 'OK' : `not confirmed (${r?.error || `${r?.acked}/${r?.expected}`})`}`);
  // the box's answer (state read back) puts the Matter attributes right, also when it refused
}
const fromController = (fn) => (value, _old, context) => { if (!context?.offline) fn(value); };
for (const [dev, ep] of Object.entries(devices)) {
  ep.events.onOff.onOff$Changed.on(fromController((v) => queue(dev, { on: v })));
  if (dev !== 'music') ep.events.levelControl.currentLevel$Changed.on(fromController((v) => { if (v != null) queue(dev, { level: v }); }));
}
for (const attr of ['currentHue', 'currentSaturation', 'currentX', 'currentY', 'colorTemperatureMireds']) {
  devices.ambiance.events.colorControl[`${attr}$Changed`].on(fromController(() => queue('ambiance', { color: true })));
}

// --- Box -> Matter ----------------------------------------------------------------------------------------------
let reachable = null;
async function syncFromBox() {
  const online = client.online;
  if (online !== reachable) {
    reachable = online;
    for (const ep of Object.values(devices)) await ep.set({ bridgedDeviceBasicInformation: { reachable: online } });
    log(online ? `Box online (${client.ip})` : 'Box offline');
  }
  if (!online || client.state.currentMode == null) return;
  const m = matterFromBox(client.state);
  for (const dev of Object.keys(devices)) {
    if (pending[dev]) continue; // a controller change is on its way: do not undo it
    const ep = devices[dev];
    const patch = {};
    if (ep.state.onOff.onOff !== m[dev].on) patch.onOff = { onOff: m[dev].on };
    if (m[dev].level != null && ep.state.levelControl && ep.state.levelControl.currentLevel !== m[dev].level) patch.levelControl = { currentLevel: m[dev].level };
    const c = m[dev].color;
    if (c && ep.state.colorControl) {
      const cc = ep.state.colorControl;
      const same = cc.colorMode === 1 ? cc.currentX === c.x && cc.currentY === c.y
        : cc.colorMode === 0 ? cc.currentHue === c.hue && cc.currentSaturation === c.saturation : false;
      if (!same) patch.colorControl = { colorMode: 0, currentHue: c.hue, currentSaturation: c.saturation, currentX: c.x, currentY: c.y };
    }
    if (Object.keys(patch).length) await ep.set(patch).catch((e) => log(`${dev}: ${e.message}`));
  }
}
let syncing = Promise.resolve();
const sync = () => { syncing = syncing.then(syncFromBox).catch((e) => log(`Sync: ${e.message}`)); };
client.on('state', sync);
client.on('status', sync);
setInterval(() => client.online && client.requestSettings(), 30000); // changes made by the remote or the IR remote

// --- Start ------------------------------------------------------------------------------------------------------
await server.start();
const { qrPairingCode, manualPairingCode } = server.state.commissioning.pairingCodes;
if (!server.lifecycle.isCommissioned) {
  console.log(`\n${QrCode.get(qrPairingCode)}\n`);
  console.log(`Add a Matter device in Google Home / Alexa / Apple Home with this QR code or the code ${manualPairingCode}\n`);
} else {
  log('Matter bridge ready (already paired). Delete .local/ to pair again from scratch.');
}

// Status for the box (on the box, the firmware relays it to the remote: MATTER=): pairing code and whether at
// least one assistant has paired. Written atomically, at start-up, on each (de)commissioning and every 30 s.
const statusFile = path.join(LOCAL, 'status.json');
function writeStatus() {
  const fabrics = server.state.operationalCredentials?.commissionedFabrics ?? 0;
  const s = { pid: process.pid, at: Date.now(), paired: fabrics > 0, fabrics, manual: manualPairingCode, qr: qrPairingCode };
  try { fs.writeFileSync(`${statusFile}.tmp`, JSON.stringify(s)); fs.renameSync(`${statusFile}.tmp`, statusFile); } catch (e) { log(`status: ${e.message}`); }
}
writeStatus();
server.lifecycle.commissioned.on(() => { log('Paired with an assistant'); writeStatus(); });
server.lifecycle.decommissioned.on(() => { log('No assistant paired any more'); writeStatus(); });
setInterval(writeStatus, 30000);

// Installed by a firmware update as runtime/ambi-matter_<build>.mjs: when a newer one arrives, stop; systemd
// starts the newest (ambi-matter-start.sh). Pairing data stays in AMBI_MATTER_DIR.
const ownBuild = BUILD;
if (ownBuild) {
  setInterval(() => {
    let newest = ownBuild;
    try { for (const f of fs.readdirSync(here)) newest = Math.max(newest, Number(/^ambi-matter_(\d+)\.mjs$/.exec(f)?.[1]) || 0); } catch { /* */ }
    if (newest > ownBuild) { log(`Bridge build ${newest} installed: restarting on it`); stop(); }
  }, 60000);
}

async function stop() { client.stop(); await server.close(); try { fs.unlinkSync(statusFile); } catch { /* */ } process.exit(0); }
process.on('SIGINT', stop);
process.on('SIGTERM', stop);
