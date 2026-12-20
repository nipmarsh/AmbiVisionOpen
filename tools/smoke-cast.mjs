// Run by tools/smoke-cast.sh, next to the firmware and the web remote: plays a Cast device and a remote.
import assert from 'node:assert/strict';
import dgram from 'node:dgram';
import fs from 'node:fs';
import os from 'node:os';
import { fakeDevice, mdnsAnswer } from '../test/fake-cast.js';
import { build, parsePayload } from '../public/protocol.js';

const dir = process.argv[2];
const ip = Object.values(os.networkInterfaces()).flat().find((i) => i.family === 'IPv4' && !i.internal).address;
const loaded = [];
const dev = await fakeDevice({ key: fs.readFileSync(`${dir}/k`), cert: fs.readFileSync(`${dir}/c`) }, {
  port: 8009, host: '0.0.0.0',
  load: async (url) => { // fetches the picture, like a real device
    const r = await fetch(url);
    const png = Buffer.from(await r.arrayBuffer());
    loaded.push({ url, colour: png.toString('hex', png.indexOf('PLTE') + 4, png.indexOf('PLTE') + 7) });
    return r.ok;
  },
});
const mdns = dgram.createSocket({ type: 'udp4', reuseAddr: true });
mdns.on('message', (m, r) => mdns.send(mdnsAnswer({ id: 'ab12', fn: 'Télé', md: 'Fake TV', ca: '5' }, { ip: ip.split('.').map(Number) }), r.port, r.address));
mdns.bind(5353, () => mdns.addMembership('224.0.0.251', ip));

const udp = dgram.createSocket('udp4');
const ask = (text) => new Promise((resolve) => {
  const done = (m) => { clearTimeout(tm); udp.off('message', done); resolve(m ? m.toString('latin1') : ''); };
  const tm = setTimeout(done, 1000, null);
  udp.on('message', done);
  udp.send(Buffer.from(`AmbiVision${text}`, 'latin1'), 45457, '127.0.0.1');
});
async function until(what, f, ms = 60000) { // emulated: slow
  for (const end = Date.now() + ms; Date.now() < end; await new Promise((r) => setTimeout(r, 200))) {
    const r = await ask('5');
    const { state } = parsePayload(r.replace(/^AmbiVision/, '')) || {};
    if (state && f(state)) { console.log(`OK   ${what}`); return state; }
  }
  return assert.fail(`timed out: ${what}`);
}
const shown = (s) => s.cast?.state === 'shown' && s.cast.shown === s.mire.seq;
try {
  await until('the firmware reports the web remote', (s) => s.cast?.state === 'idle');
  await ask(build.castScan());
  const s = await until('search', (x) => x.castFound && !x.castFound.scanning && x.castFound.devices.length);
  assert.deepEqual(s.castFound.devices, [{ id: 'ab12', name: 'Télé', model: 'Fake TV' }]);
  await ask(build.castDevice('ab12'));
  await until('device chosen', (x) => x.cast.id === 'ab12' && x.cast.name === 'Télé');
  assert.deepEqual(dev.types(), []);
  await ask(build.mire(2));
  await ask(build.mireWant(true));
  await until('red shown', shown);
  await ask(build.mire(10));
  await until('orange shown', shown);
  assert.deepEqual(loaded.map((l) => l.colour), ['ff0000', 'ff8000']);
  await ask(build.mireWant(false));
  await until('closed', (x) => x.cast.state === 'idle' && !dev.app);
  assert.deepEqual(dev.types(), ['LAUNCH', 'LOAD', 'LOAD', 'STOP']);
  process.exit(0);
} catch (e) { console.error(`FAIL ${e.message}`, loaded, dev.types()); process.exit(1); }
