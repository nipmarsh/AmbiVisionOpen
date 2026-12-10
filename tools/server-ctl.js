// npm run stop | npm run restart: stops the bridge server started with "npm start" (same PORT), then for restart
// starts it again in this terminal. The server writes its PID to data/server-<PORT>.pid; a server started before
// that file existed is found by the port it listens on (lsof, macOS / Linux). Only a "node server/index.js" process
// is stopped, never another program on the port.
import fs from 'node:fs';
import path from 'node:path';
import { execFileSync, spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const DATA = process.env.AMBI_DATA || path.join(ROOT, 'data');
const PORT = Number(process.env.PORT || 8080);
const PID_FILE = path.join(DATA, `server-${PORT}.pid`);
const action = process.argv[2];

const alive = (pid) => { try { process.kill(pid, 0); return true; } catch (e) { return e.code === 'EPERM'; } };
const command = (pid) => {
  try { return execFileSync('ps', ['-o', 'command=', '-p', String(pid)], { encoding: 'utf8' }).trim(); } catch { return null; }
};
// null when ps is missing (Windows): the PID file alone is trusted
const isServer = (pid) => { const c = command(pid); return c == null ? process.platform === 'win32' : /server[\\/]index\.js/.test(c); };

function findPids() {
  const pids = new Set();
  try {
    const pid = Number(fs.readFileSync(PID_FILE, 'utf8').trim());
    if (pid > 0 && alive(pid) && isServer(pid)) pids.add(pid);
  } catch {}
  try {
    const out = execFileSync('lsof', ['-ti', `tcp:${PORT}`, '-sTCP:LISTEN'], { encoding: 'utf8' });
    for (const s of out.split(/\s+/)) { const pid = Number(s); if (pid > 0 && isServer(pid)) pids.add(pid); }
  } catch {} // no lsof, or nothing listening
  return [...pids];
}

async function stop() {
  const pids = findPids();
  if (!pids.length) { console.log(`No AmbiVision server running on port ${PORT}.`); return true; }
  for (const pid of pids) { try { process.kill(pid, 'SIGTERM'); } catch {} }
  for (let i = 0; i < 50 && pids.some(alive); i++) await new Promise((r) => setTimeout(r, 100));
  const left = pids.filter(alive);
  if (left.length) { console.error(`The server (PID ${left.join(', ')}) did not stop within 5 s.`); return false; }
  try { fs.unlinkSync(PID_FILE); } catch {}
  console.log(`Server on port ${PORT} stopped (PID ${pids.join(', ')}).`);
  return true;
}

if (action === 'stop') process.exit((await stop()) ? 0 : 1);
else if (action === 'restart') {
  if (!(await stop())) process.exit(1);
  const child = spawn(process.execPath, [path.join(ROOT, 'server', 'index.js')], { stdio: 'inherit', cwd: ROOT });
  for (const sig of ['SIGINT', 'SIGTERM']) process.on(sig, () => child.kill(sig));
  child.on('exit', (code) => process.exit(code ?? 0));
} else {
  console.error('Usage: node tools/server-ctl.js stop|restart');
  process.exit(2);
}
