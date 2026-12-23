// AmbiVision Pro protocol — reconstructed from the original "AmbiVision PRO Wizard" 2.1 app
// (see docs/PROTOCOL.md).
//
// Pure ES module, no dependencies: used by both the Node server and the browser.
//
// Frame sent to the box (UDP or TCP, port 45457):
//   "AmbiVision" + <command code> + <payload>
// ex. "AmbiVision21"                              -> SET_MODE CAPTURE
//     "AmbiVision4 OVERALL_BRIGHTNESS={80} \n"    -> SET_SETTINGS brightness 80 %

export const PORT = 45457;
export const PREFIX = 'AmbiVision';
export const PING = 'AmbiVisionPing';
export const AP_ADDRESS = '10.42.0.1'; // box IP when connected to its Wi-Fi access point
export const AP_SSID_HINT = 'ambivisionpro';

export const CMD = {
  BLINK_LIGHT_UNDER_SETTING: 0,
  SET_COLOR: 1,
  SET_MODE: 2,
  SET_SUBMODE: 3,
  SET_SETTINGS: 4,
  GET_ALL_SETTINGS: 5,
  UPDATE_FIRMWARE: 6,
  SET_DEFAULT: 7,
  CALIB_1: 8,
  CALIB_RESULT: 9,
};

export const MODE = { CAPTURE: 1, MOOD: 2, AUDIO: 3, TURN_OFF: 4 };

export const SUBMODE_CAPTURE = {
  INTELLIGENT: 1, SMOOTH: 2, FAST: 3, AVERAGE: 4, USER: 5,
};
export const SUBMODE_MOOD = {
  RELAX: 1, MANUAL: 2, DISCO: 3, RAINBOW: 4, NATURE: 5,
};
export const SUBMODE_AUDIO = {
  LEVEL_BINS: 1, MIXED_BINS: 2, LAMP: 3, STROBO: 4, FREQ_BINS: 5,
};

export const SCREEN_TYPES = ['lcd', 'oled', 'projector', 'not_specified']; // index = value sent
export const ORIENTATIONS = ['0 deg', '90 deg', '180 deg', '270 deg'];      // value sent = index + 1
// Offered frame rates: those of common sources (24 cinema, 25 / 50 PAL, 30 / 60 NTSC, consoles) and 48
// (double cinema). The original app offered 24, 25, 27, 30, 44, 48, 50; the box accepts 5 to 60.
export const FPS_CHOICES = [24, 25, 30, 48, 50, 60];

// Wall colour behind the screen -> gamma / scale corrections sent by the original app.
// Values obtained by running the original selectedWallColor() function.
export const WALL_COLORS = [
  { id: 0, name: 'White', css: '#f4f4f0', gammas: [100, 100, 100], scale: [255, 255, 255] },
  { id: 1, name: 'Beige', css: '#e8d9b8', gammas: [105, 102, 100], scale: [225, 240, 255] },
  { id: 2, name: 'Yellow', css: '#e8d24a', gammas: [115, 106, 95], scale: [170, 220, 255] },
  { id: 3, name: 'Orange', css: '#e8923a', gammas: [120, 104, 95], scale: [170, 240, 255] },
  { id: 4, name: 'Red', css: '#c8382e', gammas: [130, 95, 95], scale: [150, 255, 255] },
  { id: 5, name: 'Crimson', css: '#9e1f3c', gammas: [124, 94, 94], scale: [180, 255, 255] },
  { id: 6, name: 'Light pink', css: '#f2b8cc', gammas: [117, 97, 110], scale: [200, 255, 235] },
  { id: 7, name: 'Pink', css: '#e07aa0', gammas: [117, 95, 108], scale: [170, 255, 210] },
  { id: 8, name: 'Light purple', css: '#c3a6e0', gammas: [105, 97, 112], scale: [240, 255, 225] },
  { id: 9, name: 'Purple', css: '#7b4bb0', gammas: [121, 95, 118], scale: [230, 255, 190] },
  { id: 10, name: 'Light blue', css: '#9cc8ea', gammas: [97, 102, 118], scale: [255, 245, 205] },
  { id: 11, name: 'Blue', css: '#2f62b8', gammas: [99, 100, 128], scale: [255, 255, 180] },
  { id: 12, name: 'Light green', css: '#a8d8a0', gammas: [99, 116, 100], scale: [255, 210, 255] },
  { id: 13, name: 'Green', css: '#3d8a48', gammas: [99, 124, 102], scale: [255, 230, 245] },
  { id: 14, name: 'Gris clair', css: '#bdbdbd', gammas: [85, 85, 85], scale: [255, 255, 245] },
  { id: 15, name: 'Gris', css: '#7a7a7a', gammas: [75, 75, 75], scale: [255, 255, 245] },
  { id: 16, name: 'Marron', css: '#6b4a2e', gammas: [120, 112, 92], scale: [225, 245, 255] },
  { id: 17, name: 'Noir', css: '#1a1a1a', gammas: [60, 60, 60], scale: [255, 255, 250] },
];

const r = Math.round;
const b = (v) => (v ? 1 : 0);
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, Number(v)));
const settings = (body) => `${CMD.SET_SETTINGS}${body}`;

/** Adds the "AmbiVision" prefix. */
export function frame(payload) {
  return PREFIX + payload;
}

// --- Command builders (payloads without the prefix) ------------------------------------------
export const build = {
  getAllSettings: () => `${CMD.GET_ALL_SETTINGS}`,
  setMode: (mode) => `${CMD.SET_MODE}${mode}`,
  turnOff: () => `${CMD.SET_MODE}${MODE.TURN_OFF}`,
  setSubmode: (sub) => `${CMD.SET_SUBMODE}${sub}`,
  setColor: ({ r: R, g: G, b: B }) => `${CMD.SET_COLOR}R{${r(R)}} G{${r(G)}} B{${r(B)}}\n`,

  overallBrightness: (pct) => settings(` OVERALL_BRIGHTNESS={${r(clamp(pct, 0, 100))}} \n`),

  // Per-side brightness: -10..+10 in the UI, sent as v*5+50 (0..100)
  sidesBrightness: ({ left, top, right, bottom }) =>
    settings(` BRIGHTNESS= l{${r(left * 5 + 50)}}\n t{${r(top * 5 + 50)}}\n r{${r(right * 5 + 50)}}\n b{${r(bottom * 5 + 50)}}\n`),

  ledsType: (type) => settings(` LEDS_TYPE={${type === 'RGBW' ? 1 : 2}}\n`),
  ledsCount: ({ userDefined = true, left, top, right, bottom, offset = 0 }) =>
    settings(` LEDS_COUNT= u{${b(userDefined)}} l{${r(left)}} t{${r(top)}} r{${r(right)}} b{${r(bottom)}} o{${r(offset)}}\n`),

  wallColor: (id) => settings(` WALL_SELECTED_COLOR={${id}}\n`),
  gammas: ([R, G, B]) => settings(` GAMMAS=r{${r(R)}} g{${r(G)}} b{${r(B)}}\n`),
  scale: ([R, G, B]) => settings(` SCALE=r{${r(R)}} g{${r(G)}} b{${r(B)}}\n`),

  screenType: (type) => settings(` SCREEN_TYPE={${Math.max(0, SCREEN_TYPES.indexOf(type))}}\n`),
  screenOrientation: (idx) => settings(` TRACKING_POINTS=J{${idx + 1}}\n`),
  // Screen corners in the camera image (640×480), sorted like the original sortCoordinates().
  trackingPoints: (pts) => {
    const [A, B, C, D] = sortTrackingPoints(pts).map((p) => ({ x: r(p.x), y: r(p.y) }));
    return settings(` TRACKING_POINTS=A{${A.x}} Z{${A.y}} B{${B.x}} Y{${B.y}} C{${C.x}} X{${C.y}} D{${D.x}} V{${D.y}}\n`);
  },
  // Capture zones as fractions (0..1), sent as percentages
  captureAreas: ({ sidesOffset, sidesWidth, topBottomOffset, topBottomWidth }) =>
    settings(` CAPTURE_AREAS= Q{${r(sidesOffset * 100)}} W{${r(sidesWidth * 100)}} E{${r(topBottomOffset * 100)}} R{${r(topBottomWidth * 100)}}\n`),
  cameraGains: ({ gainR, gainG, gainB, gainMin, gainMax }) =>
    settings(` CAMERA_EXPERIMENTAL= r{${r(gainR + 100)}} g{${r(gainG + 100)}} b{${r(gainB + 100)}} l{${r(gainMin)}} h{${r(gainMax)}}\n`),
  gainSmooth: (v) => settings(` GAIN_SMOOTH= {${r(v)}}\n`),
  // Dark scene boost (0..100: gain compensation threshold × 2^(v/25))
  // Residual white in dark scenes (0 = black .. 40)
  darkFloor: (v) => settings(` DARK_FLOOR= {${Math.max(0, Math.min(40, r(v)))}}\n`),
  // Exposure time in ‰ of the frame (matched to a DLP projector's colour wheel)
  cameraExposure: (p) => settings(` CAMERA_EXPOSURE= {${r(p)}}\n`),
  // 1280×720 capture (16:9 band of the field at double resolution) or 640×480
  cameraHd: (on) => settings(` CAMERA_HD={${b(on)}}\n`),
  // Per-side LED output gains, in % (100 = neutral): { l:[r,g,b], t, r, b }
  // WLED strip: white balance as a colour temperature (K, 2000..8000 by 100, 6600 = neutral) and, optionally, a
  // tint on the green (-50) .. magenta (+50) axis, for the light a coloured wall gives back (0 = neutral)
  ledWhite: (k, tint) => {
    if (!Number.isFinite(+k)) throw new Error('Invalid colour temperature');
    if (tint !== undefined && !Number.isFinite(+tint)) throw new Error('Invalid tint');
    const t = tint === undefined ? '' : ` t{${Math.max(-50, Math.min(50, Math.round(tint)))}}`;
    return settings(` LED_WHITE= k{${Math.max(2000, Math.min(8000, Math.round(k / 100) * 100))}}${t}\n`);
  },
  // Test pattern served by the device (firmware extension, http://<device>:<port>/): its colour, numbered like mire.html
  mire: (c) => {
    if (!Number.isFinite(+c)) throw new Error('Invalid pattern colour');
    return settings(` MIRE= {${Math.max(0, Math.min(11, Math.round(c)))}}\n`);
  },
  // The same pattern shown on a Cast device by the web remote of the box: asked for (expires after 2 min unless sent
  // again) or closed; search for devices; device to use (identifier, '' for none)
  /** true: show the pattern on the Cast device, false: close it, 'renew': keep it (never starts it again) */
  mireWant: (on) => settings(` MIRE_WANT= {${on === 'renew' ? 2 : on ? 1 : 0}}\n`),
  castScan: () => settings(' CAST_SCAN={}\n'),
  castDevice: (id) => {
    if (!/^[\w-]{0,64}$/.test(id ?? '') || /_/.test(id ?? '')) throw new Error('Invalid Cast device');
    return settings(` CAST_DEVICE= {${id ?? ''}}\n`);
  },
  // WLED output (firmware extension): anti-flicker threshold in levels (0.3..2, sent in hundredths)
  wledOutput: ({ hold }) => {
    if (!Number.isFinite(+hold)) throw new Error('Invalid threshold');
    return settings(` WLED_OUTPUT= h{${Math.max(30, Math.min(200, Math.round(hold * 100)))}}\n`);
  },
  // Smoothing along the strip (firmware extension): widths of the light and colour smoothing, in 1/10000 of the
  // strip (0 = off, up to 500; 71 / 143 = 3 / 6 LEDs of 421)
  ledSmooth: ({ light, colour }) => {
    if (!Number.isFinite(+light) || !Number.isFinite(+colour)) throw new Error('Invalid smoothing');
    const cl = (v) => Math.max(0, Math.min(500, Math.round(v)));
    return settings(` LED_SMOOTH= l{${cl(light)}} c{${cl(colour)}}\n`);
  },
  zoneGains: (z) => settings(` ZONE_GAINS=${['l', 't', 'r', 'b'].map((s) => ` ${s}{${r(z[s][0])}}{${r(z[s][1])}}{${r(z[s][2])}}`).join('')}\n`),
  // Lens (lens.js, division model): k{1000 + k·1000} (k ∈ [−1, 0.3]), optical centre in tenths of a
  // logical pixel x{cx·10} y{cy·10}; a plain number sends only k (centre unchanged)
  lensDistortion: (L) => {
    const k = typeof L === 'number' ? L : L.k;
    const kk = ` k{${r(1000 + Math.max(-1, Math.min(0.3, k)) * 1000)}}`;
    const c = typeof L === 'number' || L.cx == null ? '' : ` x{${r(L.cx * 10)}} y{${r(L.cy * 10)}}`;
    return settings(` LENS_DISTORTION=${kk}${c}\n`);
  },
  // Motion standby — motion threshold (1..20), delay without content (10..600 s)
  // Completed calibration steps (bits: 1 exposure, 2 camera), stored by the box
  calibDone: (n) => settings(` CALIB_DONE= {${r(n)}}\n`),
  // threshold: minimum (1..20); adapt: threshold raised above the measured camera noise by margin (0..5)
  motionStandby: ({ threshold, idleSeconds, adapt = true, margin = 1.5 }) =>
    settings(` MOTION_STANDBY= t{${r(threshold)}} s{${r(idleSeconds)}} a{${adapt ? 1 : 0}} m{${r(Math.max(0, Math.min(5, margin)) * 10)}}\n`),
  updateCameraView: () => settings('UPDATE_CAMERA_VIEW\n'),
  calibResult: () => `${CMD.CALIB_RESULT}\n`,
  findScreen: () => `${CMD.CALIB_1}1\n`,
  colorsWizard: () => `${CMD.CALIB_1}2\n`,
  clearColorWizard: () => `${CMD.CALIB_1}3\n`,
  // Firmware-driven calibration. name: camera, cancel, undo.
  calibrate: (name) => settings(`CALIBRATE={${name}}`),

  // Profils : smoothing 0..1 (×30), mixing 0..1 (×100), eyestrain/deadzone 0..250, fps
  profile: (which, { eyestrainOrDeadzone, smoothing, mixingRatio, fps }) => {
    const P = which === 'user' ? 'USER' : 'GENERAL';
    return settings(
      ` ${P}_PR_EYESTRAIN_DEADZONE={${r(eyestrainOrDeadzone)}}\n` +
      ` ${P}_PR_SMOOTHING={${r(smoothing * 30)}}\n` +
      ` ${P}_PR_MIX_RATIO={${r(mixingRatio * 100)}}\n` +
      ` ${P}_PR_FPS={${r(fps)}}\n`,
    );
  },

  // Thresholds -10..+10 in the UI, sent as (v+10)*5
  thresholds: ({ off, on, enviroment }) =>
    settings(` THRESH_OFF= {${r((off + 10) * 5)}}\n THRESH_ON= {${r((on + 10) * 5)}}\n THRESH_LIGHT= {${r((enviroment + 10) * 5)}}\n`),
  moodSpeed: (v) => settings(` MOOD_SPEED= {${r(v)}}\n`),
  misc: ({ nightLight, workOnlyInNight, applyAutomationToAll, switchToMood }) =>
    settings(` NIGHT_LIGHT= {${b(nightLight)}}\n STANDBY_IN_DAYLIGHT= {${b(workOnlyInNight)}}\n APPLY_AUTOMATION_TO_ALL= {${b(applyAutomationToAll)}}\n SWITCH_TO_MOOD= {${b(switchToMood)}}\n`),
  programRemote: () => settings(' PROGRAM_REMOTE_START\n'),

  networkPing: ({ pingLocally, pingInternet }) => settings(` NETWORK_PING= n{${b(pingLocally)}} i{${b(pingInternet)}} \n`),
  // Extensions of the open camera firmware (firmware/): SSH maintenance access (user lufa)
  // Verbose box log (persistent); outside debug, only warnings and errors are written
  debugLog: (on) => settings(` DEBUG_LOG={${b(on)}} \n`),
  sshEnabled: (on) => settings(` SSH_ENABLED={${b(on)}} \n`),
  // First setting: new one only; afterwards the box requires the old password
  sshPassword: (pw, old) => {
    if (!isValidSshPassword(pw)) throw new Error('Invalid SSH password (8 to 64 ASCII characters, no { } or spaces)');
    if (old != null && old !== '' && !isValidSshPassword(old)) throw new Error('Mot de passe actuel invalide');
    return settings(` SSH_PASSWORD={${pw}}${old ? `{${old}}` : ''} \n`);
  },
  connectionProp: (ssid, password) => settings(` CONNECTION_PROP={${cleanNetText(ssid)}}{${cleanNetText(password)}} \n`),
  // Credentials sealed for the device key WIFI_SEAL (public/seal.js): three hex groups
  connectionSealed: ({ pub, iv, data }) => settings(` CONNECTION_SEALED={${pub}}{${iv}}{${data}} \n`),
  setDate: (d = new Date()) => settings(` SET_CURRENT_TIME={${d.getFullYear()}-${d.getMonth() + 1}-${d.getDate()}} \n`),
  // d: Date, or text/number (the date arrives JSON-serialised when it goes through the server)
  setDateAndClock: (d0 = new Date(), tz = '', d = new Date(d0)) =>
    settings(` SET_CURRENT_TIME={${d.getFullYear()}-${d.getMonth() + 1}-${d.getDate()}} \n SET_CLOCK={${d.getHours()}:${d.getMinutes()}} \n`
      + (tz && /^[\w/+-]+$/.test(tz) ? ` SET_TIMEZONE={${tz}}\n` : '')),

  hueEnabled: (on) => settings(` HUE_ENABLED={${b(on)}}\n`),
  hueBrightness: (v01) => settings(` HUE_BRIGHT_VAL= {${r(v01 * 100)}}\n`),
  hueEyestrain: (v01) => settings(` HUE_DEAD_VAL= {${r(v01 * 145)}}\n`),
  hueSmoothing: (v01) => settings(` HUE_SMOOTHING_VAL= {${r(v01 * 20)}}\n`),
  // Placement of Hue lights around the screen.
  // One line per light: h{name}{id}{start %}{end %}{x×1000}{y×1000}, then {w×1000}{h×1000} (size of its picture zone,
  // AmbiVision Open) once a size was chosen
  hueLights: (lights) => settings('HUE_LIGHTS=' + lights.map((l) =>
    `h{${l.name}}{${l.id}}{${r(l.from)}}{${r(l.to)}}{${r((l.x ?? 0) * 1000)}}{${r((l.y ?? 0) * 1000)}}${l.w && l.h ? `{${r(l.w * 1000)}}{${r(l.h * 1000)}}` : ''}\n`).join('')),

  firmwareAutoUpdate: (on) => settings(` FIRMWARE_AUTO_UPDATE={${b(on)}}\n`),
  updateFirmware: () => settings(' UPDATE_FIRMWARE\n'),
  // Update URL (latest.json + signed binary)
  updateUrl: (url) => settings(` UPDATE_URL={${String(url).replace(/[{}\n]/g, '')}}\n`),
  // Bluetooth address of the strip controller (MagicLink). '' forgets it: the device then searches for the
  // controller by itself (it tries the nearby devices until one sends a MagicLink status frame).
  magicLinkAddr: (addr) => {
    const a = normalizeBtAddr(addr);
    if (a == null) throw new Error('Invalid Bluetooth address (expected: AA:BB:CC:DD:EE:FF)');
    return settings(` MAGIC_LINK_ADDR={${a}} \n`);
  },
  // WLED output (ESP32 running WLED, DDP over Wi-Fi) instead of the MagicLink. wled(false) switches back to
  // the MagicLink and keeps the address on the device.
  // `mac` (from the search) identifies the controller: the box follows it when DHCP gives it another address.
  wled: (enabled, addr, mac) => {
    if (!enabled) return settings(' WLED= e{0}\n');
    const a = normalizeIPv4(addr);
    if (!a) throw new Error('Invalid IP address (expected: 192.168.1.50)');
    const m = /^[0-9a-f]{12}$/i.test(mac ?? '') ? ` m{${mac.toLowerCase()}}` : '';
    return settings(` WLED= e{1} a{${a}}${m}\n`);
  },
  // mDNS search for WLED controllers by the box; results in WLED_FOUND
  wledScan: () => settings(' WLED_SCAN={}\n'),
  factoryReset: () => settings(' SET_DEFAULT\n'),
  sendDumpFiles: () => settings(' SEND_DUMP_FILES={}\n'),
  debugOutputsOn: () => settings(' DEBUG_OUTPUTS_ON_NOW\n'),
};

/**
 * Faithful port of the original sortCoordinates()/nearFirst():
 * the point closest to the bottom-left corner (0,480) comes first, then angular sort around the centre.
 */
export function sortTrackingPoints(points) {
  const pts = points.map((p) => ({ x: p.x, y: p.y }));
  const c = { x: pts.reduce((s, p) => s + p.x, 0) / pts.length, y: pts.reduce((s, p) => s + p.y, 0) / pts.length };
  let best = -1;
  let bestD = 9e8;
  pts.forEach((p, i) => {
    const d = Math.hypot(p.x - 0, p.y - 480);
    if (d < bestD) { bestD = d; best = i; }
  });
  if (best > 0) [pts[0], pts[best]] = [pts[best], pts[0]];
  const nearFirst = (a, b) => {
    const ax = a.x - c.x; const bx = b.x - c.x;
    if (ax >= 0 && bx < 0) return 1;
    if (ax < 0 && bx >= 0) return -1;
    if (ax === 0 && bx === 0) {
      if (a.y - c.y >= 0 || b.y - c.y >= 0) return a.y > b.y ? 1 : -1;
      return b.y > a.y ? 1 : -1;
    }
    const det = ax * (b.y - c.y) - bx * (a.y - c.y);
    if (det < 0) return 1;
    if (det > 0) return -1;
    const d1 = ax * ax + (a.y - c.y) ** 2;
    const d2 = bx * bx + (b.y - c.y) ** 2;
    return d1 > d2 ? 1 : -1;
  };
  return pts.sort(nearFirst);
}

/**
 * Position of a Hue light around the screen -> perimeter segment it follows (in %).
 * Port of the original angle computation: angle measured from the bottom of the screen,
 * ±2.5 % segment around it, inverted scale (100 - …).
 */
export function hueRangeFromPosition(px, py, cx, cy, startsFromMiddle = false) {
  const refDx = startsFromMiddle ? -1 : 0;
  let a = ((Math.atan2(1, refDx) - Math.atan2(py - cy, px - cx)) * 180) / 3.14;
  if (a < 0) a += 360;
  const p = a / 3.6;
  return { from: Math.round(100 - Math.min(100, p + 2.5)), to: Math.round(100 - Math.max(0, p - 2.5)) };
}

// Hue picture zones, same maths as firmware/src/hue_zone.h. HUE_TV: the screen in the placement area (0..1)
export const HUE_TV = { x: 110 / 400, y: 70 / 300, w: 180 / 400, h: 104 / 300 };
export const HUE_ZONE = { w: 0.333, h: 0.5, min: 0.1, max: 0.92, edge: 0.04 };
const zoneSize = (v) => Math.max(HUE_ZONE.min, Math.min(HUE_ZONE.max, v));

/**
 * Part of the picture whose average colour a Hue light takes, in shares of the picture. x, y: position of the light in
 * the placement area (0..1); w, h: size chosen by the user (none: default). Always whole inside the picture.
 */
export function hueZoneFromPosition(x, y, w, h) {
  const W = zoneSize(w || HUE_ZONE.w), H = zoneSize(h || HUE_ZONE.h);
  const at = (c, size) => Math.max(HUE_ZONE.edge, Math.min(1 - HUE_ZONE.edge - size, c - size / 2));
  return { x: at((x - HUE_TV.x) / HUE_TV.w, W), y: at((y - HUE_TV.y) / HUE_TV.h, H), w: W, h: H };
}

/** Like the original ConvertNetworkText(): strips surrounding quotes. */
/** SSH password accepted by the box: 8 to 64 printable ASCII characters, no braces. */
export function isValidSshPassword(pw) {
  return typeof pw === 'string' && /^[\x21-\x7a\x7c\x7e]{8,64}$/.test(pw);
}

/** "aa:bb:cc:dd:ee:ff" or "aa-bb-…" (spaces ignored) -> "AA:BB:CC:DD:EE:FF"; '' stays ''; null if invalid. */
export function normalizeBtAddr(s) {
  const t = String(s ?? '').trim().replace(/-/g, ':').toUpperCase();
  if (t === '') return '';
  return /^[0-9A-F]{2}(:[0-9A-F]{2}){5}$/.test(t) ? t : null;
}

/** Strict IPv4 "a.b.c.d" (spaces around ignored) -> the address; null if invalid. */
export function normalizeIPv4(s) {
  const t = String(s ?? '').trim().replace(/,/g, '.'); // phone numeric keypads may only offer a comma
  const m = t.match(/^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/);
  return m && m.slice(1).every((n) => +n <= 255) ? t : null;
}

export function cleanNetText(s) {
  s = String(s ?? '');
  const first = s.substring(0, 1);
  const last = s.substring(s.length - 1);
  if (first === last && s.length > 3 && (first === '"' || first === '“' || first === "'")) {
    return s.substring(1, s.length - 1).trim();
  }
  return s.trim();
}

// --- Parsing received frames ---------------------------------------------------------------------

/** Numbers in braces of a line "KEY= a{1} b{2}" -> [1, 2] */
function nums(line) {
  return (line.match(/\{\d+\}/g) || []).map((t) => Number(t.slice(1, -1)));
}

/** Returns the substring from `key` to the end of the line, or null. */
function lineOf(text, key) {
  const i = text.indexOf(key);
  if (i < 0) return null;
  const j = text.indexOf('\n', i);
  return text.substring(i, j < 0 ? text.length : j);
}

/**
 * Parses a text frame received from the box.
 * Returns { type, name?, version?, state } where state only holds the fields present.
 * type: 'PING' (discovery/presence reply), 'CONFIRMATION', 'REQUESTED_DATA', 'UNKNOWN'.
 */
/**
 * Number of "Ok" acknowledgements in a received text. The device answers each handled command with
 * "AmbiVisionOk\n"; over TCP several answers (and a state) can arrive in one chunk, so they are counted.
 */
export function countAcks(text) {
  return (String(text).match(/AmbiVisionOk\b|^Ok\b/gm) || []).length;
}

export function parsePayload(text) {
  const state = {};
  const pingMatch = text.match(/AmbiVision\(([\w.]+)\)/);
  if (pingMatch) {
    // The ping answer also tells whether the strip controller is joined: "MagicLink(<id>v<firmware>)"
    // or "MagicLink not found" (original firmware and ours)
    const ml = text.match(/MagicLink\((\d+)v(\d+)\)/);
    const magicLink = ml ? { connected: true, id: +ml[1], firmware: +ml[2] }
      : /MagicLink not found/.test(text) ? { connected: false } : null;
    return { type: 'PING', name: pingMatch[1], magicLink, state, raw: text };
  }

  const modes = text.match(/CURRENT_MODES=(\d)(\d)(\d)(\d)/);
  if (modes) {
    state.currentMode = +modes[1];
    state.captureMode = +modes[2];
    state.moodMode = +modes[3];
    state.audioMode = +modes[4];
  }

  const get = (key, fn) => {
    const l = lineOf(text, key);
    if (l != null) {
      const n = nums(l);
      if (n.length) fn(n, l);
    }
  };

  get('LINK_QUALITY', (n) => { state.linkQuality = n[0]; });
  get('MOOD_COLORS', (n) => { state.moodColor = { r: n[0], g: n[1], b: n[2] }; });
  get('CAPTURE_AREAS', (n) => {
    state.captureAreas = { sidesOffset: n[0] / 100, sidesWidth: n[1] / 100, topBottomOffset: n[2] / 100, topBottomWidth: n[3] / 100 };
  });
  get('LEDS_COUNT', (n) => {
    state.ledsCount = { userDefined: !!n[0], left: n[1], top: n[2], right: n[3], bottom: n[4], offset: n[5] ?? 0 };
  });
  get('BRIGHTNESS= l', (n) => {
    const f = (v) => Math.round(v / 5) - 10;
    state.sidesBrightness = { left: f(n[0]), top: f(n[1]), right: f(n[2]), bottom: f(n[3]) };
  });
  get('LEDS_TYPE', (n) => { state.ledsType = n[0] === 1 ? 'RGBW' : 'RGB'; });
  get('WALL_SELECTED_COLOR', (n) => { state.wallColor = n[0]; });
  get('SCALE=', (n) => { state.scale = n.slice(0, 3); });
  get('GAMMAS=', (n) => { state.gammas = n.slice(0, 3); });
  get('OVERALL_BRIGHTNESS', (n) => { state.overallBrightness = n[0]; });
  // Firmware calibration state: "CALIBRATION= a{0|1} s{step} {progress} c{code}".
  get('CALIBRATION=', (n, l) => {
    const step = (l.match(/s\{([^}]*)\}/) || [])[1] || '';
    const w = (l.match(/w\{(\d+)\}/) || [])[1];
    state.calibration = { active: n[0] === 1, step, pct: n[1] ?? 0, code: n[2] ?? 0, waiting: w === '1' };
  });
  // Box-driven calibration: prompt when it waits for the user, last log lines
  { const l = lineOf(text, 'CALIBRATION_ASK='); if (l != null) state.calibrationAsk = (l.match(/\{([^}]*)\}/) || [])[1] || ''; }
  { const l = lineOf(text, 'CALIBRATION_LOG='); if (l != null) state.calibrationLog = ((l.match(/\{([^}]*)\}/) || [])[1] || '').split('|').filter(Boolean); }
  {
    const l = lineOf(text, 'WLED_OUTPUT=');
    const h = l?.match(/\bh\{(\d+)\}/)?.[1];
    if (h != null) state.wledOutput = { hold: +h / 100 };
  }
  {
    const l = lineOf(text, 'LED_SMOOTH=');
    const v = (c) => l?.match(new RegExp(`\\b${c}\\{(\\d+)\\}`))?.[1];
    if (l != null && v('l') != null && v('c') != null) state.ledSmooth = { light: +v('l'), colour: +v('c') };
  }
  {
    // test pattern served by the device: "MIRE= {colour} p{port} a{number of the last change}" (absent: not served)
    const l = lineOf(text, 'MIRE=');
    const m = l?.match(/\{(\d+)\}\s*p\{(\d+)\}(?:\s*a\{(\d+)\})?/);
    if (m) {
      state.mire = { c: +m[1], port: +m[2] };
      if (m[3]) {
        state.mire.seq = +m[3];
        // cast by the web remote of the box; null when it does not run
        const c = lineOf(text, 'CAST=');
        const g = (k) => c.match(new RegExp(`\\b${k}\\{([^}]*)\\}`))?.[1] ?? '';
        state.cast = c && { id: g('d'), name: g('n'), state: g('s'), shown: +g('q') || 0, error: g('e') };
        const f = lineOf(text, 'CAST_FOUND=');
        state.castFound = f && {
          scanning: /\bs\{1\}/.test(f),
          devices: [...f.matchAll(/\bd\{([^}]*)\}/g)].map((x) => { const [id, name, model] = x[1].split('|'); return { id, name, model: model || '' }; }),
        };
      }
    }
  }
  {
    const l = lineOf(text, 'LED_WHITE=');
    const k = l?.match(/\bk\{(\d+)\}/); if (k) state.ledWhite = +k[1];
    const tn = l?.match(/\bt\{(-?\d+)\}/); if (tn) state.ledTint = +tn[1];
    // channel gains (%), on top of the temperature
    const g = (c) => +(l?.match(new RegExp(`\\b${c}\\{(\\d+)\\}`))?.[1] ?? 100);
    if (l != null && /\br\{/.test(l)) state.ledGains = { r: g('r'), g: g('g'), b: g('b') };
  }
  {
    const l = lineOf(text, 'WLED_FOUND=');
    if (l != null) {
      const devices = [...l.matchAll(/\bd\{([^}]*)\}/g)].map((m) => {
        const [ip, name, leds, mac] = m[1].split('|');
        return { ip, name, leds: +leds || 0, mac: mac || '' };
      });
      state.wledFound = { scanning: /\bs\{1\}/.test(l), devices };
    }
  }
  get('ZONE_GAINS=', (n) => { if (n.length >= 12) state.zoneGains = { l: n.slice(0, 3), t: n.slice(3, 6), r: n.slice(6, 9), b: n.slice(9, 12) }; });
  get('TRACKING_POINTS', (n) => {
    if (n.length >= 9) {
      state.trackingPoints = [
        { x: n[1], y: n[2] }, { x: n[3], y: n[4] }, { x: n[5], y: n[6] }, { x: n[7], y: n[8] },
      ];
      state.screenOrientation = ORIENTATIONS[n[0] - 1] ?? ORIENTATIONS[0];
    }
  });
  get('SCREEN_CALIB_STATE=', (n) => { state.calibrationState = n[0]; });
  get('GAIN_SMOOTH=', (n) => { state.gainSmooth = n[0]; });
  const thr = (v) => Math.round(v / 5 - 10);
  get('THRESH_ON=', (n) => { (state.thresholds ??= {}).on = thr(n[0]); });
  get('THRESH_OFF=', (n) => { (state.thresholds ??= {}).off = thr(n[0]); });
  get('THRESH_LIGHT=', (n) => { (state.thresholds ??= {}).enviroment = thr(n[0]); });
  get('CAMERA_EXPERIMENTAL=', (n) => {
    state.cameraSettings = { gainR: n[0] - 100, gainG: n[1] - 100, gainB: n[2] - 100, gainMin: n[3], gainMax: n[4] };
  });
  get('CAMERA_EXPOSURE=', (n) => { state.cameraExposure = n[0]; });
  get('DARK_FLOOR=', (n) => { state.darkFloor = n[0]; });
  get('GAIN_REF=', (n) => { state.gainRef = n[0]; });
  get('DLP_PERIOD=', (n) => { state.dlpPeriod = n[0]; });
  get('CAMERA_HD=', (n) => { state.cameraHd = !!n[0]; });
  get('LENS_DISTORTION=', (n) => {
    state.lensK = (n[0] - 1000) / 1000;
    state.lens = { k: state.lensK, cx: n[1] != null ? n[1] / 10 : 320, cy: n[2] != null ? n[2] / 10 : 240 };
  });
  get('CALIB_DONE=', (n) => { state.calibDone = n[0]; });
  get('MOTION_STANDBY=', (n) => {
    state.motionStandby = { threshold: n[0], idleSeconds: n[1] };
    if (n.length >= 4) Object.assign(state.motionStandby, { adapt: n[2] === 1, margin: n[3] / 10 });
  });
  // Live motion detector: metric, camera noise floor, threshold in use (×100), awake, camera gain
  get('MOTION_LIVE=', (n) => {
    if (n.length >= 5) state.motionLive = { m: n[0] / 100, floor: n[1] / 100, threshold: n[2] / 100, active: n[3] === 1, gain: n[4], at: Date.now() };
  });
  get('NETWORK_PING=', (n) => { state.networkOptions = { pingLocally: !!n[0], pingInternet: !!n[1] }; });
  get('MOOD_SPEED=', (n) => { (state.misc ??= {}).moodSpeed = n[0]; });
  get('NIGHT_LIGHT=', (n) => { (state.misc ??= {}).nightLight = !!n[0]; });
  get('STANDBY_IN_DAYLIGHT=', (n) => { (state.misc ??= {}).workOnlyInNight = !!n[0]; });
  get('APPLY_AUTOMATION_TO_ALL=', (n) => { (state.misc ??= {}).applyAutomationToAll = !!n[0]; });
  get('SWITCH_TO_MOOD=', (n) => { (state.misc ??= {}).switchToMood = !!n[0]; });
  for (const [P, k] of [['GENERAL', 'general'], ['USER', 'user']]) {
    const p = () => ((state.profiles ??= {})[k] ??= {});
    get(`${P}_PR_EYESTRAIN_DEADZONE=`, (n) => { p().eyestrainOrDeadzone = n[0]; });
    get(`${P}_PR_SMOOTHING=`, (n) => { p().smoothing = +(n[0] / 30).toFixed(3); });
    get(`${P}_PR_MIX_RATIO=`, (n) => { p().mixingRatio = n[0] / 100; });
    get(`${P}_PR_FPS=`, (n) => { p().fps = n[0]; });
  }
  get('SYNC_STATS=', (n) => {
    if (n.length >= 5) state.syncStats = { fps: n[0], frameMs: n[1], ageMs: n[2], level: n[3], packetPause: n[4] };
    // c{camera fps}{processing ms ×10}{frame age ms, 0 unknown}{output frames/s}
    if (n.length >= 9) Object.assign(state.syncStats, { camFps: n[5], camProcMs: n[6] / 10, camAgeMs: n[7], outFps: n[8] });
  });
  get('DEBUG_LOG=', (n) => { state.debugLog = { enabled: !!n[0], active: !!(n[1] ?? n[0]) }; });
  get('SSH_ENABLED=', (n) => { (state.ssh ??= {}).enabled = !!n[0]; });
  get('SSH_PASSWORD_SET=', (n) => { (state.ssh ??= {}).passwordSet = !!n[0]; });
  get('SSH_PASSWORD_RESULT=', (n) => { if (n.length >= 2) (state.ssh ??= {}).result = { seq: n[0], code: n[1] }; });
  { const l = lineOf(text, 'WIFI_SEAL='); const m = l && l.match(/\{([0-9a-f]{64})\}/i); if (m) state.wifiSeal = m[1].toLowerCase(); }
  get('FIRMWARE_AUTO_UPDATE=', (n) => { state.updateAutomatically = !!n[0]; });
  get('SCREEN_TYPE=', (n) => { state.screenType = SCREEN_TYPES[n[0]] ?? 'not_specified'; });
  get('HUE_ENABLED=', (n) => { (state.hue ??= {}).enabled = !!n[0]; });
  get('HUE_DEAD_VAL=', (n) => { (state.hue ??= {}).deadzone = +(n[0] / 145).toFixed(3); });
  get('HUE_BRIGHT_VAL=', (n) => { (state.hue ??= {}).brightness = n[0] / 100; });
  get('HUE_SMOOTHING_VAL=', (n) => { (state.hue ??= {}).smoothing = n[0] / 20; });

  const hl = text.indexOf('HUE_LIGHTS=');
  if (hl >= 0) {
    let body = text.substring(hl + 'HUE_LIGHTS='.length);
    const next = body.search(/\n\s*[A-Z][A-Z_]+=/);
    if (next >= 0) body = body.substring(0, next + 1);
    const lights = [];
    for (const line of body.match(/h(.*?)(\n|$)/g) || []) {
      const g = line.match(/\{(.*?)\}/g) || [];
      if (g.length < 4) continue;
      const num = (i) => Number((g[i].match(/\d+/) || [0])[0]);
      const light = { name: g[0].slice(1, -1), id: num(1), from: num(2), to: num(3) };
      if (g.length >= 6) { light.x = num(4) / 1000; light.y = num(5) / 1000; }
      if (g.length >= 8 && num(6) && num(7)) { light.w = num(6) / 1000; light.h = num(7) / 1000; }
      lights.push(light);
    }
    (state.hue ??= {}).lights = lights;
  }

  // Box time: "DEVICE_TIME= {epoch UTC} {time zone} {1 if synced over the Internet}"
  { const l = lineOf(text, 'DEVICE_TIME='); if (l != null) { const g = [...l.matchAll(/\{([^}]*)\}/g)].map((m) => m[1]); if (g.length >= 3) state.deviceTime = { epoch: +g[0], tz: g[1], ntp: g[2] === '1', at: Date.now() }; } }
  // Strip controller: "MAGIC_LINK_WIFI= {0|1}", "MAGIC_LINK_ADDR= {address} s{1}" (s{1}: no address known,
  // the device searches for its controller)
  get('MAGIC_LINK_WIFI=', (n) => { (state.magicLink ??= {}).wifi = n[0] === 1; });
  { const l = lineOf(text, 'MAGIC_LINK_ADDR='); if (l != null) Object.assign(state.magicLink ??= {}, { addr: (l.match(/\{([^}]*)\}/) || [])[1] || '', searching: /\bs\{1\}/.test(l) }); }
  // WLED output: "WLED= e{enabled} a{IPv4} o{answers} n{its LED count} v{its version}" (firmware with WLED only)
  {
    const l = lineOf(text, 'WLED=');
    if (l != null) {
      const g = (k) => (l.match(new RegExp(`\\b${k}\\{([^}]*)\\}`)) || [])[1] ?? '';
      state.wled = { enabled: g('e') === '1', addr: g('a'), online: g('o') === '1', leds: +g('n') || 0, version: g('v') };
    }
  }
  // Matter bridge (runtime/ambi-matter_<n>.mjs): "MATTER= r{running} p{paired} f{fabrics} m{11-digit code} q{QR payload}"
  {
    const l = lineOf(text, 'MATTER=');
    if (l != null) {
      const g = (k) => (l.match(new RegExp(`\\b${k}\\{([^}]*)\\}`)) || [])[1] ?? '';
      state.matter = { running: g('r') === '1', paired: g('p') === '1', fabrics: +g('f') || 0, code: g('m'), qr: g('q') };
    }
  }
  { const l = lineOf(text, 'UPDATE_STATE='); if (l != null) state.updateState = (l.match(/\{([^}]*)\}/) || [])[1] || ''; }
  const net = lineOf(text, 'NETWORK_NAME');
  if (net) {
    const m = net.match(/\{(.*?)\}/);
    if (m) state.networkName = m[1];
  }
  const ver = text.match(/VERSION\s*=?\s*\{?([\w.\-]+)\}?/);
  if (ver) state.version = ver[1];
  { const l = lineOf(text, 'BUILD='); const m = l && l.match(/\{(\d+)\}/); if (m) state.build = +m[1]; }
  if (text.includes('NEED_SYSTEM_TIME')) state.needSystemTime = true;

  if (Object.keys(state).length) return { type: 'REQUESTED_DATA', state, raw: text };
  if (countAcks(text) || /\bOk\b|DONE|CONFIRM/i.test(text)) return { type: 'CONFIRMATION', state, raw: text };
  return { type: 'UNKNOWN', state, raw: text };
}

/** Simple deep merge to aggregate state received over several packets. */
export function mergeState(target, patch) {
  for (const [k, v] of Object.entries(patch)) {
    if (v && typeof v === 'object' && !Array.isArray(v)) {
      target[k] = mergeState(target[k] && typeof target[k] === 'object' ? target[k] : {}, v);
    } else {
      target[k] = v;
    }
  }
  return target;
}

/** Automatic LED split (original recalculateLEDs) for an inverted 16:9 ratio (1.5625). */
export function autoDistributeLeds(total, startsFromMiddle = false) {
  const half = total / 2;
  const tb = half / 1.5625;
  const side = half - tb;
  const res = {
    userDefined: true,
    left: Math.floor(side),
    right: Math.floor(side),
    top: Math.floor(tb),
    bottom: Math.floor(tb),
    offset: 0,
  };
  res.bottom += total - (res.left + res.right + res.top + res.bottom);
  if (startsFromMiddle) res.offset = Math.floor(res.bottom / 2);
  return res;
}
