// AmbiVision Pro — mobile bridge (Android / iOS, Capacitor).
// On a phone there is no Node server: this module runs the network client (net-client.js) directly in the
// app, on the native AmbiNet plugin (UDP socket, local interfaces, one-shot TCP), and answers the same
// /api/... calls and event stream as server/index.js, so app.js runs unchanged.
// Loaded before app.js (mobile/prepare.js inserts it in index.html).
import { registerPlugin } from './capacitor-core.js';
import { build, AP_ADDRESS } from './protocol.js';
import { NetClient } from './net-client.js';

const AmbiNet = registerPlugin('AmbiNet');
// What this platform cannot do, read by app.js: no firmware file upload here (the device downloads an
// update over HTTP from the sender, and the phone serves nothing): the button is hidden.
globalThis.ambiCaps = { firmwareUpload: false };

// --- latin-1 <-> base64 (the plugin carries raw bytes as base64) --------------------------------------
const toB64 = (latin1) => btoa(latin1);
const fromB64 = (b64) => atob(b64);

class MobileClient extends NetClient {
  constructor(opts) { super(opts); this.ifaces = []; }
  async start() {
    await AmbiNet.addListener('message', ({ from, data }) => this.onMessage(fromB64(data), from, 'udp'));
    const { port } = await AmbiNet.open();
    this.log('info', `UDP listening on local port ${port}`);
    await this.refreshInterfaces();
    setInterval(() => this.refreshInterfaces(), 15000); // Wi-Fi changes (home <-> device access point)
    this.startTimers();
  }
  async refreshInterfaces() {
    try { this.ifaces = (await AmbiNet.interfaces()).list || []; } catch { this.ifaces = []; }
  }
  interfaces() { return this.ifaces; }
  udpSend(text, host) {
    AmbiNet.send({ host, port: this.port, data: toB64(text) }).catch((e) => {
      // iOS refuses broadcasts without Apple's multicast entitlement: the unicast sweep finds the device anyway
      if (!/255$/.test(host)) this.log('error', `Cannot send to ${host}: ${e.message}`);
    });
  }
  async sendWifi(ssid, password) {
    const { text, sealed } = await this.wifiFrame(ssid, password);
    this.udpSend(text, AP_ADDRESS);
    const how = sealed ? 'Sent encrypted' : 'Sent';
    try {
      await AmbiNet.tcpSend({ host: AP_ADDRESS, port: this.port, data: toB64(text), timeout: 4000 });
      return { ok: true, sealed, msg: how };
    } catch (e) { return { ok: true, sealed, msg: `${how} over UDP (TCP: ${e.message})` }; }
  }
}

// --- State shared with the page ------------------------------------------------------------------
const store = { get: (k) => { try { return localStorage.getItem(k); } catch { return null; } },
  set: (k, v) => { try { localStorage.setItem(k, v); } catch { /* private mode */ } } };
const client = new MobileClient({ ip: store.get('ambi.ip') || null });
client.on('select', (ip) => store.set('ambi.ip', ip));
const logRing = [];
const listeners = { status: new Set(), log: new Set(), image: new Set() };
const emit = (ev, data) => { const m = { data: JSON.stringify(data) }; for (const f of listeners[ev]) f(m); };
client.on('log', (e) => { logRing.push(e); if (logRing.length > 300) logRing.shift(); emit('log', e); });
client.on('status', (s) => emit('status', s));
client.on('image', (i) => emit('image', i));

const err = (msg, code = 400) => Object.assign(new Error(msg), { code });
const api = {
  'GET /api/status': () => client.snapshot(),
  'GET /api/log': () => logRing,
  'POST /api/discover': async () => ({ devices: await client.discover() }),
  'POST /api/select': ({ ip }) => { client.select(String(ip)); return client.snapshot(); }, // UDP only on mobile
  'POST /api/refresh': () => { client.requestSettings(); return { ok: true }; },
  'POST /api/cmd': (body) => client.runCommands(body.batch || [body]),
  'POST /api/raw': async ({ payload }) => {
    const r = await client.sendConfirmed([String(payload).replace(/\\n/g, '\n')]);
    client.scheduleRefresh();
    return r;
  },
  'POST /api/ssh-password': ({ password, current }) => {
    client.send(build.sshPassword(String(password ?? ''), current ? String(current) : undefined));
    client.refreshSeries(); // the device changes it in the background (a few seconds)
    return { ok: true };
  },
  'POST /api/wifi': ({ ssid, password }) => client.sendWifi(ssid, password),
  // The device downloads updates over HTTP from the machine that sends them: not possible from a phone
  'POST /api/update': () => { throw err('Firmware updates are installed from the desktop app or the server (npm start).'); },
  // The pattern shown on the projector cannot reach a phone: it is changed by hand there (follow: false)
  'GET /api/mire': () => ({ c: 0, at: 0 }),
  'POST /api/mire': () => ({ follow: false }),
};

const json = (obj, status = 200) => new Response(JSON.stringify(obj), { status, headers: { 'Content-Type': 'application/json' } });
const realFetch = window.fetch.bind(window);
window.fetch = async (url, opts = {}) => {
  const u = new URL(url, location.href);
  if (!u.pathname.startsWith('/api/')) return realFetch(url, opts);
  if (u.pathname === '/api/camera.jpg') {
    return client.image ? new Response(client.image, { headers: { 'Content-Type': 'image/jpeg' } }) : json({ error: 'No photo yet' }, 404);
  }
  const handler = api[`${opts.method || 'GET'} ${u.pathname}`];
  if (!handler) return json({ error: 'Not found' }, 404);
  try {
    const body = typeof opts.body === 'string' && opts.body ? JSON.parse(opts.body) : {};
    return json(await handler(body));
  } catch (e) { return json({ error: e.message }, e.code === 400 ? 400 : 500); }
};

// Event stream (/api/events) without a server
window.EventSource = class {
  constructor() { this.subs = []; setTimeout(() => emit('status', client.snapshot()), 0); }
  addEventListener(ev, f) { if (listeners[ev]) { listeners[ev].add(f); this.subs.push([ev, f]); } }
  close() { for (const [ev, f] of this.subs) listeners[ev].delete(f); }
};

client.start().catch((e) => client.log('error', `Network: ${e.message}`));
