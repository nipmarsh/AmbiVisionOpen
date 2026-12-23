// The server on the box itself (AMBI_ON_BOX=1, http://ambivision.local) and the filter against other web sites.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { once } from 'node:events';
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:net';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { refusal } from '../server/guard.js';
import { NetClient } from '../public/net-client.js';

test('guard: local names and addresses are served, public names are not (DNS rebinding)', () => {
  for (const host of ['192.168.1.20', '192.168.1.20:8080', '10.42.0.1', '[fe80::1]:80', '[::1]', 'localhost:8080', 'nas', 'nas:8080',
    'ambivision.local', 'AmbiVision.local.', 'ambivision2.local', 'nas.lan:8080', 'pc.home', 'x.internal', 'pc.home.arpa', undefined]) {
    assert.equal(refusal({ method: 'GET', host }), null, String(host));
  }
  for (const host of ['evil.example', 'evil.example:80', 'local.evil.com', '192.168.1.20.nip.io', 'ambivision.local.evil.com']) {
    assert.match(refusal({ method: 'GET', host }) || '', /host/i, host);
  }
  assert.equal(refusal({ method: 'GET', host: 'ambi.example.com:8443' }, ['ambi.example.com']), null);
});

test('guard: a page of another site cannot send commands', () => {
  const host = 'ambivision.local';
  assert.equal(refusal({ method: 'POST', host, origin: 'http://ambivision.local' }), null);
  assert.equal(refusal({ method: 'POST', host: 'localhost:8080', origin: 'http://localhost:8080' }), null);
  assert.equal(refusal({ method: 'POST', host }), null); // curl, scripts: no Origin
  for (const origin of ['https://evil.example', 'null', 'http://ambivision.local:8080', 'garbage']) {
    assert.match(refusal({ method: 'POST', host, origin }) || '', /origin/i, origin);
  }
});

class Fake extends NetClient {
  constructor(o) { super(o); this.out = []; }
  udpSend(text, host) { this.out.push({ text, host }); }
  interfaces() { return [{ address: '192.168.1.20', netmask: '255.255.255.0' }]; }
}

test('NetClient fixed: stays on its device, even when it restarts next to another one', () => {
  const c = new Fake({ ip: '127.0.0.1', fixed: true });
  c.keepAlive(); // offline
  c.sendDiscoveryPings();
  assert.deepEqual([...new Set(c.out.map((o) => o.host))], ['127.0.0.1']);
  c.onMessage('AmbiVision(Other)', '192.168.1.50', 'udp');
  c.autoSelect();
  c.select('192.168.1.50');
  clearTimeout(c.refreshTimer);
  assert.equal(c.ip, '127.0.0.1');
  assert.equal(c.snapshot().onBox, true);
  assert.equal(c.snapshot().address, '192.168.1.20');
});

test('NetClient fixed: Wi-Fi credentials go to the device itself, not to the access point address', async () => {
  const c = new Fake({ ip: '127.0.0.1', fixed: true });
  c.wifiFrame = async () => ({ text: 'x', sealed: true });
  await c.sendWifi('net', 'pw');
  assert.equal(c.out[0].host, '127.0.0.1');
  assert.equal(new Fake({}).wifiTarget, '10.42.0.1');
});

const root = fileURLToPath(new URL('..', import.meta.url));
const hasEsbuild = existsSync(path.join(root, 'integrations/matter/node_modules/esbuild'));
test('one-file build: serves the remote by itself, then stops when a newer build arrives', { skip: !hasEsbuild && 'esbuild not installed (integrations/matter)' }, async () => {
  const dir = mkdtempSync(path.join(tmpdir(), 'ambi-web-'));
  const file = path.join(dir, 'ambi-web_5.mjs');
  execFileSync(process.execPath, [path.join(root, 'tools/build-web.mjs'), file]);
  const port = await new Promise((resolve) => { const s = createServer().listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => resolve(p)); }); });
  const child = spawn(process.execPath, [file], {
    cwd: dir, env: { ...process.env, PORT: port, HOST: '127.0.0.1', AMBI_ON_BOX: '1', AMBI_DATA: path.join(dir, 'data'), AMBI_NEWER_MS: '100', AMBI_MIRE_STATE: 'http://127.0.0.1:1/' },
  });
  const exited = once(child, 'exit');
  try {
    let out = '';
    await new Promise((resolve, reject) => {
      child.stdout.on('data', (d) => { out += d; if (out.includes('ready')) resolve(); });
      child.stderr.on('data', (d) => { out += d; });
      child.on('exit', () => reject(new Error(out)));
    });
    const base = `http://127.0.0.1:${port}`;
    for (const f of ['index.html', 'app.js', 'protocol.js']) {
      const r = await fetch(`${base}/${f}`);
      assert.equal(r.status, 200, f);
      assert.equal(await r.text(), readFileSync(path.join(root, 'public', f), 'utf8'), f);
    }
    assert.match(await (await fetch(`${base}/`)).text(), /<html/);
    assert.equal((await fetch(`${base}/nothing.js`)).status, 404);
    const s = await (await fetch(`${base}/api/status`)).json();
    assert.equal(s.onBox, true);
    assert.equal(s.ip, '127.0.0.1');
    // test pattern for a Cast device, and the report the firmware reads
    const png = await fetch(`${base}/mire/10.png?3`);
    assert.equal(png.headers.get('content-type'), 'image/png');
    assert.equal(Buffer.from(await png.arrayBuffer()).toString('latin1', 1, 4), 'PNG');
    assert.equal((await fetch(`${base}/mire/12.png`)).status, 404);
    assert.equal(JSON.parse(readFileSync(path.join(dir, 'data', 'cast.json'), 'utf8')).state, 'idle');
    const evil = await fetch(`${base}/api/refresh`, { method: 'POST', body: '{}', headers: { Origin: 'https://evil.example' } });
    assert.equal(evil.status, 403);
    writeFileSync(path.join(dir, 'ambi-web_10.mjs'), '');
    assert.equal((await exited)[0], 0);
  } finally {
    child.kill();
    rmSync(dir, { recursive: true, force: true });
  }
});

test('standalone demo: the fake device carries nothing of Node.js', () => {
  execFileSync(process.execPath, [path.join(root, 'tools/build-demo.mjs')]);
  assert.doesNotMatch(readFileSync(path.join(root, 'dist-demo/shim.js'), 'utf8'), /process\.|require\(|from 'node:/);
});
