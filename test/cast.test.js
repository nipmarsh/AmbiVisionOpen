import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { inflateSync } from 'node:zlib';
import { CastPicture, decode, encode, mdnsQuery, parseCast, readMessages } from '../server/cast.js';
import { fakeDevice as fake, mdnsAnswer as answer } from './fake-cast.js';
import { COLOURS, followPattern, patternPng } from '../server/pattern.js';

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ambi-cast-'));
test.after(() => fs.rmSync(dir, { recursive: true, force: true }));
// Certificate made for this run only: no key in the repository
execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-subj', '/CN=fake-cast', '-days', '2',
  '-keyout', path.join(dir, 'k'), '-out', path.join(dir, 'c')], { stdio: 'ignore' });
const cert = { key: fs.readFileSync(path.join(dir, 'k')), cert: fs.readFileSync(path.join(dir, 'c')) };

async function until(what, f, ms = 5000) {
  const end = Date.now() + ms;
  for (;;) {
    const v = await f();
    if (v) return v;
    if (Date.now() > end) assert.fail(`timed out: ${what}`);
    await new Promise((r) => setTimeout(r, 10));
  }
}

async function fakeDevice(t, options) {
  const dev = await fake(cert, options);
  t.after(dev.stop);
  return dev;
}

// --- mDNS -------------------------------------------------------------------------------------------
test('mDNS: devices with a screen are listed with their name, speakers are not', () => {
  assert.deepEqual(parseCast(answer({ id: 'ab12', fn: 'Télé=salon', md: 'Any TV', ca: '464901' }, { port: 8010 }), '10.0.0.1'),
    [{ id: 'ab12', name: 'Télé=salon', model: 'Any TV', ip: '192.168.1.9', port: 8010 }]);
  assert.deepEqual(parseCast(answer({ id: 'ab12', fn: 'Kitchen', md: 'Nest Mini', ca: '198660' }), '10.0.0.1'), []);
  assert.deepEqual(parseCast(answer({ id: 'a}b', fn: 'x', ca: '1' }), '10.0.0.1'), []);
});
test('mDNS: malformed packets never throw nor loop', () => {
  const good = answer({ id: 'ab12', fn: 'x', ca: '1' });
  for (let n = 0; n < good.length; n++) assert.ok(Array.isArray(parseCast(good.subarray(0, n), '1.2.3.4')));
  const loop = Buffer.concat([Buffer.from([0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0xc0, 12]), Buffer.alloc(10)]);
  assert.deepEqual(parseCast(loop, '1.2.3.4'), []);
  assert.deepEqual(parseCast(mdnsQuery(), '1.2.3.4'), []);
});

// --- Messages ---------------------------------------------------------------------------------------
test('messages: encoded and decoded, cut anywhere, several at once', () => {
  const long = 'é'.repeat(300);
  const both = Buffer.concat([encode('a', 'media', { type: 'X', long }), encode('b', 'receiver', { type: 'Y' })]);
  assert.deepEqual(decode(encode('a', 'media', { type: 'X', long }).subarray(4)), { src: 'sender-0', dst: 'a', ns: 'media', msg: { type: 'X', long } });
  for (const size of [1, 7, both.length]) {
    const got = []; let feed;
    readMessages({ on: (_, f) => { feed = f; }, destroy: (e) => { throw e; } }, (m) => got.push(m.msg.type));
    for (let i = 0; i < both.length; i += size) feed(both.subarray(i, i + size));
    assert.deepEqual(got, ['X', 'Y']);
  }
});

test('pattern pictures: plain, and the same colours as the pattern page', () => {
  const page = fs.readFileSync(new URL('../public/mire.html', import.meta.url), 'utf8');
  assert.deepEqual(COLOURS, [...page.matchAll(/\['(#[0-9a-f]{6})'/gi)].map((m) => m[1].toLowerCase()));
  const png = patternPng(10, 4, 3);
  assert.equal(png.toString('latin1', 1, 4), 'PNG');
  const plte = png.indexOf('PLTE');
  assert.equal(png.toString('hex', plte + 4, plte + 7), 'ff8000');
  const idat = png.indexOf('IDAT');
  assert.deepEqual(inflateSync(png.subarray(idat + 4, idat + 4 + png.readUInt32BE(idat - 4))), Buffer.alloc(15));
  assert.equal(patternPng(12), null);
});

// --- A device ---------------------------------------------------------------------------------------
test('cast: starts the receiver, shows colours, answers PING, closes', async (t) => {
  const dev = await fakeDevice(t);
  const lost = [];
  const c = new CastPicture(dev.at, (x) => lost.push(x));
  await c.connect();
  await c.launch();
  await c.show('http://x/1.png');
  await c.show('http://x/2.png');
  dev.sockets.forEach((s) => s.write(encode('sender-0', 'tp.heartbeat', { type: 'PING' }, 'receiver-0')));
  await until('PONG', () => dev.pongs);
  await c.close();
  assert.deepEqual(dev.types(), ['LAUNCH', 'LOAD', 'LOAD', 'STOP']);
  assert.equal(dev.app, null);
  assert.deepEqual(lost, []);
});
test('cast: a refusal and an unreachable device are errors', async (t) => {
  const c = new CastPicture((await fakeDevice(t, { refuse: true })).at);
  await c.connect();
  await assert.rejects(c.launch(), { code: 'refused' });
  await c.close();
  await assert.rejects(new CastPicture({ ip: '127.0.0.1', port: 1 }).connect(), { code: 'connect' });
});

// --- Following the firmware's request ---------------------------------------------------------------
async function follow(t, dev, { device = { id: 'ab', name: 'Salon' }, found } = {}) {
  const fw = { c: 0, at: 1, want: 0, scan: false };
  const server = http.createServer((q, r) => r.end(JSON.stringify(fw)));
  await new Promise((r) => server.listen(0, '127.0.0.1', r));
  const file = path.join(dir, `${Math.random()}`.slice(2), 'cast.json');
  const saved = [];
  const list = found || [{ id: 'ab', name: 'Salon', model: 'TV', ...dev.at }];
  const p = followPattern({ state: `http://127.0.0.1:${server.address().port}/mire/state`, port: 80, file, device, save: (d) => saved.push(d), find: async () => [...list], every: 20 });
  t.after(async () => { await p.stop(); server.closeAllConnections(); server.close(); });
  const read = () => JSON.parse(fs.readFileSync(file, 'utf8'));
  return { fw, p, saved, read, state: (s) => until(s, () => read().state === s && read()) };
}
const settle = () => new Promise((r) => setTimeout(r, 150));

test('request: shown, colour followed and confirmed, then closed', async (t) => {
  const dev = await fakeDevice(t);
  const { fw, read, state } = await follow(t, dev);
  await settle();
  assert.deepEqual(dev.log, []); // nothing before a request
  Object.assign(fw, { want: 1, c: 2, at: 5 });
  assert.equal((await state('shown')).shown, 5);
  assert.equal(dev.log.find((m) => m.type === 'LOAD').media.contentId, 'http://127.0.0.1:80/mire/2.png?5');
  Object.assign(fw, { c: 3, at: 6 });
  await until('second colour', () => read().shown === 6);
  fw.want = 0;
  await state('idle');
  assert.deepEqual(dev.types(), ['LAUNCH', 'LOAD', 'LOAD', 'STOP']);
  assert.equal(read().pid, process.pid);
});
test('request: no device chosen, nothing is cast', async (t) => {
  const dev = await fakeDevice(t);
  const { fw, read } = await follow(t, dev, { device: null });
  fw.want = 1;
  await settle();
  assert.deepEqual(dev.log, []);
  assert.equal(read().state, 'idle');
});
test('request: someone else takes the device, it is left alone until the next request', async (t) => {
  const dev = await fakeDevice(t);
  const { fw, state } = await follow(t, dev);
  fw.want = 1;
  await state('shown');
  dev.app = { appId: 'Netflix', sessionId: 'nf', transportId: 'nf' };
  dev.broadcast();
  await state('taken');
  fw.at++;
  await settle();
  fw.want = 0;
  await state('idle');
  assert.equal(dev.app.appId, 'Netflix');
  assert.deepEqual(dev.types(), ['LAUNCH', 'LOAD']);
  fw.want = 2;
  await state('shown');
});
test('request: connection lost, the next request starts again; the end closes what was started', async (t) => {
  const dev = await fakeDevice(t);
  const { fw, state } = await follow(t, dev);
  fw.want = 1;
  await state('shown');
  dev.sockets.forEach((s) => s.destroy());
  assert.equal((await state('failed')).error, 'lost');
  fw.want = 2; // no pause in between
  await state('shown');
  dev.sockets.forEach((s) => s.destroy());
  await state('failed');
  fw.want = 0;
  await state('idle');
  assert.equal(dev.app, null);
});
test('request: device not found, or picture refused: failure reported once, receiver closed', async (t) => {
  const away = await follow(t, null, { found: [] });
  away.fw.want = 1;
  assert.equal((await away.state('failed')).error, 'notfound');
  const dev = await fakeDevice(t, { load: () => false });
  const { fw, state } = await follow(t, dev);
  fw.want = 1;
  assert.equal((await state('failed')).error, 'refused');
  await settle();
  assert.deepEqual(dev.types(), ['LAUNCH', 'LOAD', 'STOP']);
});
test('search and choice: devices listed, choice kept, Off closes', async (t) => {
  const dev = await fakeDevice(t);
  const { fw, read, saved, state } = await follow(t, dev, { device: null });
  fw.scan = true;
  await until('list', () => read().found.length);
  fw.scan = false;
  assert.deepEqual(read().found, [{ id: 'ab', name: 'Salon', model: 'TV' }]);
  Object.assign(fw, { device: 'ab', want: 1 });
  await state('shown');
  assert.deepEqual(saved, [{ id: 'ab', name: 'Salon' }]);
  fw.device = '';
  await until('closed', () => dev.app === null && read().id === '');
  assert.deepEqual(saved.at(-1), null);
});
