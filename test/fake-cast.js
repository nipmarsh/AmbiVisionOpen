// Fake Google Cast device for the tests (cast.test.js) and tools/smoke-cast.sh.
import tls from 'node:tls';
import { encode, readMessages } from '../server/cast.js';

/** Fake Cast device: one application at a time, like the real ones; `log` holds the requests received. */
export async function fakeDevice(cert, { refuse = false, load = () => true, port = 0, host = '127.0.0.1' } = {}) {
  const dev = { log: [], app: { appId: 'YouTube', sessionId: 'yt', transportId: 'web-1' }, sockets: new Set(), pongs: 0, n: 0 };
  const status = (requestId = 0) => ({ type: 'RECEIVER_STATUS', requestId, status: { applications: dev.app ? [dev.app] : [] } });
  dev.broadcast = () => dev.sockets.forEach((s) => s.write(encode('*', 'receiver', status(), 'receiver-0')));
  const server = tls.createServer(cert, (s) => {
    dev.sockets.add(s);
    s.on('close', () => dev.sockets.delete(s));
    s.on('error', () => {});
    readMessages(s, async ({ dst, ns, msg }) => {
      const answer = (m) => s.write(encode('sender-0', ns, { ...m, requestId: msg.requestId }, dst));
      if (msg.type === 'PONG') { dev.pongs++; return; }
      if (msg.type === 'PING') { answer({ type: 'PONG' }); return; }
      dev.log.push(msg);
      if (msg.type === 'LAUNCH') {
        if (refuse) { answer({ type: 'LAUNCH_ERROR', reason: 'NOT_ALLOWED' }); return; }
        dev.broadcast(); // still the previous application
        dev.n++;
        dev.app = { appId: msg.appId, sessionId: `s${dev.n}`, transportId: `t${dev.n}` };
        answer(status());
      } else if (msg.type === 'LOAD') {
        if (dst !== dev.app?.transportId) return;
        answer(await load(msg.media.contentId) ? { type: 'MEDIA_STATUS', status: [{}] } : { type: 'LOAD_FAILED' });
      } else if (msg.type === 'STOP') {
        if (msg.sessionId === dev.app?.sessionId) dev.app = null;
        answer(status());
        dev.broadcast();
      }
    });
  });
  await new Promise((r) => server.listen(port, host, r));
  dev.at = { ip: '127.0.0.1', port: server.address().port };
  dev.types = () => dev.log.map((m) => m.type).filter((x) => x !== 'CONNECT');
  dev.stop = () => { dev.sockets.forEach((s) => s.destroy()); server.close(); };
  return dev;
}

const label = (s) => Buffer.concat([...s.split('.').map((l) => Buffer.concat([Buffer.from([Buffer.byteLength(l)]), Buffer.from(l)])), Buffer.from([0])]);
const rec = (name, type, data) => { const h = Buffer.alloc(10); h.writeUInt16BE(type, 0); h.writeUInt16BE(1, 2); h.writeUInt16BE(data.length, 8); return Buffer.concat([label(name), h, data]); };
/** mDNS answer of a device whose TXT record holds kv. */
export function mdnsAnswer(kv, { port = 8009, ip = [192, 168, 1, 9] } = {}) {
  const inst = 'Dev-1._googlecast._tcp.local', host = 'dev-1.local';
  const srv = Buffer.alloc(6); srv.writeUInt16BE(port, 4);
  const txt = Buffer.concat(Object.entries(kv).map(([k, v]) => { const b = Buffer.from(`${k}=${v}`); return Buffer.concat([Buffer.from([b.length]), b]); }));
  return Buffer.concat([Buffer.from([0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 3]),
    rec('_googlecast._tcp.local', 12, label(inst)), rec(inst, 33, Buffer.concat([srv, label(host)])), rec(inst, 16, txt), rec(host, 1, Buffer.from(ip))]);
}
