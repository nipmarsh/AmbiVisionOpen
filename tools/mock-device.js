// Fake AmbiVision device to develop without the hardware.
//   npm run mock            (listens on UDP + TCP 45457)
// then in another terminal: AMBI_IP=127.0.0.1 npm start
import dgram from 'node:dgram';
import net from 'node:net';
import fs from 'node:fs';
import { PORT, PREFIX, PING, CMD, MODE } from '../public/protocol.js';

// Simulated camera photo (white screen seen in perspective, lamp on) sent as binary after "IMAGE"
const CAMERA_JPEG = fs.readFileSync(new URL('./mock-camera.jpg', import.meta.url));
const TRUE_CORNERS = 'A{104} Z{362} B{118} Y{96} C{522} X{84} D{540} V{350}';

const NAME = process.env.MOCK_NAME || 'PRO_MOCK.2.1';
const s = {
  modes: [MODE.CAPTURE, 1, 2, 1], // current, capture, mood, audio
  lines: {
    OVERALL_BRIGHTNESS: 'OVERALL_BRIGHTNESS={100}',
    LEDS_COUNT: 'LEDS_COUNT= u{1} l{19} t{34} r{19} b{36} o{18}',
    LEDS_TYPE: 'LEDS_TYPE={1}',
    BRIGHTNESS: 'BRIGHTNESS= l{50} t{50} r{50} b{50}',
    WALL_SELECTED_COLOR: 'WALL_SELECTED_COLOR={0}',
    GAMMAS: 'GAMMAS=r{100} g{100} b{100}',
    SCALE: 'SCALE=r{255} g{255} b{255}',
    MOOD_COLORS: 'MOOD_COLORS= r{255} g{120} b{40}',
    SCREEN_TYPE: 'SCREEN_TYPE={2}',
    TRACKING_POINTS: 'TRACKING_POINTS=J{1} A{10} Z{10} B{620} Y{10} C{620} X{460} D{10} V{460}',
    CAPTURE_AREAS: 'CAPTURE_AREAS= Q{0} W{10} E{0} R{10}',
    CAMERA_EXPERIMENTAL: 'CAMERA_EXPERIMENTAL= r{100} g{100} b{100} l{5} h{250}',
    GENERAL_PR_EYESTRAIN_DEADZONE: 'GENERAL_PR_EYESTRAIN_DEADZONE={125}',
    GENERAL_PR_SMOOTHING: 'GENERAL_PR_SMOOTHING={6}',
    GENERAL_PR_MIX_RATIO: 'GENERAL_PR_MIX_RATIO={50}',
    GENERAL_PR_FPS: 'GENERAL_PR_FPS={30}',
    USER_PR_EYESTRAIN_DEADZONE: 'USER_PR_EYESTRAIN_DEADZONE={110}',
    USER_PR_SMOOTHING: 'USER_PR_SMOOTHING={9}',
    USER_PR_MIX_RATIO: 'USER_PR_MIX_RATIO={50}',
    USER_PR_FPS: 'USER_PR_FPS={50}',
    THRESH_OFF: 'THRESH_OFF= {50}',
    THRESH_ON: 'THRESH_ON= {50}',
    THRESH_LIGHT: 'THRESH_LIGHT= {50}',
    MOTION_STANDBY: 'MOTION_STANDBY= t{4} s{60} a{1} m{15}',
    CALIB_DONE: 'CALIB_DONE= {0}',
    CAMERA_EXPOSURE: 'CAMERA_EXPOSURE= {887}',
    DLP_PERIOD: 'DLP_PERIOD= {4167}',
    GAIN_REF: 'GAIN_REF= {24}',
    DARK_FLOOR: 'DARK_FLOOR= {8}',
    LENS_DISTORTION: 'LENS_DISTORTION= k{1000} x{3200} y{2400}',
    CAMERA_HD: 'CAMERA_HD={1}',
    MOOD_SPEED: 'MOOD_SPEED= {5}',
    NIGHT_LIGHT: 'NIGHT_LIGHT= {1}',
    STANDBY_IN_DAYLIGHT: 'STANDBY_IN_DAYLIGHT= {0}',
    APPLY_AUTOMATION_TO_ALL: 'APPLY_AUTOMATION_TO_ALL= {0}',
    SWITCH_TO_MOOD: 'SWITCH_TO_MOOD= {0}',
    NETWORK_PING: 'NETWORK_PING= n{1} i{1}',
    NETWORK_NAME: 'NETWORK_NAME={MyHome-2.4G}',
    HUE_ENABLED: 'HUE_ENABLED={0}',
    HUE_BRIGHT_VAL: 'HUE_BRIGHT_VAL= {10}',
    HUE_DEAD_VAL: 'HUE_DEAD_VAL= {72}',
    HUE_SMOOTHING_VAL: 'HUE_SMOOTHING_VAL= {4}',
    FIRMWARE_AUTO_UPDATE: 'FIRMWARE_AUTO_UPDATE={1}',
    LINK_QUALITY: 'LINK_QUALITY={3}',
    MAGIC_LINK_WIFI: 'MAGIC_LINK_WIFI= {0}',
    LED_WHITE: 'LED_WHITE= k{6600} r{100} g{100} b{100}',
    LED_SMOOTH: 'LED_SMOOTH= l{71} c{143}',
    WLED_OUTPUT: 'WLED_OUTPUT= h{80}',
    MATTER: 'MATTER= r{1} p{0} f{0} m{34970112332} q{MT:Y.K90AFN003RO456L00}',
    ZONE_GAINS: 'ZONE_GAINS= l{91}{110}{101} t{92}{100}{109} r{86}{115}{103} b{85}{107}{112}',
    WLED: 'WLED= e{0} a{} o{0} n{0} v{}', // WLED output: a fake WLED answers at any address with 415 LEDs
    MAGIC_LINK_ADDR: 'MAGIC_LINK_ADDR= {} s{1}', // no address yet: the box searches (found by mockLinkSearch)
    HUE_LIGHTS: 'HUE_LIGHTS=h{Living room left}{3}{0}{0}\nh{Living room right}{4}{0}{0}\nh{Hue Play}{7}{0}{0}',
  },
};

// Strip controller search (firmware: bt_finder.h): with no address, "found" after 25 s
let linkSearchTimer = null;
function mockLinkSearch() {
  clearTimeout(linkSearchTimer);
  if (!/MAGIC_LINK_ADDR= \{\}/.test(s.lines.MAGIC_LINK_ADDR)) return;
  s.lines.MAGIC_LINK_ADDR = 'MAGIC_LINK_ADDR= {} s{1}';
  linkSearchTimer = setTimeout(() => { s.lines.MAGIC_LINK_ADDR = 'MAGIC_LINK_ADDR= {98:D3:31:F5:2A:10}'; }, 25000);
}
mockLinkSearch();

// Live motion detector (MOTION_LIVE): camera noise drifting slowly between "day" (~1.5) and "dusk" (~3.9),
// a film burst of ~15 s every 45 s; same threshold rule as the firmware (activity.h)
let motionAwakeUntil = 0;
function motionLive() {
  const now = Date.now() / 1000;
  const [t, , a, m] = (s.lines.MOTION_STANDBY.match(/\{\d+\}/g) || []).map((x) => Number(x.slice(1, -1)));
  const floor = 2.7 + 1.2 * Math.sin(now / 40);
  const film = now % 45 < 15;
  const M = film ? 6.5 + Math.random() * 3 : floor + (Math.random() - 0.3) * 0.9;
  const thr = a === 0 ? t : Math.max(t, Math.min(floor, 4.5) + (m ?? 15) / 10);
  if (M > thr) motionAwakeUntil = Date.now() + 8000; // short delay so that the demo shows both states
  const c = (v) => Math.round(v * 100);
  return `MOTION_LIVE= m{${c(M)}} f{${c(floor)}} t{${c(thr)}} a{${Date.now() < motionAwakeUntil ? 1 : 0}} g{${Math.round(30 + 60 * (floor - 1.5))}}`;
}
// Test pattern on a Cast device (MOCK_CAST=1): a fake one that shows each colour after 1.5 s; MOCK_CAST=fail refuses
const cast = process.env.MOCK_CAST ? { c: 0, seq: 1, want: false, scanUntil: 0, id: '', state: 'idle', shown: 0, found: false, timer: null } : null;
function castShow() {
  clearTimeout(cast.timer);
  cast.state = cast.want && cast.id ? 'starting' : 'idle';
  cast.shown = 0;
  if (cast.state === 'starting') {
    cast.timer = setTimeout(() => {
      if (process.env.MOCK_CAST === 'fail') cast.state = 'failed'; else { cast.state = 'shown'; cast.shown = cast.seq; }
      console.log(`   (Cast device: ${cast.state}, pattern ${cast.c})`);
    }, 1500);
  }
}
function castCommand(line) {
  const v = line.match(/\{([^}]*)\}/)?.[1] ?? '';
  if (line.startsWith('MIRE=')) { cast.c = Number(v); cast.seq++; castShow(); }
  else if (line.startsWith('MIRE_WANT=')) { if (v === '2') return true; const on = v === '1'; if (on !== cast.want) { cast.want = on; castShow(); } }
  else if (line.startsWith('CAST_DEVICE=')) { cast.id = v; castShow(); }
  else if (line.startsWith('CAST_SCAN=')) { cast.scanUntil = Date.now() + 3000; cast.found = true; }
  else return false;
  return true;
}
function castLines() {
  if (!cast) return [];
  const scanning = Date.now() < cast.scanUntil;
  return [` MIRE= {${cast.c}} p{8080} a{${cast.seq}}`,
    ` CAST= d{${cast.id}} n{${cast.id ? 'Living room TV' : ''}} s{${cast.state}} q{${cast.shown}} e{${cast.state === 'failed' ? 'notfound' : ''}}`,
    ` CAST_FOUND= s{${scanning ? 1 : 0}}${cast.found && !scanning ? ' d{ab12|Living room TV|Streamer} d{cd34|Bedroom|Smart TV}' : ''}`];
}
const dump = () => [`CURRENT_MODES=${s.modes.join('')}`, ...Object.values(s.lines), ...castLines(), motionLive(), ''].join('\n');

// --- Simulated camera calibration: CALIBRATE={camera} moves CAMERA_EXPERIMENTAL towards a neutral target over
// ~1.5 s while publishing CALIBRATION= (a{1} increasing then a{0}); undo/cancel restore the previous snapshot.
// The real device switches the LEDs off and measures; here only the outcome is simulated.
const expVal = (line, label) => Number((line.match(new RegExp(`${label}\\{(\\d+)\\}`)) || [])[1] ?? 0);
let calib = null;
const setCalibLine = (active, pct, code) => { s.lines.CALIBRATION = ` CALIBRATION= a{${active ? 1 : 0}} s{camera} {${pct}} c{${code}}`; };
function startCameraCalib() {
  if (calib && calib.timer) clearInterval(calib.timer);
  const snap = s.lines.CAMERA_EXPERIMENTAL;
  const s0 = { r: expVal(snap, 'r'), g: expVal(snap, 'g'), b: expVal(snap, 'b'), l: expVal(snap, 'l'), h: expVal(snap, 'h') };
  const target = { r: 90, g: 104, b: 122 }; // non-trivial neutral target (JS gains −10, +4, +22)
  calib = { snap, pct: 0, timer: null };
  setCalibLine(true, 0, 0);
  calib.timer = setInterval(() => {
    calib.pct = Math.min(100, calib.pct + 20);
    const f = calib.pct / 100;
    const r = Math.round(s0.r + (target.r - s0.r) * f);
    const g = Math.round(s0.g + (target.g - s0.g) * f);
    const b = Math.round(s0.b + (target.b - s0.b) * f);
    s.lines.CAMERA_EXPERIMENTAL = `CAMERA_EXPERIMENTAL= r{${r}} g{${g}} b{${b}} l{${s0.l}} h{${s0.h}}`;
    if (calib.pct >= 100) {
      clearInterval(calib.timer); calib.timer = null; setCalibLine(false, 100, 0);
      // the device chains the per-side tint
      s.lines.ZONE_GAINS = 'ZONE_GAINS= l{96}{106}{99} t{93}{103}{105} r{88}{111}{104} b{94}{104}{103}';
      s.lines.CALIBRATION_LOG = ' CALIBRATION_LOG= {Per-side tint corrected (R/G/B %): left -4/+6/-1 · top -7/+3/+5 · right -12/+11/+4 · bottom -6/+4/+3.}';
    }
    else setCalibLine(true, calib.pct, 0);
  }, 300);
}
// Simulated step 0 (calibration run by the device): log, then result (DLP_PERIOD, GAIN_REF, CALIB_DONE).
let expo = null;
const calLine = (active, pct, code, step, waiting = false) => {
  s.lines.CALIBRATION = ` CALIBRATION= a{${active ? 1 : 0}} s{${step}} {${pct}} c{${code}} w{${waiting ? 1 : 0}}`;
};
const calLog = (l) => {
  const cur = (s.lines.CALIBRATION_LOG || '').match(/\{([^}]*)\}/)?.[1];
  s.lines.CALIBRATION_LOG = ` CALIBRATION_LOG= {${cur ? `${cur}|` : ''}${l}}`;
};
function startExposureJob() {
  delete s.lines.CALIBRATION_LOG; delete s.lines.CALIBRATION_ASK;
  expo = { pct: 0 };
  calLine(true, 0, 0, 'exposure');
  calLog('LEDs off during the measurement (white pattern).');
  const steps = ['Exposure: 88.7 % of the frame (projector colour bands 1.26 %, 10.75 % at the worst setting).'];
  expo.timer = setInterval(() => {
    expo.pct += 15;
    if (steps.length) { calLog(steps.shift()); calLine(true, expo.pct, 0, 'exposure'); return; }
    clearInterval(expo.timer);
    continueExposureJob();
  }, 400);
}
function continueExposureJob() {
  if (!expo) return;
  delete s.lines.CALIBRATION_ASK;
  calLog('Projector colour wheel: 4167 µs (240 Hz).');
  calLog('Reference gain (screen white at its normal level): 26.');
  s.lines.DLP_PERIOD = 'DLP_PERIOD= {4167}';
  s.lines.GAIN_REF = 'GAIN_REF= {26}';
  s.lines.CALIB_DONE = `CALIB_DONE= {${(expVal(s.lines.CALIB_DONE, '') | 1)}}`;
  calLog('Exposure set — projector wheel 4167 µs, reference gain 26.');
  calLine(false, 100, 0, 'exposure');
  expo = null;
}
function cancelExposureJob() {
  if (!expo) return;
  clearInterval(expo.timer); expo = null;
  delete s.lines.CALIBRATION_ASK;
  calLog('Cancelled.');
  calLine(false, 100, 5, 'exposure');
}

// Colour matrix (CALIBRATE={colours}): asks for each pattern (pattern:<n>), then logs a result
let colours = null;
function coloursAsk() {
  const pats = [1, 2, 3, 4, 0];
  const n = pats[colours.step];
  s.lines.CALIBRATION_ASK = ` CALIBRATION_ASK= {pattern:${n}}`;
  calLine(true, 5 + 18 * colours.step, 0, 'colours', true);
}
function startColoursJob() {
  delete s.lines.CALIBRATION_LOG; delete s.lines.CALIBRATION_ASK;
  colours = { step: 0 };
  coloursAsk();
}
function continueColoursJob() {
  const logs = ['Colours: black seen as 1/1/1.', 'Colours: red seen, by saturation: 101 185/0/0 · 40 83/0/3 · 16 45/6/10.',
    'Colours: green seen, by saturation: 101 0/144/0 · 40 12/91/9 · 16 39/72/37.', 'Colours: blue seen, by saturation: 101 0/0/241 · 40 0/0/123 · 16 3/4/61.',
    'Colours: white seen as 155/151/152.'];
  delete s.lines.CALIBRATION_ASK;
  calLog(logs[colours.step]);
  if (++colours.step < 5) { setTimeout(() => colours && coloursAsk(), 500); calLine(true, 5 + 18 * colours.step, 0, 'colours'); return; }
  calLog('Sensor saturation: 32 (the highest that clips no channel of the projector\'s primaries).');
  calLog('Colour matrix: [1.04 -0.09 0.00] [0.00 1.03 -0.00] [-0.03 -0.07 1.10].');
  calLine(false, 100, 0, 'colours');
  colours = null;
}

// Screen + lens, and lens only (calibrations run by the device): simulated result
function geometryJob(name) {
  delete s.lines.CALIBRATION_LOG; delete s.lines.CALIBRATION_ASK;
  calLine(true, 10, 0, name);
  setTimeout(() => {
    if (name === 'screen') {
      s.lines.TRACKING_POINTS = `TRACKING_POINTS=${s.lines.TRACKING_POINTS.match(/J\{\d+\}/)[0]} ${TRUE_CORNERS}`;
      calLog('Screen found (brightness, confidence 100 %): corners applied.');
    }
    calLog('Edges sampled: 25 · 25 · 25 · 25 points.');
    calLog('Fisheye lens: distortion -0.150, optical centre 320; 240 (edge deviation from a straight line 2.1 px -> 0.30 px once corrected). Applied.');
    s.lines.LENS_DISTORTION = 'LENS_DISTORTION= k{850} x{3200} y{2400}';
    calLine(false, 100, 0, name);
  }, 1500);
}

// Strip colours (CALIBRATE={strip}): the values measured on the real box with a WS2815 strip
function stripJob() {
  delete s.lines.CALIBRATION_LOG; delete s.lines.CALIBRATION_ASK;
  calLine(true, 10, 0, 'strip');
  setTimeout(() => {
    calLog('Strip colours: pass 1, gains 100/100/100 -> halo 0.55/1.28/1.18, off by 45.5 % (camera gain 62, level 255).');
    calLog('Strip colours: pass 2, gains 100/60/63 -> halo 0.96/1.01/1.02, off by 3.5 % (camera gain 124, level 255).');
    calLog('Strip colours: gains R 100 % · G 100 % · B 28 %.');
    s.lines.LED_WHITE = 'LED_WHITE= k{6600} r{100} g{100} b{28}';
    calLine(false, 100, 0, 'strip');
  }, 2500);
}

function undoCameraCalib() {
  if (calib && calib.timer) clearInterval(calib.timer);
  if (calib && calib.snap) s.lines.CAMERA_EXPERIMENTAL = calib.snap;
  delete s.lines.CALIBRATION;
  calib = null;
}

function handle(text, reply) {
  if (text.startsWith(PING)) return reply(`AmbiVision(${NAME}) MagicLink(1234v18)\n`);
  if (!text.startsWith(PREFIX)) return;
  const body = text.slice(PREFIX.length);
  const cmd = Number(body[0]);
  const rest = body.slice(1);
  console.log('←', JSON.stringify(text.length > 200 ? text.slice(0, 200) + '…' : text));
  switch (cmd) {
    case CMD.GET_ALL_SETTINGS: return reply(dump());
    case CMD.CALIB_RESULT: return reply(Buffer.concat([Buffer.from('IMAGE', 'latin1'), CAMERA_JPEG]).toString('latin1'));
    case CMD.CALIB_1:
      if (rest.trim() === '1') {
        console.log('   (simulated firmware detection: result in 12 s)');
        setTimeout(() => { s.lines.TRACKING_POINTS = `TRACKING_POINTS=${s.lines.TRACKING_POINTS.match(/J\{\d+\}/)[0]} ${TRUE_CORNERS}`; }, 12000);
      }
      break;
    case CMD.SET_MODE: s.modes[0] = Number(rest); break;
    case CMD.SET_SUBMODE: {
      const m = s.modes[0];
      if (m >= 1 && m <= 3) s.modes[m] = Number(rest);
      break;
    }
    case CMD.SET_COLOR: {
      const [r, g, b] = (rest.match(/\{\d+\}/g) || []).map((x) => x.slice(1, -1));
      s.lines.MOOD_COLORS = `MOOD_COLORS= r{${r}} g{${g}} b{${b}}`;
      break;
    }
    case CMD.SET_SETTINGS:
      if (rest.startsWith('HUE_LIGHTS=')) { s.lines.HUE_LIGHTS = rest.trim(); break; }
      for (const raw of rest.split('\n')) {
        const line = raw.trim();
        if (cast && castCommand(line)) continue;
        const cal = line.match(/^CALIBRATE=\{(\w+)\}/);
        if (cal) {
          if (cal[1] === 'camera') { delete s.lines.CALIBRATION_LOG; startCameraCalib(); }
          else if (cal[1] === 'exposure') startExposureJob();
          else if (cal[1] === 'screen' || cal[1] === 'lens') geometryJob(cal[1]);
          else if (cal[1] === 'strip') stripJob();
          else if (cal[1] === 'colours') startColoursJob();
          else if (cal[1] === 'continue' && colours) continueColoursJob();
          else if (cal[1] === 'continue') continueExposureJob();
          else if (cal[1] === 'cancel' && colours) { colours = null; delete s.lines.CALIBRATION_ASK; calLog('Cancelled.'); calLine(false, 100, 5, 'colours'); }
          else if (cal[1] === 'cancel' && expo) cancelExposureJob();
          else if (cal[1] === 'undo' || cal[1] === 'cancel') undoCameraCalib();
          continue; // hold / release: no standby hold, nothing to simulate
        }
        const key = line.match(/^([A-Z_]+)=/)?.[1];
        if (key === 'WLED_SCAN') {
          // fake mDNS search: two controllers after 3 s
          s.lines.WLED_FOUND = 'WLED_FOUND= s{1}';
          setTimeout(() => { s.lines.WLED_FOUND = 'WLED_FOUND= s{0} d{192.168.1.18|WLED Salon|415|a1b2c3d4e5f6} d{192.168.1.40|WLED Bureau|60|112233445566}'; }, 3000);
          continue;
        }
        if (key === 'WLED') {
          const cur = s.lines.WLED;
          const g = (src, k) => (src.match(new RegExp(`\\b${k}\\{([^}]*)\\}`)) || [])[1];
          const addr = g(line, 'a') ?? g(cur, 'a') ?? '';
          const on = (g(line, 'e') ?? g(cur, 'e')) === '1' && !!addr;
          s.lines.WLED = on ? `WLED= e{1} a{${addr}} o{1} n{415} v{0.15.3}` : `WLED= e{0} a{${addr}} o{0} n{0} v{}`;
          continue;
        }
        if (key === 'MAGIC_LINK_ADDR') {
          const a = (line.match(/\{([0-9A-Fa-f:]{17})?\}/) || [])[1];
          if (a !== undefined) s.lines.MAGIC_LINK_ADDR = `MAGIC_LINK_ADDR= {${a.toUpperCase()}}`;
          else if (/\{\}/.test(line)) { s.lines.MAGIC_LINK_ADDR = 'MAGIC_LINK_ADDR= {}'; mockLinkSearch(); }
          continue;
        }
        if (key === 'TRACKING_POINTS') {
          const j = s.lines.TRACKING_POINTS.match(/J\{\d+\}/)[0];
          s.lines.TRACKING_POINTS = line.includes('J{') ? s.lines.TRACKING_POINTS.replace(/J\{\d+\}/, line.match(/J\{\d+\}/)[0]) : `TRACKING_POINTS=${j} ${line.split('=')[1]}`;
        } else if (key && s.lines[key] !== undefined) s.lines[key] = line;
        else if (key === 'BRIGHTNESS') s.lines.BRIGHTNESS = rest.replace(/\n/g, ' ').replace(/\s+/g, ' ').trim();
        else if (key === 'TRACKING_POINTS' && line.includes('J{')) s.lines.TRACKING_POINTS = s.lines.TRACKING_POINTS.replace(/J\{\d+\}/, line.match(/J\{\d+\}/)[0]);
        else if (key === 'TRACKING_POINTS') s.lines.TRACKING_POINTS = `TRACKING_POINTS=${s.lines.TRACKING_POINTS.match(/J\{\d+\}/)[0]} ${line.split('=')[1]}`;
      }
      break;
    default: break;
  }
  reply('AmbiVisionOk\n'); // as the firmware (app.cpp)
}

const udp = dgram.createSocket({ type: 'udp4', reuseAddr: true });
udp.on('message', (m, r) => handle(m.toString('latin1'), (txt) => udp.send(Buffer.from(txt, 'latin1'), r.port, r.address)));
udp.bind(PORT, () => console.log(`Fake AmbiVision "${NAME}" listening on UDP/TCP ${PORT}`));

net.createServer((sock) => {
  sock.setEncoding('latin1');
  sock.on('data', (d) => handle(d, (txt) => sock.write(txt, 'latin1')));
  sock.on('error', () => {});
}).listen(PORT);
