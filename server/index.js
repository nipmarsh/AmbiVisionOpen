// Bridge server: serves the web UI and relays commands to the AmbiVision (UDP/TCP 45457).
// No dependency: node server/index.js
//
// Environment variables:
//   PORT=8080            HTTP port
//   HOST=0.0.0.0         listening interface (0.0.0.0 = reachable from the phone)
//   AMBI_IP=192.168.1.50 device IP (otherwise: last IP used, otherwise automatic discovery)
//   AMBI_TRANSPORT=udp   udp (default) or tcp
//   AMBI_EXTRA=127.0.0.1 extra discovery targets (comma-separated)
//   AMBI_ON_BOX=1        this machine IS the box (os/, ambi-web.service): always 127.0.0.1, no search
//   AMBI_HOSTS=a.b.com   public names to accept (reverse proxy); local names and addresses always are (guard.js)
//   AMBI_RELEASE_API=url where the box looks for its updates (default: latest GitHub release, releases.js)
//   AMBI_DATA=folder     where config.json is kept (default: data/ next to the server)
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import dgram from 'node:dgram';
import os from 'node:os';
import { AmbiVisionClient } from './ambivision.js';
import { refusal } from './guard.js';
import { followPattern, patternPng } from './pattern.js';
import { Releases } from './releases.js';
import { build } from '../public/protocol.js';

// One-file build for the box (tools/build-web.mjs): the files of public/ are inside, { name: Buffer }
const ASSETS = globalThis.AMBI_ASSETS || null;

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const PUBLIC = path.join(ROOT, 'public');
const DATA = process.env.AMBI_DATA || path.join(ROOT, 'data'); // AMBI_DATA: writable folder (desktop app)
const CONFIG = path.join(DATA, 'config.json');

function loadConfig() {
  try { return JSON.parse(fs.readFileSync(CONFIG, 'utf8')); } catch { return {}; }
}
function saveConfig(patch) {
  const cfg = { ...loadConfig(), ...patch };
  fs.mkdirSync(DATA, { recursive: true });
  fs.writeFileSync(CONFIG, JSON.stringify(cfg, null, 2));
}

const cfg = loadConfig();
const ON_BOX = process.env.AMBI_ON_BOX === '1';
const HOSTS = (process.env.AMBI_HOSTS || '').toLowerCase().split(',').map((s) => s.trim()).filter(Boolean);
const client = new AmbiVisionClient({
  ip: ON_BOX ? '127.0.0.1' : process.env.AMBI_IP || cfg.ip || null,
  fixed: ON_BOX,
  transport: ON_BOX ? 'udp' : process.env.AMBI_TRANSPORT || cfg.transport || 'udp',
  extraTargets: (process.env.AMBI_EXTRA || '').split(',').map((s) => s.trim()).filter(Boolean),
});

// --- Log & SSE -----------------------------------------------------------------------------------
const logRing = [];
const sseClients = new Set();
function broadcast(event, data) {
  const msg = `event: ${event}\ndata: ${JSON.stringify(data)}\n\n`;
  for (const res of sseClients) res.write(msg);
}
client.on('log', (entry) => {
  logRing.push(entry);
  if (logRing.length > 300) logRing.shift();
  const tag = { tx: '→', rx: '←', info: '·', error: '!' }[entry.level] || '·';
  console.log(`${new Date(entry.t).toLocaleTimeString()} ${tag} ${entry.msg.replace(/\n/g, '\\n')}`);
  broadcast('log', entry);
});
client.on('status', (s) => broadcast('status', s));
client.on('image', (i) => broadcast('image', i));
client.on('select', (ip) => saveConfig({ ip }));

// --- HTTP ----------------------------------------------------------------------------------------
const MIME = {
  '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8',
  '.svg': 'image/svg+xml', '.png': 'image/png', '.json': 'application/json', '.webmanifest': 'application/manifest+json',
};

function sendJson(res, code, obj) {
  res.writeHead(code, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' });
  res.end(JSON.stringify(obj));
}

// Update by file: .ambi archive (ustar tar from tools/release-firmware.sh) = latest.json + binary
// + signature. The server opens it, serves it to the device on /update/ and gives it the address; the DEVICE
// checks the signature (installed public key) before installing: an unsigned file is refused.
const UPDATE_DIR = path.join(DATA, 'update');

// Follows a firmware update after sending it: asks the device for its state every 2 s (it restarts at the
// end) until it reports a result, for at most 6 min. client.update feeds the progress shown by the remote.
let updateTimer = null;
function followUpdate(buildNo, total, onResult) {
  clearInterval(updateTimer);
  const t0 = Date.now();
  client.update = { build: buildNo, phase: 'sent', sent: 0, total, startedAt: t0 };
  client.emit('status', client.snapshot());
  updateTimer = setInterval(() => {
    const u = client.update;
    const st = client.state.updateState || '';
    // Finished: the device runs the new build (after its restart), or reports a failure. The build number is the
    // proof: a device updated by an older firmware does not say "updated to build N".
    // (up to date: nothing newer to install, same build sent again). Not in the first seconds: the state may still be
    // the one of an earlier check.
    const done = (u.phase === 'downloaded' && client.state.build === buildNo && client.online)
      || (/did not start|^error|^up to date/.test(st) && Date.now() - t0 > 5000);
    if (done || Date.now() - t0 > 6 * 60 * 1000) {
      clearInterval(updateTimer);
      u.phase = done ? 'finished' : 'timeout';
      client.emit('status', client.snapshot());
      // success: the bar goes away after a short look at "Updated"; a failure stays readable for a minute
      const ok = done && client.state.build === buildNo;
      onResult?.(ok);
      setTimeout(() => { if (client.update === u) { client.update = null; client.emit('status', client.snapshot()); } }, ok ? 4000 : 60000);
      return;
    }
    client.requestSettings();
  }, 2000);
}
function readRaw(req, max = 40e6) {
  return new Promise((resolve, reject) => {
    const parts = []; let n = 0;
    req.on('data', (c) => { n += c.length; if (n > max) { req.destroy(); reject(new Error('File too large')); } else parts.push(c); });
    req.on('end', () => resolve(Buffer.concat(parts)));
    req.on('error', reject);
  });
}
function untar(buf) {
  const files = {};
  for (let o = 0; o + 512 <= buf.length;) {
    const hdr = buf.subarray(o, o + 512);
    if (hdr.every((b) => b === 0)) break;
    const name = hdr.subarray(0, 100).toString('latin1').replace(/\0.*$/s, '');
    const size = parseInt(hdr.subarray(124, 136).toString('latin1').replace(/\0.*$/s, '').trim() || '0', 8);
    const type = String.fromCharCode(hdr[156] || 48);
    o += 512;
    if (type === '0' || type === '\0') files[path.basename(name)] = buf.subarray(o, o + size);
    o += Math.ceil(size / 512) * 512;
  }
  return files;
}
// Address of this machine as seen from the device (interface routing to it)
function localAddressFor(ip) {
  return new Promise((resolve) => {
    const s = dgram.createSocket('udp4');
    s.connect(45457, ip, () => { const a = s.address().address; s.close(); resolve(a); });
    s.on('error', () => { s.close(); resolve(null); });
  });
}

function readBody(req) {
  return new Promise((resolve, reject) => {
    let data = '';
    req.on('data', (c) => { data += c; if (data.length > 1e5) req.destroy(); });
    req.on('end', () => { try { resolve(data ? JSON.parse(data) : {}); } catch (e) { reject(e); } });
    req.on('error', reject);
  });
}

// Opens an .ambi file, serves its content on /update/ and tells the device to install it.
// onResult(ok): called once the device has reported the result
async function installPackage(raw, onResult) {
  const files = untar(raw);
  const meta = files['latest.json'] ? JSON.parse(files['latest.json'].toString('utf8')) : null;
  if (!meta || !meta.file || !files[meta.file] || !files[`${meta.file}.sig`]) throw new Error('Invalid update file (latest.json, binary and signature expected)');
  if (!/^[\w.-]+$/.test(meta.file)) throw new Error('Invalid binary name');
  // optional Matter bridge (integrations/matter) and web remote of the same build, downloaded after the binary
  const extra = [meta.matter, meta.web].filter(Boolean).flatMap((x) => [x.file, `${x.file}.sig`]);
  if (meta.matter && (!/^ambi-matter_\d+\.mjs$/.test(meta.matter.file) || !files[meta.matter.file] || !files[`${meta.matter.file}.sig`])) {
    throw new Error('Invalid update file (Matter bridge missing)');
  }
  if (meta.web && (!/^ambi-web_\d+\.mjs$/.test(meta.web.file) || !files[meta.web.file] || !files[`${meta.web.file}.sig`])) {
    throw new Error('Invalid update file (web remote missing)');
  }
  if (!client.ip) throw new Error('Device not found');
  fs.rmSync(UPDATE_DIR, { recursive: true, force: true });
  fs.mkdirSync(UPDATE_DIR, { recursive: true });
  for (const f of ['latest.json', meta.file, `${meta.file}.sig`, ...extra]) fs.writeFileSync(path.join(UPDATE_DIR, f), files[f]);
  const me = await localAddressFor(client.ip);
  if (!me) throw new Error('Address of this machine unknown');
  const url = `http://${me}:${PORT}/update`;
  client.send(build.updateUrl(url));
  setTimeout(() => { client.send(build.updateFirmware()); client.scheduleRefresh(); }, 500);
  followUpdate(meta.build, files[meta.file].length, onResult);
  return { ok: true, build: meta.build, version: meta.version, url };
}

// Updates from GitHub (releases.js), on the box only
const releases = ON_BOX ? new Releases({
  api: process.env.AMBI_RELEASE_API || undefined,
  state: () => client.state,
  refresh: () => client.requestSettings(),
  busy: () => !!client.update,
  deliver: (file, r) => installPackage(file, (ok) => {
    // not left behind for the firmware's own periodic check, which would not wait for the LEDs to be idle
    fs.rmSync(UPDATE_DIR, { recursive: true, force: true });
    releases.done(r.build, ok);
  }),
  changed: () => client.emit('status', client.snapshot()),
  log: (m) => client.log('info', m),
  failed: cfg.failedBuild || 0,
  saveFailed: (failedBuild) => saveConfig({ failedBuild }),
}) : null;
if (releases) Object.defineProperty(client, 'release', { get: () => releases.view() }); // in every snapshot

const api = {
  'GET /api/status': () => client.snapshot(),
  'GET /api/log': () => logRing,
  'POST /api/discover': async () => ({ devices: await client.discover() }),
  'POST /api/select': ({ ip, transport }) => {
    if (transport && !ON_BOX) { client.transport = transport === 'tcp' ? 'tcp' : 'udp'; saveConfig({ transport: client.transport }); }
    client.select(String(ip));
    return client.snapshot();
  },
  'POST /api/refresh': () => { client.requestSettings(); return { ok: true }; },
  // { name: 'setMode', args: [1] } -> build.setMode(1). Several commands: { batch: [{name,args},...] }
  'POST /api/cmd': (body) => client.runCommands(body.batch || [body]),
  // Raw payload, without the "AmbiVision" prefix (e.g. "21" or "4 OVERALL_BRIGHTNESS={50} \n")
  'POST /api/raw': async ({ payload }) => {
    const r = await client.sendConfirmed([String(payload).replace(/\\n/g, '\n')]);
    client.scheduleRefresh();
    return r;
  },
  // Newer version found on GitHub (status.release): install it now. The progress is in status.update
  'POST /api/update/install': () => {
    if (!releases) throw Object.assign(new Error('Only on the box'), { code: 400 });
    releases.install().catch((e) => client.log('error', `Update from GitHub: ${e.message}`));
    return { ok: true };
  },
  // SSH password (user lufa): dedicated route so that it is never echoed in the answer
  'POST /api/ssh-password': ({ password, current }) => {
    try { client.send(build.sshPassword(String(password ?? ''), current ? String(current) : undefined)); } catch (e) { throw Object.assign(e, { code: e.code || 400 }); }
    client.refreshSeries(); // the device changes it in the background (a few seconds)
    return { ok: true };
  },
  'POST /api/wifi': ({ ssid, password }) => client.sendWifi(ssid, password),
  // Test pattern driven from the remote: mire.html?follow=1, opened on the projector, follows this colour
  // hosts: this machine's LAN addresses, for the URL to open on the projector when the remote runs on localhost.
  // First the one the device reaches it by (same network as the projector), then the others (VPN, Docker...)
  'GET /api/mire': async () => {
    const lan = Object.values(os.networkInterfaces()).flat().filter((a) => a && a.family === 'IPv4' && !a.internal).map((a) => a.address);
    const toBox = client.ip ? await localAddressFor(client.ip) : null;
    return { ...mire, follow: true, port: PORT, hosts: [...new Set([toBox, ...lan].filter((a) => a && a !== '127.0.0.1'))] };
  },
  'POST /api/mire': ({ c }) => { mire = { c: Math.max(0, Math.floor(Number(c)) || 0), at: Date.now() }; return { ...mire, follow: true }; },
};
let mire = { c: 0, at: 0 };

const server = http.createServer(async (req, res) => {
  const url = new URL(req.url, 'http://x');
  const key = `${req.method} ${url.pathname}`;

  const why = refusal({ method: req.method, host: req.headers.host, origin: req.headers.origin }, HOSTS);
  if (why) return sendJson(res, 403, { error: why });

  if (key === 'GET /api/events') {
    res.writeHead(200, { 'Content-Type': 'text/event-stream', 'Cache-Control': 'no-store', Connection: 'keep-alive' });
    res.write(`event: status\ndata: ${JSON.stringify(client.snapshot())}\n\n`);
    sseClients.add(res);
    const hb = setInterval(() => res.write(': hb\n\n'), 20000);
    req.on('close', () => { clearInterval(hb); sseClients.delete(res); });
    return;
  }

  if (key === 'POST /api/update') {
    try { sendJson(res, 200, await installPackage(await readRaw(req))); } catch (e) { sendJson(res, 400, { error: e.message }); }
    return;
  }
  if (req.method === 'GET' && url.pathname.startsWith('/update/')) {
    const f = path.basename(decodeURIComponent(url.pathname));
    fs.readFile(path.join(UPDATE_DIR, f), (err, buf) => {
      const running = client.state.build;
      // Nothing to install: the firmware's own periodic check comes here too, and must not report an error
      if (err && releases && f === 'latest.json' && running) return sendJson(res, 200, { build: running, file: `ambivision_${running}`, sha256: '0'.repeat(64) });
      if (err) return sendJson(res, 404, { error: 'Not found' });
      res.writeHead(200, { 'Content-Type': f.endsWith('.json') ? 'application/json' : 'application/octet-stream',
        'Content-Length': buf.length, 'Cache-Control': 'no-store' });
      const u = client.update;
      if (!u || !/^ambivision_\d+$/.test(f)) return res.end(buf);
      // The binary: sent in chunks so that the remote can show how far the device has got
      u.phase = 'downloading'; u.sent = 0; u.total = buf.length;
      let off = 0, shown = -1;
      const step = () => {
        while (off < buf.length) {
          const n = Math.min(64 * 1024, buf.length - off);
          const more = res.write(buf.subarray(off, off + n));
          off += n; u.sent = off;
          const pct = Math.floor((off * 100) / buf.length);
          if (pct >= shown + 5) { shown = pct; client.emit('status', client.snapshot()); }
          if (!more) return res.once('drain', step);
        }
        res.end();
        u.phase = 'downloaded';
        client.log('info', `The device has downloaded build ${u.build} (${Math.round(buf.length / 1024)} KB)`);
        client.emit('status', client.snapshot());
      };
      res.on('close', () => { if (off < buf.length && u.phase === 'downloading') { u.phase = 'interrupted'; client.emit('status', client.snapshot()); } });
      step();
    });
    return;
  }

  if (key === 'GET /api/camera.jpg') {
    if (!client.image) return sendJson(res, 404, { error: 'No photo yet' });
    res.writeHead(200, { 'Content-Type': 'image/jpeg', 'Cache-Control': 'no-store' });
    res.end(client.image);
    return;
  }

  // Test pattern fetched by the Cast device (pattern.js)
  const mirePng = req.method === 'GET' && /^\/mire\/(\d{1,2})\.png$/.exec(url.pathname);
  if (mirePng) {
    const png = patternPng(Number(mirePng[1]));
    if (!png) return sendJson(res, 404, { error: 'Not found' });
    res.writeHead(200, { 'Content-Type': 'image/png', 'Content-Length': png.length, 'Cache-Control': 'no-store', 'Access-Control-Allow-Origin': '*' });
    res.end(png);
    return;
  }

  if (api[key]) {
    try {
      const body = req.method === 'POST' ? await readBody(req) : {};
      sendJson(res, 200, await api[key](body));
    } catch (e) {
      sendJson(res, e.code === 400 ? 400 : 500, { error: e.message });
    }
    return;
  }

  if (req.method !== 'GET') return sendJson(res, 404, { error: 'Not found' });
  let file = path.normalize(path.join(PUBLIC, decodeURIComponent(url.pathname)));
  if (!file.startsWith(PUBLIC)) return sendJson(res, 403, { error: 'Forbidden' });
  if (url.pathname === '/' || !path.extname(file)) file = path.join(PUBLIC, 'index.html');
  const read = ASSETS
    ? (f, cb) => { const b = ASSETS[path.relative(PUBLIC, f)]; cb(b ? null : new Error('Not found'), b); }
    : fs.readFile;
  read(file, (err, buf) => {
    if (err) return sendJson(res, 404, { error: 'Not found' });
    res.writeHead(200, { 'Content-Type': MIME[path.extname(file)] || 'application/octet-stream', 'Cache-Control': 'no-cache' });
    res.end(buf);
  });
});

const PORT = Number(process.env.PORT || 8080);
const HOST = process.env.HOST || '0.0.0.0';
// PID file for "npm run stop" / "npm run restart" (tools/server-ctl.js), only when run as "node server/index.js"
// (the desktop app imports this file inside Electron: its PID is not a server to stop)
const PID_FILE = path.join(DATA, `server-${PORT}.pid`);
const standalone = process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url);
const dropPid = () => {
  try { if (fs.readFileSync(PID_FILE, 'utf8').trim() === String(process.pid)) fs.unlinkSync(PID_FILE); } catch {}
};
await client.start();
server.on('error', (e) => {
  if (e.code === 'EADDRINUSE') {
    console.error(`\nPort ${PORT} is already in use: another server is running.`);
    console.error('Stop it with "npm run stop", or replace it with "npm run restart".\n');
    process.exit(1);
  }
  throw e;
});
let pattern = null; // on the box: test pattern on a Cast device, as asked by the firmware
async function bye() {
  // closes what is on the Cast device, without holding the exit for a device that does not answer
  await Promise.race([pattern?.stop(), new Promise((r) => setTimeout(r, 3000))]).catch(() => {});
  process.exit(0);
}
server.listen(PORT, HOST, () => {
  if (ON_BOX) {
    pattern = followPattern({
      state: process.env.AMBI_MIRE_STATE || 'http://127.0.0.1:8080/mire/state',
      port: PORT,
      file: path.join(DATA, 'cast.json'),
      device: loadConfig().cast || null,
      save: (cast) => saveConfig({ cast }),
      log: (m) => client.log('info', m),
    });
    const ms = (v, d) => Number(process.env[v]) || d;
    releases.start({ firstMs: ms('AMBI_RELEASE_FIRST_MS', 60000), tickMs: ms('AMBI_RELEASE_TICK_MS', 60000) });
  }
  if (standalone) {
    fs.mkdirSync(DATA, { recursive: true });
    fs.writeFileSync(PID_FILE, `${process.pid}\n`);
    process.on('exit', dropPid);
  }
  console.log(`\nAmbiVision Web ready: http://localhost:${PORT}`);
  console.log('From the phone: http://<this-machine-IP>:' + PORT + '\n');
});

// On the box (runtime/ambi-web_<build>.mjs): when a firmware update brings a newer one, stop; systemd starts the
// newest (ambi-web-start.sh). Not while an update is followed: it may come from here, and its result must show.
const SELF = fileURLToPath(import.meta.url);
const BUILD = Number(/^ambi-web_(\d+)\.mjs$/.exec(path.basename(SELF))?.[1]) || 0;
if (BUILD) {
  setInterval(() => {
    if (client.update) return;
    let newest = BUILD;
    try { for (const f of fs.readdirSync(path.dirname(SELF))) newest = Math.max(newest, Number(/^ambi-web_(\d+)\.mjs$/.exec(f)?.[1]) || 0); } catch { /* */ }
    if (newest > BUILD) { console.log(`Web remote build ${newest} installed: restarting on it`); bye(); }
  }, Number(process.env.AMBI_NEWER_MS) || 30000);
}

for (const sig of ['SIGINT', 'SIGTERM']) process.on(sig, () => { client.stop(); server.close(); bye(); });
