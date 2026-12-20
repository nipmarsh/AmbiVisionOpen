// Google Cast, the little the test pattern needs: finding the devices with a screen (mDNS) and showing a picture on
// one of them with the Default Media Receiver. Any brand. No dependency: node:dgram, node:tls.
//
// A Cast device listens on TLS (self-signed certificate); each message is a 4-byte length then a protobuf
// CastMessage { 1 version, 2 source, 3 destination, 4 namespace, 5 payload type, 6 JSON text }.
import dgram from 'node:dgram';
import tls from 'node:tls';

const SERVICE = '_googlecast._tcp.local';
const RECEIVER = 'CC1AD845'; // Default Media Receiver, present on every Cast device
const NS = 'urn:x-cast:com.google.cast.';

// --- Discovery --------------------------------------------------------------------------------------
export function mdnsQuery(service = SERVICE) {
  const name = service.split('.').flatMap((l) => [Buffer.from([l.length]), Buffer.from(l)]);
  return Buffer.concat([Buffer.from([0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0]), ...name, Buffer.from([0, 0, 12, 0, 1])]);
}

/** Cast devices with a video output in one mDNS answer: [{ id, name, model, ip, port }]. Malformed: what was read. */
export function parseCast(buf, from) {
  const readName = (at) => {
    const labels = [];
    let next = 0;
    for (let jumps = 0; ;) {
      const n = buf.readUInt8(at);
      if (n >= 0xc0) {
        if (++jumps > 16) throw new RangeError('name loop');
        next ||= at + 2;
        at = buf.readUInt16BE(at) & 0x3fff;
      } else if (!n) return { name: labels.join('.').toLowerCase(), next: next || at + 1 };
      else {
        if (at + 1 + n > buf.length || labels.length > 32) throw new RangeError('bad name');
        labels.push(buf.toString('utf8', at + 1, at + 1 + n));
        at += 1 + n;
      }
    }
  };
  const srv = new Map(), txt = new Map(), addr = new Map();
  try {
    let at = 12;
    for (let i = buf.readUInt16BE(4); i > 0; i--) at = readName(at).next + 4;
    for (let i = buf.readUInt16BE(6) + buf.readUInt16BE(8) + buf.readUInt16BE(10); i > 0; i--) {
      const { name, next } = readName(at);
      const type = buf.readUInt16BE(next), len = buf.readUInt16BE(next + 8), d = next + 10;
      if (d + len > buf.length) throw new RangeError('truncated');
      if (type === 33) srv.set(name, { port: buf.readUInt16BE(d + 4), host: readName(d + 6).name });
      else if (type === 1 && len === 4) addr.set(name, [...buf.subarray(d, d + 4)].join('.'));
      else if (type === 16) {
        const kv = {};
        for (let p = d; p < d + len; p += 1 + buf[p]) {
          const s = buf.toString('utf8', p + 1, Math.min(p + 1 + buf[p], d + len)), e = s.indexOf('=');
          if (e > 0) kv[s.slice(0, e).toLowerCase()] = s.slice(e + 1);
        }
        txt.set(name, kv);
      }
      at = d + len;
    }
  } catch (e) { if (!(e instanceof RangeError)) throw e; }
  const out = [];
  for (const [name, kv] of txt) {
    if (!name.endsWith(`.${SERVICE}`) || !/^[\w-]{1,64}$/.test(kv.id || '')) continue;
    if (kv.ca !== undefined && !(Number(kv.ca) & 1)) continue; // ability bit 0: video output (speakers have none)
    const s = srv.get(name);
    out.push({ id: kv.id, name: (kv.fn || kv.md || 'Cast').slice(0, 60), model: (kv.md || '').slice(0, 40), ip: addr.get(s?.host) || from, port: s?.port || 8009 });
  }
  return out;
}

/** Searches for `ms`; ends early once the device `wanted` (identifier) has answered. */
export function findCast({ ms = 3000, wanted = null } = {}) {
  return new Promise((resolve, reject) => {
    const found = new Map(), timers = [];
    const s = dgram.createSocket('udp4');
    const end = (err) => {
      timers.forEach(clearTimeout);
      s.removeAllListeners('message');
      try { s.close(); } catch { /* never opened */ }
      if (err && !found.size) reject(err); else resolve([...found.values()]);
    };
    s.on('error', end);
    s.on('message', (m, r) => {
      for (const d of parseCast(m, r.address)) found.set(d.id, d);
      if (wanted && found.has(wanted)) end();
    });
    s.bind(0, () => {
      const q = mdnsQuery();
      for (const t of [0, 600, 1500]) timers.push(setTimeout(() => s.send(q, 5353, '224.0.0.251', (e) => { if (e) end(e); }), t));
      timers.push(setTimeout(end, ms));
    });
  });
}

// --- Messages ---------------------------------------------------------------------------------------
const varint = (n) => { const b = []; do { b.push((n & 127) | (n > 127 ? 128 : 0)); n >>>= 7; } while (n); return Buffer.from(b); };
const field = (n, text) => { const b = Buffer.from(text); return Buffer.concat([Buffer.from([(n << 3) | 2]), varint(b.length), b]); };

export function encode(dst, ns, msg, src = 'sender-0') {
  const m = Buffer.concat([Buffer.from([8, 0]), field(2, src), field(3, dst), field(4, NS + ns), Buffer.from([0x28, 0]), field(6, JSON.stringify(msg))]);
  const len = Buffer.alloc(4);
  len.writeUInt32BE(m.length);
  return Buffer.concat([len, m]);
}

/** One CastMessage (without its length): { src, dst, ns, msg }. */
export function decode(buf) {
  const f = {};
  let at = 0;
  const num = () => { let r = 0, k = 1, c; do { c = buf.readUInt8(at++); r += (c & 127) * k; k *= 128; } while (c & 128); return r; };
  while (at < buf.length) {
    const tag = num();
    if ((tag & 7) === 2) { const n = num(); f[tag >> 3] = buf.toString('utf8', at, at + n); at += n; } else if ((tag & 7) === 0) num(); else throw new RangeError('bad message');
  }
  let msg = {};
  try { msg = JSON.parse(f[6] || '{}') || {}; } catch { /* binary payload: not for us */ }
  return { src: f[2], dst: f[3], ns: (f[4] || '').replace(NS, ''), msg };
}

/** Calls onMessage for each message of the stream of `socket`. */
export function readMessages(socket, onMessage) {
  let buf = Buffer.alloc(0);
  socket.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    while (buf.length >= 4) {
      const n = buf.readUInt32BE(0);
      if (n > 1 << 20) { socket.destroy(new Error('Cast: message too long')); return; }
      if (buf.length < 4 + n) return;
      const m = buf.subarray(4, 4 + n);
      buf = buf.subarray(4 + n);
      try { onMessage(decode(m)); } catch (e) { socket.destroy(e); return; }
    }
  });
}

// --- A picture on a device --------------------------------------------------------------------------
const fail = (code, message) => Object.assign(new Error(message), { code });

export class CastPicture {
  /** onLost(code): 'taken' (the device went to something else) or 'lost' (connection). Never after close(). */
  constructor({ ip, port }, onLost = () => {}) {
    Object.assign(this, { ip, port, onLost, id: 0, waiting: new Map(), app: null, socket: null, done: false });
  }

  /** Our address as the device sees it: where it can fetch the picture. */
  get localAddress() { return this.socket?.localAddress; }

  connect(ms = 5000) {
    return new Promise((resolve, reject) => {
      // Cast devices have self-signed certificates: nothing to check them against. Only a colour goes through.
      const s = tls.connect({ host: this.ip, port: this.port, rejectUnauthorized: false });
      this.socket = s;
      const timer = setTimeout(() => s.destroy(fail('connect', 'no answer')), ms);
      let last = Date.now();
      s.once('secureConnect', () => {
        clearTimeout(timer);
        this.send('receiver-0', 'tp.connection', { type: 'CONNECT' });
        this.beat = setInterval(() => {
          if (Date.now() - last > 16000) s.destroy(fail('lost', 'silent')); else this.send('receiver-0', 'tp.heartbeat', { type: 'PING' });
        }, 5000);
        resolve();
      });
      readMessages(s, (m) => { last = Date.now(); this.receive(m); });
      s.on('error', () => { /* 'close' follows */ });
      s.on('close', () => {
        clearTimeout(timer);
        clearInterval(this.beat);
        const e = fail('connect', 'connection closed');
        reject(e);
        for (const w of this.waiting.values()) w.reject(e);
        this.waiting.clear();
        this.lost('lost');
      });
    });
  }

  lost(code) {
    if (this.done || !this.app) return;
    if (code === 'taken') this.app = null;
    this.done = true;
    this.onLost(code);
  }

  send(dst, ns, msg) { if (this.socket && !this.socket.destroyed) this.socket.write(encode(dst, ns, msg)); }

  /** Sends a request; accept(msg) returns the result, undefined to wait for more, or throws. */
  ask(dst, ns, msg, ms, accept) {
    return new Promise((resolve, reject) => {
      const requestId = ++this.id;
      const end = (f) => (v) => { clearTimeout(timer); this.waiting.delete(requestId); f(v); };
      const timer = setTimeout(() => w.reject(fail('timeout', `no answer to ${msg.type}`)), ms);
      const w = { accept, resolve: end(resolve), reject: end(reject) };
      this.waiting.set(requestId, w);
      if (!this.socket || this.socket.destroyed) { w.reject(fail('connect', 'not connected')); return; }
      this.send(dst, ns, { ...msg, requestId });
    });
  }

  receive({ src, ns, msg }) {
    if (msg.type === 'PING') { this.send(src, 'tp.heartbeat', { type: 'PONG' }); return; }
    for (const [requestId, w] of this.waiting) {
      try {
        const r = w.accept(msg, msg.requestId === requestId);
        if (r !== undefined) w.resolve(r);
      } catch (e) { w.reject(e); }
    }
    if (!this.app) return;
    const gone = ns === 'tp.connection' ? msg.type === 'CLOSE' && src === this.app.transportId
      : msg.type === 'RECEIVER_STATUS' && !(msg.status?.applications || []).some((a) => a.sessionId === this.app.sessionId);
    if (gone) this.lost('taken');
  }

  /** Starts the receiver: whatever the device was showing stops. */
  async launch(ms = 20000) {
    let ours = false; // statuses sent before the answer to our request still show the previous application
    const app = await this.ask('receiver-0', 'receiver', { type: 'LAUNCH', appId: RECEIVER }, ms, (m, mine) => {
      if (mine && m.type !== 'RECEIVER_STATUS' && m.type !== 'LAUNCH_STATUS') throw fail('refused', m.reason || m.type);
      ours ||= mine;
      return ours && m.type === 'RECEIVER_STATUS' ? m.status?.applications?.find((a) => a.appId === RECEIVER && a.transportId) : undefined;
    });
    this.app = { sessionId: app.sessionId, transportId: app.transportId };
    this.send(app.transportId, 'tp.connection', { type: 'CONNECT' });
  }

  /** Shows a PNG and resolves once the device has loaded it. */
  async show(url, ms = 12000) {
    if (!this.app) throw fail('taken', 'no receiver');
    const media = { contentId: url, contentType: 'image/png', streamType: 'NONE' };
    await this.ask(this.app.transportId, 'media', { type: 'LOAD', autoplay: true, media }, ms, (m, mine) => {
      if (!mine) return undefined;
      if (m.type !== 'MEDIA_STATUS') throw fail('refused', m.reason || m.type);
      return true;
    });
  }

  /** Closes the receiver if it is still ours, through a new connection when ours is gone. */
  async close() {
    const app = this.app;
    this.done = true;
    this.app = null;
    try {
      if (!app) return;
      if (this.socket.destroyed) await this.connect();
      await this.ask('receiver-0', 'receiver', { type: 'STOP', sessionId: app.sessionId }, 3000, (m, mine) => mine || undefined);
    } catch { /* device gone: nothing left to close */ } finally { this.socket?.destroy(); }
  }
}
