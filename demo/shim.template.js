// Standalone demo: simulates both the bridge server AND the AmbiVision box in the browser.
// Template: `npm run build:demo` replaces the MOCK_CORE marker with the core of tools/mock-device.js
// (same logic as the Node mock box) and outputs dist-demo/ (a page that can be published as is).
import { PREFIX, PING, CMD, MODE, frame, parsePayload, mergeState, build } from './protocol.js';
const TRUE_CORNERS = 'A{104} Z{362} B{118} Y{96} C{522} X{84} D{540} V{350}';
/*@@MOCK_CORE@@*/
const st = { ip: '192.168.1.42', transport: 'udp', online: true, lastSeen: Date.now(),
  devices: [{ ip: '192.168.1.42', name: NAME, lastSeen: Date.now() }], state: { deviceName: NAME }, stateVersion: 0 };
const logs = []; const listeners = { status: [], log: [], image: [] };
const emit = (ev, data) => listeners[ev].forEach((f) => f({ data: JSON.stringify(data) }));
const log = (level, msg) => { const e = { t: Date.now(), level, msg }; logs.push(e); emit('log', e); };
// --- Simulated camera: draws the scene from the mock box state ------------------------------------
const QUAD = [[118, 96], [522, 84], [540, 350], [104, 362]];
let screenContent = 'white';
document.addEventListener('ambi-screen', (e) => { screenContent = e.detail; });
let cameraBlob = null; // box's IN-MEMORY image (returned by "9")
const nums = (line) => (line.match(/\{\d+\}/g) || []).map((t) => Number(t.slice(1, -1)));
// Like the real box: "4UPDATE_CAMERA_VIEW" takes a photo in the
// background, only in capture mode; "9" returns the in-memory image.
async function capture() {
  const W = 640; const H = 480;
  const c = document.createElement('canvas'); c.width = W; c.height = H;
  const x = c.getContext('2d');
  const grd = x.createLinearGradient(0, 0, W, 0); grd.addColorStop(0, '#24221f'); grd.addColorStop(1, '#3a3632');
  x.fillStyle = grd; x.fillRect(0, 0, W, H);
  x.fillStyle = '#37302a'; x.fillRect(0, 400, W, 80);
  // LEDs: requested colour × scale × bluish strip tint + wall
  const mode = s.modes[0];
  const mood = nums(s.lines.MOOD_COLORS); const scale = nums(s.lines.SCALE);
  let led = [0, 0, 0];
  if (mode === 2) led = mood;
  else if (mode === 1 && screenContent === 'white') led = [255, 255, 255];
  // forced light (like the real box): black screen + eye strain ≥ 250 + brightness ≥ ~72 %
  else if (mode === 1 && screenContent === 'black'
    && Math.max(...Object.entries(s.lines).filter(([k]) => /EYESTRAIN_DEADZONE/.test(k)).map(([, v]) => nums(v)[0] ?? 0), 0) >= 250
    && (nums(s.lines.OVERALL_BRIGHTNESS || '{100}')[0] ?? 100) >= 72) led = [255, 255, 255];
  const tint = [0.85, 1.0, 1.3];
  const overall = (nums(s.lines.OVERALL_BRIGHTNESS || '{100}')[0] ?? 100) / 100;
  // tint drifts with brightness (green and blue drop faster, as measured); GAMMAS corrects it
  const gam = nums(s.lines.GAMMAS || 'GAMMAS= r{100} g{100} b{100}'); const pExp = [1.0, 1.6, 1.4];
  led = led.map((v, i) => Math.min(255, v * (scale[i] / 255) * tint[i] * 0.9 * overall ** (pExp[i] * (gam[i] ?? 100) / 100)));
  if (led.some((v) => v > 1)) {
    x.save(); x.shadowColor = `rgb(${led.map(Math.round).join(',')})`; x.shadowBlur = 70;
    x.fillStyle = `rgb(${led.map(Math.round).join(',')})`;
    x.beginPath(); QUAD.forEach(([px, py], i) => (i ? x.lineTo(px, py) : x.moveTo(px, py))); x.closePath();
    for (let k = 0; k < 3; k++) x.fill(); x.restore();
  }
  // screen
  x.fillStyle = { white: 'rgb(236,236,236)', gray: 'rgb(77,77,77)' }[screenContent] || 'rgb(14,14,14)';
  x.beginPath(); QUAD.forEach(([px, py], i) => (i ? x.lineTo(px, py) : x.moveTo(px, py))); x.closePath(); x.fill();
  x.fillStyle = '#fff6df'; x.beginPath(); x.arc(600, 55, 25, 0, 7); x.fill();
  // camera colour cast × gains (CAMERA_EXPERIMENTAL)
  const camNums = nums(s.lines.CAMERA_EXPERIMENTAL || 'CAMERA_EXPERIMENTAL= r{100} g{100} b{100} l{5} h{100}');
  const g = camNums.slice(0, 3).map((v) => 1 + (v - 100) / 150);
  // exposure (like the real box): min = max locks the gain; otherwise auto gain ≈ 35 clamped
  // to [min, max]. White saturates above ~40; shadows clipped (10 % grey ~invisible).
  const [lo = 5, hi = 100] = camNums.slice(3, 5);
  const expo = (lo === hi ? lo : Math.min(hi, Math.max(lo, 35))) / 35;
  const cast = [1.0, 0.9, 0.74];
  const img = x.getImageData(0, 0, W, H); const p = img.data;
  for (let i = 0; i < p.length; i += 4) {
    const n = (Math.random() - 0.5) * 8;
    for (let k = 0; k < 3; k++) p[i + k] = Math.max(0, p[i + k] * cast[k] * g[k] * expo * 1.05 - 22) + n;
  }
  x.putImageData(img, 0, 0);
  cameraBlob = await new Promise((r) => c.toBlob(r, 'image/jpeg', 0.85));
}
async function sendImage() {
  if (!cameraBlob) await capture(); // first request: the box always has an image in memory
  imageVersion++;
  log('info', `Camera photo received (${Math.round(cameraBlob.size / 1024)} KB)`);
  listeners.image.forEach((f) => f({ data: JSON.stringify({ version: imageVersion }) }));
}
let imageVersion = 0;

function device(text) {
  if (text === 'AmbiVision9\n') { sendImage(); return; }
  if (text.includes('UPDATE_CAMERA_VIEW')) { if (s.modes[0] === 1) setTimeout(capture, 150); return; }
  if (text.startsWith('AmbiVision81')) setTimeout(() => { s.lines.TRACKING_POINTS = `TRACKING_POINTS=J{1} ${TRUE_CORNERS}`; }, 10000);
  handle(text, (reply) => setTimeout(() => {
    log('rx', `${st.ip} [udp] ${reply.trim().slice(0, 500)}`);
    const p = parsePayload(reply);
    st.lastSeen = Date.now();
    if (p.type === 'REQUESTED_DATA') { mergeState(st.state, p.state); st.stateVersion++; }
    emit('status', st);
  }, 60));
}
function send(payload) { const t = frame(payload); log('tx', t); device(t); return t; }
let rt; const refresh = () => { clearTimeout(rt); rt = setTimeout(() => send(build.getAllSettings()), 500); };
const routes = {
  'GET /api/status': () => st, 'GET /api/log': () => logs,
  'POST /api/discover': () => ({ devices: st.devices }),
  'POST /api/select': ({ transport }) => { if (transport) st.transport = transport; return st; },
  'POST /api/refresh': () => { send(build.getAllSettings()); return { ok: true }; },
  // the simulated device applies every frame at once: each one counts as acknowledged
  'POST /api/cmd': (b) => { const sent = (b.batch || [b]).map(({ name, args = [] }) => send(build[name](...args))); refresh(); return { sent, acked: sent.length, expected: sent.length }; },
  'POST /api/raw': ({ payload }) => { const sent = send(String(payload).replace(/\\n/g, '\n')); refresh(); return { sent, acked: 1, expected: 1 }; },
  'POST /api/wifi': () => ({ ok: true, msg: 'Demo: nothing was sent' }),
  'POST /api/mire': () => ({ follow: false }),
};
const realFetch = window.fetch.bind(window);
window.fetch = async (url, opts = {}) => {
  const path = new URL(url, location.href).pathname.replace(/^.*(\/api\/)/, '/api/');
  if (path === '/api/camera.jpg') return cameraBlob ? new Response(cameraBlob, { headers: { 'Content-Type': 'image/jpeg' } }) : new Response('{}', { status: 404 });
  const key = `${opts.method || 'GET'} ${path}`;
  if (!routes[key]) return realFetch(url, opts);
  const data = routes[key](opts.body ? JSON.parse(opts.body) : {});
  return new Response(JSON.stringify(data), { status: 200, headers: { 'Content-Type': 'application/json' } });
};
window.EventSource = class { constructor() { setTimeout(() => emit('status', st), 0); }
  addEventListener(ev, f) { listeners[ev]?.push(f); } close() {} };
setInterval(() => { st.lastSeen = Date.now(); emit('status', st); }, 5000);
window.__demo = { st, s };
log('info', 'Demo mode: box simulated in the browser');
send(build.getAllSettings());
