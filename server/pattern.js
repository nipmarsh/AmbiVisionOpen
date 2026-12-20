// Test pattern shown on a Cast device, on the box only. The remotes ask the firmware (MIRE=, MIRE_WANT=, CAST_DEVICE=,
// CAST_SCAN=); this reads the request from it (http://127.0.0.1:8080/mire/state), casts, and leaves the result in
// cast.json, which the firmware adds to its state (CAST=, CAST_FOUND=). So every remote has it, the phone app included.
import fs from 'node:fs';
import path from 'node:path';
import { deflateSync, crc32 as nodeCrc } from 'node:zlib';
import { CastPicture, findCast } from './cast.js';

// Numbered like public/mire.html (test/cast.test.js checks that both lists match)
export const COLOURS = ['#ffffff', '#000000', '#ff0000', '#00ff00', '#0000ff', '#808080', '#4d4d4d', '#e6e6e6', '#cccccc', '#b3b3b3', '#ff8000', '#e0a080'];

function crc32(b) { // zlib.crc32 only came with Node 20.15
  if (nodeCrc) return nodeCrc(b);
  let c = ~0;
  for (const x of b) { c ^= x; for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (c & 1 ? 0xedb88320 : 0); }
  return ~c >>> 0;
}
/** Plain full-screen picture of colour n (PNG), or null. */
export function patternPng(n, w = 1920, h = 1080) {
  if (!COLOURS[n]) return null;
  const chunk = (type, data) => {
    const b = Buffer.concat([Buffer.from(type), data]), len = Buffer.alloc(4), crc = Buffer.alloc(4);
    len.writeUInt32BE(data.length);
    crc.writeUInt32BE(crc32(b));
    return Buffer.concat([len, b, crc]);
  };
  const head = Buffer.alloc(13);
  head.writeUInt32BE(w, 0);
  head.writeUInt32BE(h, 4);
  head.set([8, 3], 8); // one palette entry, 8 bits per pixel: every pixel and filter byte is 0
  return Buffer.concat([Buffer.from('\x89PNG\r\n\x1a\n', 'latin1'), chunk('IHDR', head), chunk('PLTE', Buffer.from(COLOURS[n].slice(1), 'hex')),
    chunk('IDAT', deflateSync(Buffer.alloc((w + 1) * h))), chunk('IEND', Buffer.alloc(0))]);
}

/**
 * Follows the firmware's request.
 * @param {object} o
 * @param {string} o.state    URL of the firmware's /mire/state
 * @param {number} o.port     port this server serves /mire/<n>.png on
 * @param {string} o.file     cast.json
 * @param {{id: string, name: string}|null} o.device  device chosen earlier
 * @param {(d: object|null) => void} o.save  keeps the chosen device
 */
export function followPattern({ state: url, port, file, device = null, save = () => {}, log = () => {}, find = findCast, every = 1000 }) {
  const st = { pid: process.pid, id: device?.id || '', name: device?.name || '', state: 'idle', request: 0, shown: 0, error: '', scanning: false, found: [] };
  let cast = null, given = 0, seen = Date.now(), timer = null, stopped = false, written = '';
  const write = (patch) => {
    Object.assign(st, patch);
    const text = JSON.stringify(st);
    if (text === written) return;
    written = text;
    try {
      fs.mkdirSync(path.dirname(file), { recursive: true });
      fs.writeFileSync(`${file}.tmp`, text);
      fs.renameSync(`${file}.tmp`, file); // the firmware never reads half a file
    } catch (e) { log(`cast.json: ${e.message}`); }
  };
  const close = async () => { const c = cast; cast = null; await c?.close(); };

  async function scan() {
    write({ scanning: true, found: [] });
    let found = [];
    try { found = await find({ ms: 3000 }); } catch (e) { log(`Cast search: ${e.message}`); }
    found.sort((a, b) => a.name.localeCompare(b.name));
    write({ scanning: false, found: found.slice(0, 12).map(({ id, name, model }) => ({ id, name, model })) });
  }

  async function show(m) {
    write({ state: 'starting', request: m.want, error: '' });
    try {
      if (!cast) {
        const d = (await find({ ms: 4000, wanted: st.id })).find((x) => x.id === st.id);
        if (!d) throw Object.assign(new Error('not found'), { code: 'notfound' });
        const c = new CastPicture(d, (code) => {
          if (cast !== c) return;
          given = request; // not again before the next request: someone else is using the device
          if (code === 'taken') cast = null; // otherwise kept: close() reconnects to stop what we started
          write({ state: code === 'taken' ? 'taken' : 'failed', shown: 0, error: code });
        });
        cast = c;
        await c.connect();
        await c.launch();
      }
      await cast.show(`http://${cast.localAddress.replace(/^::ffff:/, '')}:${port}/mire/${m.c}.png?${m.at}`);
      if (given !== m.want) write({ state: 'shown', shown: m.at });
    } catch (e) {
      log(`Cast to ${st.name}: ${e.message}`);
      if (given !== m.want) write({ state: 'failed', shown: 0, error: e.code || 'refused' });
      given = m.want;
      await close();
    }
  }

  let request = 0;
  async function tick() {
    let m = null;
    try {
      m = await (await fetch(url, { signal: AbortSignal.timeout(2000) })).json();
      seen = Date.now();
    } catch { if (Date.now() - seen < 10000) return; } // firmware restarting: short absences do not close the pattern
    request = m?.want || 0;
    if (m && m.device !== undefined && m.device !== st.id) {
      await close();
      given = 0;
      const d = m.device ? { id: m.device, name: st.found.find((x) => x.id === m.device)?.name || 'Cast' } : null;
      write({ id: d?.id || '', name: d?.name || '', state: 'idle', request: 0, shown: 0, error: '' });
      save(d);
    }
    if (m?.scan) await scan();
    if (!request || !st.id) {
      if (cast) await close();
      given = 0;
      write({ state: 'idle', request: 0, shown: 0, error: '' });
      return;
    }
    if (given && given !== request) { await close(); given = 0; } // a new request: start again from nothing
    if (given !== request && (!cast || st.shown !== m.at)) await show(m);
  }
  const loop = async () => {
    try { await tick(); } catch (e) { log(`Test pattern: ${e.message}`); }
    if (!stopped) timer = setTimeout(loop, request ? every / 2 : every);
  };
  write({});
  loop();
  return {
    status: () => ({ ...st }),
    async stop() { stopped = true; clearTimeout(timer); await close(); },
  };
}
