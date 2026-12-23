// Updates from GitHub, end to end (tools/smoke-github.sh): starts a fake GitHub, the firmware and the web remote.
//   idle:   nothing is installed while the LEDs are in use (mood light), everything is once they are off
//   badsig: a file with a wrong signature is refused, and not tried again
import { execFileSync, spawn } from 'node:child_process';
import { createHash, createSign, generateKeyPairSync } from 'node:crypto';
import { existsSync, mkdirSync, openSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { setTimeout as sleep } from 'node:timers/promises';

const [scenario, rt] = process.argv.slice(2);
const N = 99999, name = `ambivision-36L-${N}.ambi`;
const { publicKey, privateKey } = generateKeyPairSync('rsa', { modulusLength: 2048 });
writeFileSync(`${rt}/update_pub.pem`, publicKey.export({ type: 'spki', format: 'pem' }));
const dir = `/tmp/release-${scenario}`;
mkdirSync(dir, { recursive: true });
const parts = [`ambivision_${N}`, `ambi-matter_${N}.mjs`, `ambi-web_${N}.mjs`];
const entry = (file) => ({ file, sha256: createHash('sha256').update(readFileSync(`${dir}/${file}`)).digest('hex') });
for (const f of parts) {
  const body = Buffer.from(`fake ${f}\n`.repeat(2000));
  writeFileSync(`${dir}/${f}`, body);
  writeFileSync(`${dir}/${f}.sig`, createSign('sha256').update(scenario === 'badsig' ? 'something else' : body).sign(privateKey));
}
writeFileSync(`${dir}/latest.json`, JSON.stringify({ build: N, version: '9.9.9', ...entry(parts[0]), matter: entry(parts[1]), web: entry(parts[2]) }));
execFileSync('tar', ['--format', 'ustar', '-cf', `${dir}/${name}`, '-C', dir, 'latest.json', ...parts.flatMap((f) => [f, `${f}.sig`])]);
const ambi = readFileSync(`${dir}/${name}`);
let downloads = 0;
const github = createServer((req, res) => {
  if (req.url === '/latest') {
    return res.end(JSON.stringify({ tag_name: 'v9.9.9', assets: [{ name, size: ambi.length, browser_download_url: 'http://127.0.0.1:8099/file' }] }));
  }
  if (req.url.startsWith('/none')) { res.writeHead(404); return res.end(); }
  if (req.url === '/file') { res.writeHead(302, { Location: '/elsewhere' }); return res.end(); } // as GitHub does
  downloads++;
  res.end(ambi);
}).listen(8099, '127.0.0.1');

const run = (cmd, args, env, log) => { const fd = openSync(log, 'w'); return spawn(cmd, args, { env: { ...process.env, ...env }, stdio: ['ignore', fd, fd] }); };
const fw = run('/r/firmware/build/ambivision', [], { AMBI_SETTINGS: '/tmp/settings', AMBI_LOG: '/tmp/ambi.log', AMBI_RUNTIME: rt, AMBI_WEB_DIR: '/tmp/web', AMBI_MAGICLINK_DEV: '/dev/null-magiclink' }, '/tmp/fw.out');
const web = run('node', ['/t/ambi-web_1.mjs'], { AMBI_ON_BOX: '1', PORT: '80', AMBI_DATA: '/tmp/web', AMBI_RELEASE_API: 'http://127.0.0.1:8099/latest', AMBI_RELEASE_FIRST_MS: '2000', AMBI_RELEASE_TICK_MS: '2000' }, '/tmp/web.log');

const api = async (path, body) => (await fetch(`http://127.0.0.1${path}`, body && { method: 'POST', body: JSON.stringify(body) })).json();
const until = async (what, ok, s = 90) => {
  for (const end = Date.now() + s * 1000; Date.now() < end; await sleep(300)) { try { if (await ok()) return; } catch { /* not yet */ } }
  throw new Error(`timeout: ${what}`);
};
const installed = () => readdirSync(rt).filter((f) => parts.includes(f)).length;
const check = (ok, what) => { if (!ok) throw new Error(what); };
let code = 0;
try {
  await until('the remote sees the firmware', async () => (await api('/api/status')).state.build > 0);
  // The firmware's own check: an error left by it must not be taken for the result of the next installation...
  const state = async () => (await api('/api/status')).state.updateState || '';
  if (scenario === 'idle') {
    await api('/api/cmd', { batch: [{ name: 'updateUrl', args: ['http://127.0.0.1:8099/none'] }, { name: 'updateFirmware' }] });
    await until('an earlier error', async () => { await api('/api/refresh', {}); return /^error/.test(await state()); });
  } else { // ...and with nothing to install, the remote answers it "up to date"
    await api('/api/cmd', { batch: [{ name: 'updateUrl', args: ['http://127.0.0.1/update'] }, { name: 'updateFirmware' }] });
    await until('up to date', async () => { await api('/api/refresh', {}); return /^up to date/.test(await state()); });
  }
  await api('/api/cmd', { batch: [{ name: 'firmwareAutoUpdate', args: [true] }, { name: 'setMode', args: [2] }] });
  await until('the new version is shown', async () => (await api('/api/status')).release?.build === N);
  await sleep(10000);
  check(downloads === 0 && installed() === 0, 'installed while the LEDs are in use');
  await api('/api/cmd', { name: 'setMode', args: [4] });
  if (scenario === 'idle') await until('the installation', () => installed() === 3);
  else {
    await until('the refusal', async () => (await api('/api/status')).release?.phase === 'failed');
    await sleep(10000);
    check(installed() === 0 && downloads === 1, 'a refused file was installed or tried again');
    check(!existsSync('/tmp/web/update'), 'the refused files were left');
    check(JSON.parse(readFileSync('/tmp/web/config.json')).failedBuild === N, 'the failure is not remembered');
  }
  console.log(`OK   ${scenario}`);
} catch (e) { console.log(`FAIL ${scenario}: ${e.message}`); code = 1; }
fw.kill('SIGKILL'); web.kill('SIGKILL'); github.close();
process.exit(code);
