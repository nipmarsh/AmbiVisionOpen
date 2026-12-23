import {
  MODE, SUBMODE_CAPTURE as SC, SUBMODE_MOOD as SM, SUBMODE_AUDIO as SA,
  WALL_COLORS, ORIENTATIONS, autoDistributeLeds, hueRangeFromPosition, hueZoneFromPosition, HUE_ZONE, sortTrackingPoints, isValidSshPassword, normalizeBtAddr, normalizeIPv4,
} from './protocol.js';
import { curvedEdge, screenMapper, captureBands } from './lens.js';
import { qrSvg } from './qr.js';
import { t, LANG, setLang, applyI18n } from './i18n.js';

applyI18n(document);

// ------------------------------------------------------------------------------------------------
// Utilities
// ------------------------------------------------------------------------------------------------
const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => [...el.querySelectorAll(s)];
const h = (tag, attrs = {}, ...kids) => {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k.startsWith('on')) el.addEventListener(k.slice(2), v);
    else if (k === 'class') el.className = v;
    else if (v !== false && v != null) el.setAttribute(k, v === true ? '' : v);
  }
  for (const k of kids.flat()) if (k != null) el.append(k.nodeType ? k : document.createTextNode(k));
  return el;
};

function toast(msg) {
  const t = $('#toast');
  t.textContent = msg;
  t.classList.add('show');
  clearTimeout(toast.t);
  toast.t = setTimeout(() => t.classList.remove('show'), 2200);
}

// Long job (rule: every job longer than ~1 s shows a progress bar, or a spinner when progress cannot be
// measured): a sticky line above the toasts until end(). The most recent running job is shown.
const jobs = [];
const progressBar = (pct) => h('div', { class: 'upd-bar' }, h('span', { style: `width:${Math.max(0, Math.min(100, pct))}%` }));
function renderJob() {
  const el = $('#job'); const j = jobs[jobs.length - 1];
  el.classList.toggle('show', !!j);
  if (j) el.replaceChildren(...[h('span', { class: 'spin' }, j.text), j.pct == null ? null : progressBar(j.pct)].filter(Boolean));
}
function job(text) {
  const j = { text, pct: null };
  jobs.push(j); renderJob();
  return {
    /** New text and/or progress (0-100; null = spinner only). */
    set(text2, pct = null) { if (text2) j.text = text2; j.pct = pct; renderJob(); },
    /** Ends the job; msg (optional) goes to a toast. */
    end(msg) { const i = jobs.indexOf(j); if (i >= 0) jobs.splice(i, 1); renderJob(); if (msg) toast(msg); },
  };
}
/** true when every frame of a send() answer was acknowledged by the device. */
const confirmed = (r) => !!r && r.acked >= r.expected;

async function api(path, body) {
  const res = await fetch(path, body === undefined ? {} : {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body),
  });
  const data = await res.json().catch(() => ({}));
  if (!res.ok) throw new Error(data.error || res.statusText);
  return data;
}

// --- Every send is confirmed (rule: CLAUDE.md) -------------------------------------------------------------
// The server waits for the device's "Ok" to each command and reads the state back; the sync indicator next to
// the connection pill shows Sending… / ✓ / ✗, and the controls are then redrawn from the state the device
// reports (a second read once the field being edited is released). Resolves { acked, expected } or null.
let syncPending = 0, syncLate = 0;
function syncMark(state) {
  const el = $('#syncState');
  if (!el) return;
  el.dataset.state = state;
  el.textContent = state === 'busy' ? '…' : state === 'ok' ? '✓' : state === 'fail' ? '✗' : '';
  el.title = state === 'busy' ? t('Sending…') : state === 'ok' ? t('Applied by the device') : state === 'fail' ? t('Not confirmed by the device') : '';
  clearTimeout(syncMark.t);
  if (state === 'ok') syncMark.t = setTimeout(() => syncMark(''), 1500);
}
async function send(list) {
  syncPending++;
  syncMark('busy');
  try {
    const r = await api('/api/cmd', list.length === 1 ? list[0] : { batch: list });
    syncPending = Math.max(0, syncPending - 1);
    if (r.acked < r.expected) {
      syncMark('fail');
      toast(status.online ? t('The device did not confirm: setting maybe not applied') : t('Device offline: not applied'));
    } else if (syncPending === 0) syncMark('ok');
    // The state read 0.9 s later may be ignored by a field still being edited: read it again afterwards
    clearTimeout(syncLate);
    syncLate = setTimeout(() => api('/api/refresh', {}).catch(() => {}), 2800);
    return r;
  } catch (e) {
    syncPending = Math.max(0, syncPending - 1);
    syncMark('fail');
    toast(e.message);
    return null;
  }
}
const cmd = (name, ...args) => send([{ name, args }]);
const batch = (...list) => send(list.map(([name, ...args]) => ({ name, args })));

const timers = {};
function debounce(key, fn, ms = 160) {
  clearTimeout(timers[key]);
  timers[key] = setTimeout(fn, ms);
}

// Fields being edited are not overwritten by the state received from the device
const editing = new Map();
const touch = (key) => editing.set(key, Date.now());
const isEditing = (key) => Date.now() - (editing.get(key) || 0) < 2500;

function paintSlider(input) {
  const p = ((input.value - input.min) / (input.max - input.min)) * 100;
  input.style.setProperty('--p', `${p}%`);
}

/**
 * Reusable slider. `ends`: what each side does (left / right); `hint`: explanation.
 * Fine adjustment: − / + buttons, and with the keyboard on the slider as on the value: ← → ↑ ↓ (one step),
 * Shift + arrow (10 steps), Page up/down (10 steps), Home / End (bounds).
 */
function slider({ key, label, min, max, step = 1, fmt = (v) => v, onChange, onInput, ends, hint }) {
  const out = h('output', { tabindex: 0, title: t('Arrow keys to adjust (Shift: ×10)') });
  const input = h('input', { type: 'range', class: 'slider', min, max, step, 'aria-label': label });
  const apply = () => {
    touch(key);
    out.textContent = fmt(+input.value);
    paintSlider(input);
    onInput?.(+input.value);
    debounce(key, () => onChange(+input.value));
  };
  input.addEventListener('input', apply);
  const nudge = (n) => {
    const v = Math.min(max, Math.max(min, +(+input.value + n * step).toFixed(6)));
    if (v === +input.value) return;
    input.value = v;
    apply();
  };
  const STEPS = { ArrowRight: 1, ArrowUp: 1, ArrowLeft: -1, ArrowDown: -1 };
  const onKey = (e) => {
    if (input.disabled) return;
    let n = null;
    if (e.key in STEPS) n = STEPS[e.key] * (e.shiftKey ? 10 : 1);
    else if (e.key === 'PageUp') n = 10;
    else if (e.key === 'PageDown') n = -10;
    else if (e.key === 'Home') n = -1e9;
    else if (e.key === 'End') n = 1e9;
    if (n === null) return;
    e.preventDefault();
    nudge(n);
  };
  input.addEventListener('keydown', onKey);
  out.addEventListener('keydown', onKey);
  const btn = (n, txt, aria) => h('button', { type: 'button', class: 'nudge', 'aria-label': aria, onclick: () => nudge(n) }, txt);
  const el = h('div', { class: 'ctl' },
    h('div', { class: 'row-title' }, h('span', {}, label), h('span', { class: 'val' }, btn(-1, '−', t('Decrease')), out, btn(1, '+', t('Increase')))),
    // legends ABOVE the slider: below, they were read as those of the next slider
    ends ? h('div', { class: 'ends' }, h('span', {}, ends[0]), h('span', {}, ends[1])) : null,
    input,
    hint ? h('p', { class: 'hint ctl-hint' }, hint) : null);
  return {
    el,
    input,
    key,
    set(v, force = false) {
      if (v == null || (!force && isEditing(key))) return;
      input.value = v;
      out.textContent = fmt(+v);
      paintSlider(input);
    },
    disable(d) { input.disabled = d; el.classList.toggle('disabled', d); },
  };
}

/** Reusable switch. */
function toggle({ key, label, hint, onChange }) {
  const input = h('input', { type: 'checkbox' });
  input.addEventListener('change', () => { touch(key); onChange(input.checked); });
  const el = h('label', { class: 'toggle' },
    h('span', {}, label, hint ? h('small', {}, hint) : null),
    h('span', { class: 'switch' }, input, h('i')));
  return { el, set(v, force = false) { if (v != null && (force || !isEditing(key))) input.checked = !!v; } };
}

function segmented(root, onPick) {
  $$('button', root).forEach((b) => b.addEventListener('click', () => {
    $$('button', root).forEach((x) => x.classList.toggle('active', x === b));
    onPick(b.dataset.v ?? b.dataset.mode, b);
  }));
  return (v) => $$('button', root).forEach((x) => x.classList.toggle('active', String(x.dataset.v ?? x.dataset.mode) === String(v)));
}

const pct = (v) => `${Math.round(v * 100)} %`;
const signed = (v) => (v > 0 ? `+${v}` : `${v}`);

// ------------------------------------------------------------------------------------------------
// Local model (defaults, overwritten by the device state)
// ------------------------------------------------------------------------------------------------
const S = {
  currentMode: MODE.CAPTURE, captureMode: 1, moodMode: 2, audioMode: 1, lastOnMode: MODE.CAPTURE,
  overallBrightness: 100,
  moodColor: { r: 255, g: 255, b: 255 },
  ledsType: null, // unknown until read back from the device (a wrong type breaks the WHOLE strip)
  ledsCount: { userDefined: false, left: 10, top: 20, right: 10, bottom: 20, offset: 0 },
  sidesBrightness: { left: 0, right: 0, top: 0, bottom: 0 },
  wallColor: 0,
  screenType: 'not_specified',
  screenOrientation: '0 deg',
  trackingPoints: [{ x: 10, y: 460 }, { x: 10, y: 10 }, { x: 620, y: 10 }, { x: 620, y: 460 }],
  captureAreas: { sidesOffset: 0, sidesWidth: 0.1, topBottomOffset: 0, topBottomWidth: 0.1 },
  cameraSettings: { gainMin: 5, gainMax: 250, gainR: 1, gainG: 1, gainB: 1 },
  gainSmooth: 0,
  profiles: {
    general: { eyestrainOrDeadzone: 125, mixingRatio: 0.5, smoothing: 0.2, fps: 30 },
    user: { eyestrainOrDeadzone: 110, mixingRatio: 0.5, smoothing: 0.3, fps: 50 },
  },
  thresholds: { on: 0, off: 0, enviroment: 0 },
  motionStandby: { threshold: 4, idleSeconds: 60, adapt: true, margin: 1.5 },
  lens: { k: 0, cx: 320, cy: 240 }, // objectif (lens.js) : k = 0 -> aucune correction ; centre optique
  cameraHd: true,
  misc: { moodSpeed: 0, nightLight: true, workOnlyInNight: true, applyAutomationToAll: false, switchToMood: false },
  networkOptions: { pingLocally: true, pingInternet: true },
  hue: { enabled: false, brightness: 0.1, smoothing: 0.2, deadzone: 0.5 },
  updateAutomatically: false,
};
let status = { online: false, devices: [], ip: null };
let stateVersion = -1;
const MODE_KEYS = ['currentMode', 'captureMode', 'moodMode', 'audioMode', 'moodColor'];
let profileSel = 'general';

function merge(t, p) {
  for (const [k, v] of Object.entries(p)) {
    if (v && typeof v === 'object' && !Array.isArray(v)) t[k] = merge(t[k] && typeof t[k] === 'object' ? t[k] : {}, v);
    else t[k] = v;
  }
  return t;
}

// ------------------------------------------------------------------------------------------------
// Navigation
// ------------------------------------------------------------------------------------------------
function go(view) {
  $$('.view').forEach((v) => v.classList.toggle('active', v.id === `view-${view}`));
  $$('.tabbar button').forEach((b) => b.classList.toggle('active', b.dataset.go === view));
  window.scrollTo({ top: 0 });
  history.replaceState(null, '', `#${view}`);
}
$$('[data-go]').forEach((b) => b.addEventListener('click', () => go(b.dataset.go)));
if (location.hash) go(location.hash.slice(1));

// ------------------------------------------------------------------------------------------------
// Home: power, modes, sub-modes, colour, brightness
// ------------------------------------------------------------------------------------------------
const SUBMODES = {
  // capture: a single style, the profile sets it (the device folded the former styles into it)
  [MODE.CAPTURE]: [],
  [MODE.MOOD]: [
    [SM.MANUAL, t('Manual')], [SM.DISCO, 'Disco'], [SM.RAINBOW, t('Rainbow')], [SM.NATURE, 'Nature'], [SM.RELAX, 'Relax'],
  ],
  [MODE.AUDIO]: [
    [SA.LEVEL_BINS, t('Levels')], [SA.MIXED_BINS, t('Mixed')], [SA.LAMP, t('Lamp')], [SA.STROBO, t('Strobe')], [SA.FREQ_BINS, t('Frequencies')],
  ],
};
const MODE_NAMES = { 1: t('Screen'), 2: t('Ambience'), 3: t('Music'), 4: t('Off') };
const subKey = { 1: 'captureMode', 2: 'moodMode', 3: 'audioMode' };

for (const m of [2, 3]) {
  const box = $(`#sub-${m}`);
  for (const [val, label] of SUBMODES[m]) {
    box.append(h('button', {
      'data-v': val,
      onclick: () => {
        touch('mode');
        S[subKey[m]] = val;
        if (S.currentMode !== m) { S.currentMode = m; batch(['setMode', m], ['setSubmode', val]); } else cmd('setSubmode', val);
        renderHome();
      },
    }, label));
  }
}

$$('#modeTabs button').forEach((b) => b.addEventListener('click', () => {
  const m = +b.dataset.mode;
  touch('mode');
  S.currentMode = m;
  S.lastOnMode = m;
  batch(['setMode', m], ['setSubmode', S[subKey[m]]]);
  renderHome();
}));

$('#powerBtn').addEventListener('click', () => {
  touch('mode');
  if (S.currentMode === MODE.TURN_OFF) {
    const m = S.lastOnMode || MODE.CAPTURE;
    S.currentMode = m;
    batch(['setMode', m], ['setSubmode', S[subKey[m]]]);
  } else {
    S.lastOnMode = S.currentMode;
    S.currentMode = MODE.TURN_OFF;
    cmd('turnOff');
  }
  renderHome();
});

const bright = $('#bright');
bright.addEventListener('input', () => {
  touch('bright');
  $('#brightOut').textContent = `${bright.value} %`;
  paintSlider(bright);
  debounce('bright', () => { userSnap.brightness = +bright.value || userSnap.brightness; cmd('overallBrightness', +bright.value); });
});

const moodSpeed = $('#moodSpeed');
moodSpeed.max = 200;
moodSpeed.addEventListener('input', () => {
  touch('moodSpeed');
  $('#moodSpeedOut').textContent = moodSpeed.value;
  paintSlider(moodSpeed);
  debounce('moodSpeed', () => cmd('moodSpeed', +moodSpeed.value));
});

// Colour wheel (hue/saturation, brightness handled by the main slider)
const wheel = $('#wheel');
(function drawWheel() {
  const ctx = wheel.getContext('2d');
  const { width: W } = wheel;
  const R = W / 2;
  const img = ctx.createImageData(W, W);
  for (let y = 0; y < W; y++) {
    for (let x = 0; x < W; x++) {
      const dx = x - R; const dy = y - R; const d = Math.hypot(dx, dy);
      const i = (y * W + x) * 4;
      if (d > R) { img.data[i + 3] = 0; continue; }
      const [r, g, b] = hsv2rgb(((Math.atan2(dy, dx) * 180) / Math.PI + 360) % 360, d / R, 1);
      img.data.set([r, g, b, d > R - 1.5 ? 140 : 255], i);
    }
  }
  ctx.putImageData(img, 0, 0);
}());
function hsv2rgb(hh, s, v) {
  const f = (n) => { const k = (n + hh / 60) % 6; return v - v * s * Math.max(0, Math.min(k, 4 - k, 1)); };
  return [f(5), f(3), f(1)].map((x) => Math.round(x * 255));
}
function pickColor(ev) {
  const rect = wheel.getBoundingClientRect();
  const x = (ev.clientX - rect.left) / rect.width - 0.5;
  const y = (ev.clientY - rect.top) / rect.height - 0.5;
  const d = Math.min(1, Math.hypot(x, y) * 2);
  const [r, g, b] = hsv2rgb(((Math.atan2(y, x) * 180) / Math.PI + 360) % 360, d, 1);
  setManualColor({ r, g, b });
}
function setManualColor(c) {
  S.moodColor = c;
  touch('color');
  touch('mode');
  renderColor();
  debounce('color', () => cmd('setColor', c), 90);
}
wheel.addEventListener('pointerdown', (e) => { wheel.setPointerCapture(e.pointerId); pickColor(e); });
wheel.addEventListener('pointermove', (e) => { if (e.buttons) pickColor(e); });
const PRESETS = ['#ffffff', '#ffd9a0', '#ff9a3c', '#ff3b30', '#ff2d95', '#af52de', '#5e5ce6', '#0a84ff', '#30d5c8', '#34c759', '#d4ff3a', '#ffcc00'];
for (const hex of PRESETS) {
  $('#colorSwatches').append(h('button', {
    style: `background:${hex}`, 'aria-label': hex,
    onclick: () => setManualColor({ r: parseInt(hex.slice(1, 3), 16), g: parseInt(hex.slice(3, 5), 16), b: parseInt(hex.slice(5, 7), 16) }),
  }));
}

function renderColor() {
  const { r, g, b } = S.moodColor;
  $('#colorOut').textContent = `${t('RGB')} ${r} · ${g} · ${b}`;
}

function liveColor() {
  if (S.currentMode === MODE.MOOD && S.moodMode === SM.MANUAL) return S.moodColor;
  return { 1: { r: 46, g: 181, b: 205 }, 2: { r: 255, g: 120, b: 60 }, 3: { r: 160, g: 90, b: 255 } }[S.currentMode] || { r: 46, g: 181, b: 205 };
}

function renderHome() {
  const off = S.currentMode === MODE.TURN_OFF;
  document.body.classList.toggle('off', off);
  const c = liveColor();
  document.documentElement.style.setProperty('--live', `${c.r}, ${c.g}, ${c.b}`);
  $('#modeLabel').textContent = MODE_NAMES[S.currentMode] || '—';
  const sub = SUBMODES[S.currentMode]?.find(([v]) => v === S[subKey[S.currentMode]]);
  $('#subLabel').textContent = off ? t('Tap to switch on again') : (sub ? sub[1] : '');
  $$('#modeTabs button').forEach((b) => b.classList.toggle('active', +b.dataset.mode === S.currentMode));
  const shown = off ? S.lastOnMode : S.currentMode;
  $$('.submodes').forEach((el) => el.classList.toggle('show', +el.dataset.for === shown));
  for (const m of [2, 3]) $$(`#sub-${m} button`).forEach((b) => b.classList.toggle('active', +b.dataset.v === S[subKey[m]]));
  $('#manualColor').classList.toggle('show', S.moodMode === SM.MANUAL);
  if (!isEditing('bright')) {
    bright.value = S.overallBrightness;
    $('#brightOut').textContent = `${S.overallBrightness} %`;
    paintSlider(bright);
  }
  if (!isEditing('moodSpeed')) {
    moodSpeed.value = S.misc.moodSpeed ?? 0;
    $('#moodSpeedOut').textContent = moodSpeed.value;
    paintSlider(moodSpeed);
  }
  renderColor();
}

// ------------------------------------------------------------------------------------------------
// LED
// ------------------------------------------------------------------------------------------------
const setLedsType = segmented($('#ledsType'), (v) => { S.ledsType = v; touch('ledsType'); });
let ledStartMiddle = false;
const setLedStart = segmented($('#ledStart'), (v) => { ledStartMiddle = v === 'middle'; });
setLedStart('left');
const ledInputs = ['left', 'top', 'right', 'bottom', 'offset'].map((k) => $(`#led-${k}`));
ledInputs.forEach((i) => i.addEventListener('input', () => { touch('leds'); renderLedTotal(); }));
function readLeds() {
  const [left, top, right, bottom, offset] = ledInputs.map((i) => Math.max(0, +i.value || 0));
  return { userDefined: true, left, top, right, bottom, offset };
}
function renderLedTotal() {
  const l = readLeds();
  const total = l.left + l.top + l.right + l.bottom;
  $('#ledTotalOut').textContent = `${total} LED`;
  // "Auto-distribute a total" starts from the current number of LEDs (not while it is being typed)
  if (document.activeElement !== $('#led-total')) $('#led-total').value = total || '';
}
$('#ledAuto').addEventListener('click', () => {
  const total = +$('#led-total').value;
  if (!total) return toast(t('Enter the total number of LEDs'));
  const d = autoDistributeLeds(total, ledStartMiddle);
  ['left', 'top', 'right', 'bottom', 'offset'].forEach((k, i) => { ledInputs[i].value = d[k]; });
  touch('leds');
  renderLedTotal();
});
$('#ledApply').addEventListener('click', async () => {
  // LED type: the only setting that, when wrong, breaks the whole strip (RGBW on an RGB strip = 4 bytes
  // per LED instead of 3: colours and positions shifted everywhere). Always confirm a change against the
  // value read back from the device.
  if (!boxLedsType || !S.ledsType) { toast(t('Device settings not read yet: wait for the connection, then try again.')); return; }
  if (S.ledsType !== boxLedsType && !confirm(t('The device is set to {from}. Switch to {to}?\n\nIf this is not the real type of your strip, every colour and position will be wrong.', { from: boxLedsType, to: S.ledsType }))) {
    S.ledsType = boxLedsType; setLedsType(boxLedsType);
    return;
  }
  const l = readLeds();
  // Ceiling of the output in use (the device ignores a larger layout): MagicLink 511, WLED 2048
  const max = S.wled?.enabled ? 2048 : 511;
  if (l.left + l.top + l.right + l.bottom > max) {
    toast(t('At most {n} LEDs with {out}', { n: max, out: S.wled?.enabled ? 'WLED' : 'MagicLink' }));
    return;
  }
  S.ledsCount = l;
  // Our firmware (it reports a build) reconfigures the strip live: no need to switch off. The original
  // app switched the device off first (original firmware); there it is switched back to its mode after.
  if (S.build != null) {
    if (confirmed(await batch(['ledsType', S.ledsType], ['ledsCount', l]))) toast(t('LED configuration applied by the device'));
    return;
  }
  const mode = S.currentMode;
  touch('mode');
  const steps = [['turnOff'], ['ledsType', S.ledsType], ['ledsCount', l]];
  if (mode && mode !== MODE.TURN_OFF) steps.push(['setMode', mode]);
  else S.currentMode = MODE.TURN_OFF;
  if (confirmed(await batch(...steps))) toast(t('LED configuration applied by the device'));
  renderHome();
});

const sideSliders = {};
for (const [k, label] of [['top', t('Top')], ['left', t('Left')], ['right', t('Right')], ['bottom', t('Bottom')]]) {
  sideSliders[k] = slider({
    key: `side-${k}`, label, min: -10, max: 10, fmt: signed, ends: [t('− darker'), t('brighter +')],
    onChange: (v) => { S.sidesBrightness[k] = v; cmd('sidesBrightness', S.sidesBrightness); },
  });
  $('#sides').append(sideSliders[k].el);
}

// Output gamma of the strip (GAMMAS): a base value (1.50 chosen by eye, set on the box), plus the per-channel
// offsets of the wall colour
// (WALL_COLORS gammas are around 100 = linear: their difference to 100 is the wall's tint correction)
const wallOffsets = (id) => (WALL_COLORS[id]?.gammas ?? [100, 100, 100]).map((g) => g - 100);
const gammaBase = () => {
  if (!S.gammas) return null;
  const o = wallOffsets(S.wallColor);
  return Math.round((S.gammas.reduce((a, g, i) => a + g - o[i], 0) / 3) / 5) * 5;
};
const gammasFor = (base, wall) => wallOffsets(wall).map((o) => Math.max(10, Math.min(400, base + o)));

// White balance of the WLED strip (LED_WHITE, firmware with it only), set by eye on a white strip
const whiteSlider = slider({
  key: 'white-k', label: t('White balance (colour temperature)'), min: 2000, max: 8000, step: 100, fmt: (v) => `${v} K`,
  ends: [t('− warmer (less blue)'), t('colder +')],
  hint: t('6600 K changes nothing. Lower it for a warmer white.'),
  onChange: (v) => { S.ledWhite = v; cmd('ledWhite', v, S.ledTint ?? 0); },
});
// Tint: the green-magenta axis that the temperature (warm-cold) does not cover: a coloured wall
const tintSlider = slider({
  key: 'white-t', label: t('Tint (coloured wall)'), min: -50, max: 50, step: 1,
  fmt: (v) => (v === 0 ? t('neutral') : v > 0 ? t('pinker +{v}', { v }) : t('greener {v}', { v })),
  ends: [t('− greener (for a pink wall)'), t('pinker (for a green wall) +')],
  hint: t('0 changes nothing. For a wall that is not white: a green or blue-green wall makes the light green, move right; a pink or red wall makes it pink, move left.'),
  onChange: (v) => { S.ledTint = v; cmd('ledWhite', S.ledWhite ?? 6600, v); },
});
$('#whiteSliders').append(whiteSlider.el, tintSlider.el);
// "Show white": Ambience, manual colour white; "Stop" puts back the mode, ambience style and colour of before
let whiteShow = null; // state saved while the strip shows white
$('#showWhite').addEventListener('click', async () => {
  touch('mode'); touch('color');
  if (!whiteShow) {
    const saved = { mode: S.currentMode, moodMode: S.moodMode, color: { ...S.moodColor } };
    const r = await batch(['setMode', MODE.MOOD], ['setSubmode', SM.MANUAL], ['setColor', { r: 255, g: 255, b: 255 }]);
    if (!confirmed(r)) return;
    whiteShow = saved;
    Object.assign(S, { currentMode: MODE.MOOD, moodMode: SM.MANUAL, moodColor: { r: 255, g: 255, b: 255 } });
  } else {
    const w = whiteShow;
    const steps = [['setColor', w.color], ['setSubmode', w.moodMode]];
    if (w.mode !== MODE.MOOD) steps.push(['setMode', w.mode], ...(w.mode !== MODE.TURN_OFF ? [['setSubmode', S[subKey[w.mode]]]] : []));
    const r = await batch(...steps);
    if (!confirmed(r)) return;
    whiteShow = null;
    Object.assign(S, { currentMode: w.mode, moodMode: w.moodMode, moodColor: w.color });
  }
  renderWhite();
  renderHome();
});
function renderWhite() {
  // WLED strip only (the MagicLink strip keeps the shaping of its controller)
  $('#whiteCard').hidden = S.ledWhite == null || !S.wled?.enabled;
  whiteSlider.set(S.ledWhite);
  tintSlider.el.hidden = S.ledTint == null; // firmware without it
  if (S.ledTint != null) tintSlider.set(S.ledTint);
  const g = S.ledGains;
  $('#stripGains').textContent = g && (g.r !== 100 || g.g !== 100 || g.b !== 100)
    ? t('Channel gains: red {r} % · green {g} % · blue {b} %', g) : '';
  $('#showWhite').textContent = whiteShow ? t('Stop showing white (back to the previous mode)') : t('Show white on the strip');
  $('#showWhite').classList.toggle('primary', !!whiteShow);
}

// Screen / strip comparison by eye: the test pattern on the projector follows these buttons (mire.html?follow=1,
// served by the server); shown once the camera calibration has measured the per-side tint (ZONE_GAINS)
const MIRE_TIPS = {
  5: 'Grey: the strip should look as neutral as the screen, on every side.',
  0: 'White: the strip should look as white as the screen, on every side.',
  2: 'Red: the strip should be as deep a red as the screen, not orange or pink.',
  10: 'Orange: the strip should be as orange as the screen, not yellower.',
  11: 'Skin tone: the strip should match the screen, neither greener nor yellower.',
  1: 'Black: the strip should go dark.',
};
let mireInfo = null;
async function loadMireInfo() {
  try { mireInfo = await api('/api/mire'); } catch { mireInfo = { follow: false }; }
  if (mireInfo.follow === undefined) mireInfo.follow = false;
  renderCompare();
}
// Firmware that serves the pattern itself (MIRE= p{port}): the projector opens the device, from every remote (the
// phone app has no server); otherwise the remote's own server serves it (GET/POST /api/mire)
// On the box itself the device is 127.0.0.1: the address to show is the one the server gives
const boxAddress = (s = status) => s.address || s.ip;
// The name the box announces on the network (mDNS). Only a box whose web remote runs has it (CAST= is in its state),
// and two boxes would both claim it: the IP address is shown instead
const BOX_NAME = 'ambivision.local';
const boxNamed = (s = status) => !!(s.onBox || S.cast) && new Set((s.devices || []).map((d) => d.name)).size < 2;
const boxHost = (s = status) => (boxNamed(s) ? BOX_NAME : boxAddress(s));
/** Name and IP address, for information: the IP address is still what SSH or a router page may need. */
const boxLabel = (s = status) => (boxNamed(s) && boxAddress(s) ? `${BOX_NAME} (${boxAddress(s)})` : boxAddress(s));
const boxMire = () => !!(S.mire?.port && status.ip);
const mireFollows = () => boxMire() || !!mireInfo?.follow;
/** Sets the colour of the pattern on the projector (the device's acknowledgement when it serves it). */
const setMire = (c) => (boxMire() ? cmd('mire', c) : api('/api/mire', { c }).catch(() => { /* changed by hand */ }));
const mireUrl = (host = boxHost()) => {
  if (boxMire()) return `http://${host}${S.mire.port === 80 ? '' : `:${S.mire.port}`}/`;
  const local = /^(localhost|127\.|\[::1\])/.test(location.hostname);
  const own = local && mireInfo?.hosts?.length ? `${mireInfo.hosts[0]}:${mireInfo.port}` : location.host;
  return `${location.protocol}//${own}${location.pathname.replace(/[^/]*$/, '')}mire.html?follow=1`;
};
/** The same page by IP address, for a projector or TV whose browser does not know .local names; nothing if not needed. */
const mireByIp = () => (boxMire() && boxNamed() && boxAddress() ? [t(' (or {url})', { url: mireUrl(boxAddress()) })] : []);
// --- The pattern on a Cast device, shown by the web remote of the box (CAST=): asked for with MIRE_WANT=, which expires
// after 2 min. A failure falls back on the page opened by hand, until the next calibration or comparison.
const CAST_ERRORS = {
  notfound: '{n} was not found on the network: is it on?',
  refused: '{n} refused to show the test pattern.',
  taken: 'Something else was started on {n}: the test pattern was closed.',
};
let castOff = false;    // failed: shown by hand for now
let castWanted = false; // asked for by this page: renewed and closed by calibrationRun
let castTurn = 0;
let castAt = 0;         // last colour asked for: the renewals stop CAST_KEEP_MS later (a page left open)
const CAST_KEEP_MS = 600000;
const castShown = () => S.cast?.state === 'shown' && S.cast.shown === S.mire.seq;
const casting = () => !!(boxMire() && S.cast?.id && !castOff);
/** Shows colour c and waits until the Cast device confirms it. Resolves undefined, or the reason of the failure. */
async function castMire(c) {
  const turn = ++castTurn, before = S.mire.seq, n = S.cast.name;
  castWanted = true; castAt = Date.now();
  let why = '';
  // taken: the device belongs to someone else until a new request
  const again = S.cast.state === 'taken' ? [['mireWant', false]] : [];
  if (confirmed(await batch(...again, ['mire', c], ['mireWant', true]))) {
    for (const until = Date.now() + 45000; Date.now() < until; await sleep(300)) { // search, start and first picture included
      const fresh = await readState();
      if (turn !== castTurn) return undefined; // another colour was asked for meanwhile
      if (!S.cast?.id) break;
      if (!fresh || S.mire.seq === before) continue; // state from before the request
      if (castShown()) {
        await sleep(1500); // fade of the receiver, then the latency of the screen
        return undefined;
      }
      if (S.cast.state === 'failed' || S.cast.state === 'taken') { why = S.cast.error; break; }
    }
  }
  castOff = true;
  closeCast();
  return t(CAST_ERRORS[why] || '{n} does not answer.', { n });
}
function closeCast() {
  castWanted = false;
  return cmd('mireWant', false);
}
$('#mireClose').addEventListener('click', async () => { castTurn++; if (confirmed(await closeCast())) toast(t('Test pattern closed')); });

function renderCast() {
  $('#castCard').hidden = !S.cast; // only a box whose web remote runs can do it
  if (!S.cast) return;
  const scanning = !!S.castFound?.scanning;
  $('#scanCast').disabled = scanning;
  const list = [{ id: '', label: t('Off (opened by hand)') }];
  if (S.cast.id) list.push({ id: S.cast.id, label: S.cast.name });
  for (const d of S.castFound?.devices || []) {
    const label = [d.name, d.model].filter(Boolean).join(' · ');
    const known = d.id && list.find((x) => x.id === d.id);
    if (known) known.label = label; else list.push({ id: d.id, label });
  }
  $('#castFound').replaceChildren(...list.map((d) => h('button', {
    class: `btn wide${S.cast.id === d.id ? ' active' : ''}`, onclick: () => setCastDevice(d.id, d.label),
  }, d.label)));
}
async function setCastDevice(id, label) {
  const j = job(t('Setting the device of the test pattern…'));
  if (!confirmed(await cmd('castDevice', id))) return j.end();
  const until = Date.now() + 10000; // the web remote of the box reads it every second
  do { await sleep(500); await readState(); } while (S.cast?.id !== id && Date.now() < until);
  if (S.cast?.id !== id) return j.end(t('The device did not report the change: check it in a moment'));
  castOff = false;
  j.end(id ? t('Test pattern shown on: {n}', { n: label }) : t('Test pattern opened by hand'));
}
$('#scanCast').addEventListener('click', async () => {
  const j = job(t('Searching for Cast devices…'));
  if (!confirmed(await cmd('castScan'))) return j.end();
  const until = Date.now() + 15000;
  do { await sleep(1000); await readState(); } while (S.castFound?.scanning !== false && Date.now() < until);
  if (S.castFound?.scanning !== false) return j.end(t('The search did not finish: try again'));
  const n = S.castFound.devices.length;
  j.end(n ? t('{n} Cast device(s) with a screen found: tap the one you watch films on', { n }) : t('No Cast device with a screen found: is it on and on the same network as the box?'));
});

const setMirePick = segmented($('#mirePick'), async (v) => {
  $('#mireTip').textContent = t(MIRE_TIPS[v]);
  if (S.cast?.id) {
    castOff = false;
    const j = job(t('Showing the test pattern on {n}…', { n: S.cast.name }));
    j.end(await castMire(Number(v)));
  } else await setMire(Number(v));
  if (S.currentMode !== MODE.CAPTURE) { const r = await cmd('setMode', MODE.CAPTURE); if (confirmed(r)) S.currentMode = MODE.CAPTURE; }
});
function renderCompare() {
  $('#compareCard').hidden = !S.zoneGains;
  if (!S.zoneGains) return;
  if (!mireInfo && !boxMire()) { loadMireInfo(); return; }
  $('#mireClose').hidden = !['starting', 'shown'].includes(S.cast?.state) || calibrating > 0;
  if (casting()) {
    $('#mireLink').replaceChildren(t('The buttons below show the pattern on {n}. It closes by itself after 2 minutes.', { n: S.cast.name }));
    return;
  }
  const url = mireFollows() ? mireUrl() : 'mire.html';
  const link = h('a', { href: url, target: '_blank', rel: 'noopener' }, mireFollows() ? url : t('test pattern'));
  $('#mireLink').replaceChildren(...(mireFollows()
    ? [t('On the projector, open '), link, ...mireByIp(), t(': it follows the buttons below.')]
    : [t('Open the '), link, t(' on the projector and change its colour there (tap, or ← →).')]));
}

function renderLeds() {
  renderCast();
  renderWhite();
  renderCompare();
  if (!isEditing('ledsType')) setLedsType(S.ledsType);
  if (!isEditing('leds')) {
    const l = S.ledsCount;
    ['left', 'top', 'right', 'bottom', 'offset'].forEach((k, i) => { ledInputs[i].value = l[k] ?? 0; });
    renderLedTotal();
  }
  for (const k of Object.keys(sideSliders)) sideSliders[k].set(S.sidesBrightness[k]);
}

// ------------------------------------------------------------------------------------------------
// Capture
// ------------------------------------------------------------------------------------------------
// Screen type (LCD / OLED / projector): removed from the UI. The original app mostly used it to send
// predefined camera gains per technology; the automatic calibration replaces them with values measured
// on the real screen. (Command kept in protocol.js.)

const track = $('#track');
const NS = 'http://www.w3.org/2000/svg';
const sv = (tag, attrs) => { const e = document.createElementNS(NS, tag); for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, v); return e; };
let dragIdx = -1;
let photoUrl = null;     // last camera photo (object URL)
let areasView = null; // preview of the capture zones (created with the sliders)
let photoDims = { w: 640, h: 480 }; // size of that photo (1280×720: 16:9 band of the 640×480 frame)
/**
 * Corner marker: translucent white circle (finger grab area) + thin cross whose centre is the exact point;
 * the cross has a dark outline to stay readable on the white screen as on the wall.
 */
function marker(p, cls, i) {
  const g = sv('g', { class: cls, transform: `translate(${p.x} ${p.y})` });
  if (i !== undefined) g.setAttribute('data-i', i);
  const arm = 13; const gap = 3;
  const cross = `M${-arm} 0H${-gap}M${gap} 0H${arm}M0 ${-arm}V${-gap}M0 ${gap}V${arm}`;
  g.append(
    sv('circle', { r: 18, class: 'ring' }),
    sv('path', { d: cross, class: 'halo' }),
    sv('path', { d: cross, class: 'cross' }),
  );
  return g;
}
// FISHEYE: the screen edges are curved on the photo; the quadrilateral is drawn the way the device follows it
// (straight edges in reality, distorted again by the lens)
const quadPath = (q, k) => `M${q.map((p, i) => curvedEdge(p, q[(i + 1) % 4], k).map((c) => `${c.x.toFixed(1)},${c.y.toFixed(1)}`).join(' L')).join(' L')}Z`;
/** Real screen corners [bottom-left, top-left, top-right, bottom-right], orientation applied (like the firmware). */
function realCorners() {
  const img = sortTrackingPoints(S.trackingPoints);
  const rot = Math.max(0, ORIENTATIONS.indexOf(S.screenOrientation));
  return [0, 1, 2, 3].map((i) => img[(i + rot) % 4]);
}
/** Capture zones as the device reads them: curved by the lens, on the photo. */
function drawBands(svg, cls) {
  const m = screenMapper(realCorners(), S.lens);
  const bands = captureBands(S.captureAreas || {});
  for (const [side, [u0, v0, u1, v1]] of Object.entries(bands)) {
    const pts = []; const N = 12;
    for (let i = 0; i < N; i++) pts.push(m(u0 + ((u1 - u0) * i) / N, v0));
    for (let i = 0; i < N; i++) pts.push(m(u1, v0 + ((v1 - v0) * i) / N));
    for (let i = 0; i < N; i++) pts.push(m(u1 - ((u1 - u0) * i) / N, v1));
    for (let i = 0; i < N; i++) pts.push(m(u0, v1 - ((v1 - v0) * i) / N));
    svg.append(sv('path', { d: `M${pts.map((p) => `${p.x.toFixed(1)},${p.y.toFixed(1)}`).join(' L')}Z`, class: `${cls} ${side}` }));
  }
}
// the photo takes its real place in the 640×480 frame (1280×720: rows 60 to 420)
function photoImage() {
  const ph = (640 * photoDims.h) / photoDims.w;
  return sv('image', { href: photoUrl, x: 0, y: (480 - ph) / 2, width: 640, height: ph, preserveAspectRatio: 'none', class: 'photo' });
}
function renderTrack() {
  renderAreasView();
  track.replaceChildren();
  if (photoUrl) track.append(photoImage());
  for (let x = 80; x < 640; x += 80) track.append(sv('line', { x1: x, y1: 0, x2: x, y2: 480, class: 'grid' }));
  for (let y = 80; y < 480; y += 80) track.append(sv('line', { x1: 0, y1: y, x2: 640, y2: y, class: 'grid' }));
  const pts = S.trackingPoints;
  track.append(sv('path', { d: quadPath(pts, S.lens), class: 'quad' }));
  drawBands(track, 'band faint');
  pts.forEach((p, i) => {
    track.append(marker(p, 'marker', i));
    const t = sv('text', { x: p.x + (p.x > 320 ? -40 : 24), y: p.y + (p.y > 240 ? -22 : 36) });
    t.textContent = 'ABCD'[i];
    track.append(t);
  });
  if (!isEditing('track')) setScreenTop(Math.max(0, ORIENTATIONS.indexOf(S.screenOrientation)));
  // "Top" written along the real top edge of the screen, so the mounting choice can be checked on the photo
  const [, tl, tr] = realCorners();
  const top = sv('text', { x: (tl.x + tr.x) / 2, y: (tl.y + tr.y) / 2, class: 'top-mark' });
  top.textContent = t('Top');
  track.append(top);
}
function svgPoint(e) {
  const r = track.getBoundingClientRect();
  return {
    x: Math.max(0, Math.min(639, ((e.clientX - r.left) / r.width) * 640)),
    y: Math.max(0, Math.min(479, ((e.clientY - r.top) / r.height) * 480)),
  };
}
track.addEventListener('pointerdown', (e) => {
  const p = svgPoint(e);
  let best = -1; let bd = 1e9;
  S.trackingPoints.forEach((q, i) => { const d = Math.hypot(q.x - p.x, q.y - p.y); if (d < bd) { bd = d; best = i; } });
  if (bd < 90) { dragIdx = best; track.setPointerCapture(e.pointerId); touch('track'); }
});
track.addEventListener('pointermove', (e) => {
  if (dragIdx < 0) return;
  const p = svgPoint(e);
  S.trackingPoints[dragIdx] = { x: Math.round(p.x), y: Math.round(p.y) };
  touch('track');
  renderTrack();
});
track.addEventListener('pointerup', () => { dragIdx = -1; });
// Lens distortion, adjustable by hand (the curved quadrilateral must follow the edges of the photo)
const lensSlider = slider({
  key: 'lens', label: t('Curvature correction'), min: -100, max: 30, fmt: (v) => (v ? (v / 100).toFixed(2) : t('none')),
  ends: [t('− bulging edges (barrel)'), t('pincushion +')],
  onInput: (v) => { S.lens = { ...S.lens, k: v / 100 }; renderTrack(); },
  onChange: (v) => { S.lens = { ...S.lens, k: v / 100 }; cmd('lensDistortion', S.lens); },
});
$('#lensCard .btns').before(lensSlider.el);

$('#sendPoints').addEventListener('click', async () => { if (confirmed(await cmd('trackingPoints', S.trackingPoints))) toast(t('Corners applied by the device')); });
// Camera mounting: which side of the photo the top of the screen is on (J = index + 1). With the
// firmware's mapping (realCorners, LedMapper::screenCorners), index 1 puts the real top edge on the right
// of the photo, 2 at the bottom (camera upside down), 3 on the left. Set once, apart from the corners.
const setScreenTop = segmented($('#screenTop'), async (v) => {
  const i = +v;
  S.screenOrientation = ORIENTATIONS[i];
  touch('track');
  renderTrack();
  if (confirmed(await cmd('screenOrientation', i))) toast(t('Camera mounting applied by the device'));
});
// --- Device camera photo ----------------------------------------------------------------------------
// The device sends a JPEG back after "4UPDATE_CAMERA_VIEW\n" + "9\n".
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let imageVersion = 0;
const imageWaiters = [];
function onImage(v) {
  imageVersion = v;
  imageWaiters.splice(0).forEach((f) => f(v));
}
function nextImage(timeout = 9000) {
  return new Promise((resolve, reject) => {
    const t = setTimeout(() => reject(new Error(t('The device did not send a photo back (timeout).'))), timeout);
    imageWaiters.push((v) => { clearTimeout(t); resolve(v); });
  });
}
async function decodePhoto(blob) {
  const bmp = await createImageBitmap(blob);
  const c = document.createElement('canvas');
  c.width = bmp.width; c.height = bmp.height;
  const ctx = c.getContext('2d', { willReadFrequently: true });
  ctx.drawImage(bmp, 0, 0);
  return ctx.getImageData(0, 0, c.width, c.height);
}
/** Asks the device for a fresh photo and returns it decoded (ImageData). */
async function takePhoto({ capture = true, settle = 0 } = {}) {
  if (settle) await sleep(settle);
  // Observed on the real device (LEDs on/off as a witness):
  //  - "4UPDATE_CAMERA_VIEW" takes a picture in the background; "9" returns the picture IN MEMORY.
  //    Sent together, "9" answers before the end of the capture: the photo of the previous request was
  //    received ("you have to click twice"). ≥ 300 ms between them is enough; margin: 500 ms.
  //  - outside capture mode (off, ambience, auto standby), UPDATE takes no photo: switch to capture mode
  //    first.
  if (capture) {
    if (!confirmed(await cmd('setMode', MODE.CAPTURE))) throw new Error(t('The device did not confirm capture mode'));
    await sleep(300);
  }
  if (!confirmed(await cmd('updateCameraView'))) throw new Error(t('The device did not confirm the photo request'));
  await sleep(500);
  // The photo arrives in ONE UDP datagram of 10–30 KB (~20 IP fragments): on Wi-Fi, a lost fragment = a
  // lost photo (observed: ~1 request out of 20-30 without answer). "9" only sends the picture in memory
  // again: it can be requested again safely.
  for (let attempt = 1; ; attempt++) {
    const wait = nextImage(2500);
    await api('/api/cmd', { batch: [{ name: 'calibResult', args: [] }] });
    try { await wait; break; } catch (e) { if (attempt >= 3) throw e; }
  }
  const res = await fetch(`/api/camera.jpg?v=${imageVersion}`);
  if (!res.ok) throw new Error(t('Photo unavailable'));
  const blob = await res.blob();
  if (photoUrl) URL.revokeObjectURL(photoUrl);
  photoUrl = URL.createObjectURL(blob);
  const img = await decodePhoto(blob);
  photoDims = { w: img.width, h: img.height };
  renderTrack();
  return img;
}
/** Tells the demo mode what the screen is supposed to show (no effect with a real device). */
// What the screen must show for a measurement: the demo's simulated camera follows it, and so does the test pattern
// opened on the projector (mire.html?follow=1, colour index of mire.html)
const MIRE_OF = { white: 0, black: 1, gray: 6 };
const MIRE_NAMES = { 0: 'white', 1: 'black', 2: 'red', 3: 'green', 4: 'blue' };
const screenShows = (what) => {
  document.dispatchEvent(new CustomEvent('ambi-screen', { detail: what }));
  if (!casting()) setMire(MIRE_OF[what] ?? 0);
};
/** Line under a calibration instruction: where to open the pattern on the projector, and the colour it switches to. */
function mireHint(what) {
  const name = t(what === 'gray' ? 'dark grey' : what);
  if (!mireInfo && !boxMire()) return h('p', { class: 'hint' }, h('a', { href: 'mire.html', target: '_blank', rel: 'noopener' }, t('test pattern')));
  const url = mireFollows() ? mireUrl() : 'mire.html';
  const link = h('a', { href: url, target: '_blank', rel: 'noopener' }, mireFollows() ? url : t('test pattern'));
  return h('p', { class: 'hint' }, ...(mireFollows()
    ? [t('Test pattern on the projector: open '), link, ...mireByIp(), t(' full screen (F). It switches to {c} by itself.', { c: name })]
    : [t('Open the '), link, t(' full screen on the projector and set it to {c} (tap, or ← →).', { c: name })]));
}
/** Sets the pattern and asks the user to start, with the pattern's address. */
async function askWithMire(W, what, title, text, okLabel) {
  if (!mireInfo && !boxMire()) await loadMireInfo();
  screenShows(what);
  if (!casting()) return W.ask(title, text, okLabel, mireHint(what));
  const n = S.cast.name;
  for (;;) {
    W.busy(title, t('Showing the test pattern on {n}…', { n }));
    const why = await castMire(MIRE_OF[what] ?? 0);
    const go = await W.ask(title, text, okLabel, ...(why ? [h('p', { class: 'bad' }, why), mireHint(what)]
      : [h('p', { class: 'hint' }, t('The test pattern is on {n}. Not on the screen? Select the input of {n}.', { n }))]));
    if (!go || why) return go;
    await readState();
    if (castShown()) return go; // otherwise it expired or was closed while waiting: shown again, asked again
  }
}

$('#takePhoto').addEventListener('click', async () => {
  const j = job(t('Taking a photo…'));
  try {
    const img = await takePhoto();
    j.end();
    // almost black photo: it is nearly always the SCREEN that is black (source in standby, screen saver,
    // fade...), not the camera
    let sum = 0; const d = img.data;
    for (let i = 0; i < d.length; i += 16) sum += 0.299 * d[i] + 0.587 * d[i + 1] + 0.114 * d[i + 2];
    const mean = sum / (d.length / 16);
    toast(mean < 6 ? t('Photo received, but almost black: is the screen really showing a picture?') : t('Photo received'));
  } catch (e) { j.end(e.message); }
});

// Small step-by-step wizard shown in a card
function wizard(el) {
  return {
    show(...nodes) { el.replaceChildren(...nodes.filter((n) => n != null)); el.classList.add('show'); },
    hide() { el.replaceChildren(); el.classList.remove('show'); },
    /** Shows an instruction and waits for a click on "Continue". */
    ask(title, text, okLabel = t('Continue'), ...extra) {
      return new Promise((resolve) => {
        this.show(h('b', {}, title), h('p', {}, text), ...extra, h('div', { class: 'btns' },
          h('button', { class: 'btn primary', onclick: () => resolve(true) }, okLabel),
          h('button', { class: 'btn', onclick: () => { this.hide(); resolve(false); } }, t('Cancel'))));
      });
    },
    busy(title, text = '') { this.show(h('b', {}, title), h('p', { class: 'spin' }, text)); },
    /** Title + progress bar (pct 0-100) + optional extra nodes (log). */
    progress(title, pct, ...extra) { this.show(h('b', {}, title), progressBar(pct), ...extra); },
  };
}

// --- User settings to restore after a calibration ----------------------------------------------------
// Each step used to remember "your" brightness by reading S, which could hold the TRANSIENT value of a
// measurement (0) -> "restored" to 0, LEDs off. A snapshot is therefore kept, updated only OUTSIDE
// calibration (and not in the 5 s after), never with a zero brightness.
let calibrating = 0; let calibEndAt = 0;
const userSnap = { brightness: 80, thresholds: null, profiles: null };
function noteUserState(st) {
  if (calibrating || Date.now() - calibEndAt < 5000) return;
  if (st.overallBrightness > 0) userSnap.brightness = st.overallBrightness;
  if (st.thresholds) userSnap.thresholds = { ...st.thresholds };
  if (st.profiles?.general && st.profiles?.user) userSnap.profiles = { general: { ...st.profiles.general }, user: { ...st.profiles.user } };
}
async function calibrationRun(fn) {
  if (!calibrating++) castOff = false;
  // Calibration hold on the device: no moving-picture standby while a frozen pattern is shown (otherwise
  // the LEDs go off after ~1 min in the middle of a measurement). The device expires it by itself (3 min)
  // if the page disappears: it is renewed every minute.
  cmd('calibrate', 'hold');
  const keep = setInterval(() => { cmd('calibrate', 'hold'); if (castWanted && Date.now() - castAt < CAST_KEEP_MS) cmd('mireWant', 'renew'); }, 60000);
  try { return await fn(); } finally {
    clearInterval(keep);
    calibrating--; calibEndAt = Date.now();
    if (!calibrating) { if (castWanted) closeCast(); cmd('calibrate', 'release'); }
  }
}
const onCalib = (sel, fn) => $(sel).addEventListener('click', () => calibrationRun(fn));

const detW = wizard($('#detectWizard'));
// Screen and lens: run by the DEVICE (CALIBRATE={screen}: search then fisheye; CALIBRATE={lens}: fisheye
// only on the saved corners). The remote starts, shows, reads back.
const detLog = h('div', { class: 'cal-log' });
async function boxGeometry(name, title, W, intro) {
  if (!await askWithMire(W, 'white', title, intro, t('Start'))) return;
  detLog.replaceChildren();
  await cmd('setMode', MODE.CAPTURE);
  const st = await runBoxCalibration(name, title, W, detLog);
  W.busy(title, t('Reading the result and a new photo…'));
  await api('/api/refresh', {}).catch(() => {});
  await sleep(400);
  try { await takePhoto({ capture: true }); } catch { /* no photo: the frame is enough */ }
  lensSlider.set(Math.round((S.lens?.k || 0) * 100));
  renderTrack();
  const ok = st && st.code === 0;
  W.show(h('b', { class: ok ? 'good' : st ? 'bad' : '' }, ok ? t('Done') : st ? t('Failed') : t('Cancelled')), detLog,
    ok ? h('p', { class: 'hint' }, t('The orange frame follows the edges of the screen as the lens curves them: check it on the photo, fix it by hand if needed.')) : null,
    h('div', { class: 'btns' }, h('button', { class: 'btn', onclick: () => W.hide() }, t('Close'))));
}
const lensW = wizard($('#lensWizard'));
onCalib('#estimateLens', () => boxGeometry('lens', t('2. Lens distortion'), lensW,
  t('Leave a bright full-screen picture, without moving the camera. The device switches the LEDs off and measures the curvature of the screen edges.')));
onCalib('#detectApp', () => boxGeometry('screen', t('1. Locate the screen'), detW,
  t('Leave a bright picture (white test pattern) or a full-screen video, without moving the camera. The device switches the LEDs off, looks for the screen (10 s at most) then measures the lens distortion.')));

// --- Colour calibration ----------------------------------------------------------------------------
// (The original "colour wizard" displayed "Not supported yet...": it was never implemented on the device.)
const calW = wizard($('#calibWizard'));
const calLog = h('div', { class: 'cal-log' });
const swatch = (c) => h('i', { class: 'sw', style: `background:rgb(${Math.round(c.r)},${Math.round(c.g)},${Math.round(c.b)})` });
function calProgress(title, pct = null) {
  if (pct == null) calW.show(h('b', { class: 'spin' }, title), calLog);
  else calW.progress(title, pct, calLog);
}
const logCal = (msg) => { calLog.append(h('div', {}, msg)); };

// Enforced order: 0. Exposure -> 1. Camera. When the device does not keep the step state (CALIB_DONE),
// the browser remembers the measured values; if the device settings no longer match them (manual
// setting, reset...), the next step is locked again.
const EXP_KEY = 'ambi.exposureCalibrated';
const CAM_KEY = 'ambi.cameraCalibrated';
const intKey = (vals) => JSON.stringify(vals.map((v) => Math.round(v ?? 0))); // the device reads integers back
const rangeKey = (c) => intKey([c.gainMin, c.gainMax]);
const gainsKey = (c) => intKey([c.gainR, c.gainG, c.gainB]);
const store = (k, v) => { try { if (v === null) localStorage.removeItem(k); else localStorage.setItem(k, v); } catch { /* storage unavailable */ } };
const stored = (k) => { try { return localStorage.getItem(k); } catch { return null; } };
// Step state: kept by the DEVICE (CALIB_DONE) -> survives a reload, another device or another address.
// Device that does not know it: fallback to the browser and the values.
const BIT = { exp: 1, cam: 2 };
const boxHasState = () => typeof S.calibDone === 'number';
const setBit = (b, on) => {
  if (!boxHasState()) return;
  S.calibDone = on ? S.calibDone | b : S.calibDone & ~b;
  if (on === false && b === BIT.exp) S.calibDone &= ~BIT.cam; // a step redone locks the next ones again
  cmd('calibDone', S.calibDone);
};
const markExposureCalibrated = (on) => { setBit(BIT.exp, on); store(EXP_KEY, on ? rangeKey(S.cameraSettings) : null); renderCalibState(); };
const markCameraCalibrated = (on) => { setBit(BIT.cam, on); store(CAM_KEY, on ? gainsKey(S.cameraSettings) : null); renderCalibState(); };
const exposureCalibrated = () => (boxHasState() ? !!(S.calibDone & BIT.exp) : stored(EXP_KEY) === rangeKey(S.cameraSettings));
const cameraCalibrated = () => exposureCalibrated() && (boxHasState() ? !!(S.calibDone & BIT.cam) : stored(CAM_KEY) === gainsKey(S.cameraSettings));
function renderCalibState() {
  const e = exposureCalibrated();
  $('#calibCamera').disabled = !e;
  $('#calibHint').textContent = !e ? t('Step 1 locked: do "0. Exposure" first.') : '';
}

// Calibration run by the DEVICE: the remote sends CALIBRATE={name}, shows the progress and the log
// (CALIBRATION=, CALIBRATION_LOG=), relays the instruction when the device waits for the user
// (CALIBRATION_ASK= -> CALIBRATE={continue}). No computation here. Returns the final state (or null: cancelled).
async function runBoxCalibration(name, title, W = calW, logEl = calLog) {
  S.calibration = null;
  S.calibrationLog = [];
  W.busy(title, t('Starting on the device…'));
  if (!confirmed(await cmd('calibrate', name))) return { code: 4 };
  const t0 = Date.now();
  for (;;) {
    await sleep(700);
    await api('/api/refresh', {}).catch(() => {});
    const st = S.calibration;
    logEl.replaceChildren(...(S.calibrationLog || []).map((l) => h('div', {}, l)));
    // "pattern:<n>": the device wants that test pattern on the projector (mire.html numbering)
    const pat = st?.waiting && /^pattern:(\d+)$/.exec(S.calibrationAsk || '');
    if (pat) {
      const c = +pat[1];
      if (!mireInfo && !boxMire()) await loadMireInfo();
      const name = MIRE_NAMES[c] || 'white';
      const cast = casting();
      const why = cast ? await castMire(c) : undefined;
      if (why || !mireFollows()) {
        const go = await W.ask(title, t('Set the test pattern to {c}, then continue.', { c: t(name) }), t('Continue'),
          ...(why ? [h('p', { class: 'bad' }, why), mireHint(name)] : []));
        if (!go) {
          await cmd('calibrate', 'cancel');
          return null;
        }
      } else if (!cast) {
        await setMire(c);
        await sleep(1500); // the page polls every 500 ms, then the projector's own latency
      }
      S.calibration = { ...st, waiting: false };
      await cmd('calibrate', 'continue');
      continue;
    }
    if (st?.waiting) {
      const go = await W.ask(title, S.calibrationAsk || t('Continue when ready.'), 'Continuer');
      if (!go) { await cmd('calibrate', 'cancel'); return null; }
      S.calibration = { ...st, waiting: false };
      await cmd('calibrate', 'continue');
      continue;
    }
    if (st) W.progress(`${title}… ${st.pct || 0} %`, st.pct || 0, logEl);
    if (st && !st.active) return st;
    if (Date.now() - t0 > 600000) return { code: 4 }; // garde-fou : 10 min
  }
}

// --- Step 0: exposure, run by the device (exposure locked to the projector, reference gain)
onCalib('#calibExposure', async () => {
  calLog.replaceChildren();
  if (!await askWithMire(calW, 'white', t('0. Camera exposure'), t('Show the WHITE test pattern full screen, room light off, then continue. The device switches the LEDs off, locks its exposure to the projector and measures the white level. About 1 min.'))) return;
  calProgress(t('0. Exposure…'));
  const st = await runBoxCalibration('exposure', t('0. Exposure'));
  await api('/api/refresh', {}).catch(() => {});
  if (!st) { calW.show(h('b', {}, t('Cancelled')), calLog, h('div', { class: 'btns' }, h('button', { class: 'btn', onclick: () => calW.hide() }, t('Close')))); return; }
  const ok = st.code === 0;
  if (ok) markExposureCalibrated(true);
  renderCapture();
  calW.show(
    h('b', { class: ok ? 'good' : 'bad' }, ok ? t('Exposure set') : st.code === 6 ? t('Screen corners not set') : t('Exposure not set')),
    calLog,
    ok ? h('p', { class: 'hint' }, t('Exposure locked to the projector (no colour bands); white level = normal LED brightness. The gain then follows the picture in real time.')) : null,
    h('div', { class: 'btns' }, h('button', { class: 'btn', onclick: () => calW.hide() }, t('Close'))),
  );
});

// Step 1 run by the FIRMWARE: the device switches the LEDs off, sets and saves the camera gains; the remote
// shows the pattern, sends CALIBRATE={camera}, polls CALIBRATION= and shows the result. No calibration
// algorithm in the browser.
onCalib('#calibCamera', async () => {
  calLog.replaceChildren();
  if (!exposureCalibrated()) { renderCalibState(); toast(t('Do step 0 first: exposure')); return; }
  if (!await askWithMire(calW, 'white', t('1. Camera white balance'), t('Show a full-screen white picture (test pattern), room light off, then continue. The device switches the LEDs off, sets the gains by itself, then measures the colours on the black, red, green, blue and white patterns (switched by themselves when the projector follows the remote). About 2 min.'))) return;
  calProgress(t('The device is setting the camera gains…'));
  // Messages according to the code returned by the firmware.
  const texts = {
    0: ['good', t('Camera calibrated'), t('Neutral white: the colour cast is corrected.')],
    1: ['bad', t('Screen saturated'), t('The pattern saturates even at the minimum gain. Lower the brightness of the pattern or of the projector, then try again.')],
    2: ['bad', t('Gains without effect'), t('The gains have no measurable effect on the picture. Check that the pattern is really white and visible to the camera.')],
    3: ['warnc', t('Partial calibration'), t('Neutrality can only be reached beyond the ±60 limit. The best possible setting is kept.')],
    4: ['bad', t('No convergence'), t('The device did not converge (or did not answer). Try again with a clearly visible white pattern.')],
  };
  try {
    S.calibration = null; // ignore the state of a previous calibration
    if (!confirmed(await cmd('calibrate', 'camera'))) throw new Error(t('The device did not confirm the start'));
    // Poll CALIBRATION= through /api/refresh until the end (active -> false), with a duration safety net.
    // A missing answer does not block: the loop waits and tries again, and stops at the safety net (90 s)
    // with a "no convergence" code.
    const t0 = Date.now();
    let st = null;
    for (;;) {
      await sleep(700);
      await api('/api/refresh', {}).catch(() => {});
      st = S.calibration;
      if (st) calProgress(t('The device is setting the camera gains… {p} %', { p: st.pct || 0 }), st.pct || 0);
      if (st && !st.active) break;                 // finished: S.calibration holds the final code
      if (Date.now() - t0 > 90000) { st = { code: 4 }; break; } // safety net
    }
    // Final read: fetch the gains saved by the device (CAMERA_EXPERIMENTAL), which may arrive right after
    // the "finished" state.
    await sleep(400);
    await api('/api/refresh', {}).catch(() => {});
    await sleep(300);
    const code = st?.code ?? 4;
    let [cls, title, msg] = texts[code] || texts[4];
    const ok = code === 0 || code === 3;
    if (ok) markCameraCalibrated(true);
    // then the colour matrix: the device asks for the black, red, green, blue and white patterns in turn (switched
    // here by themselves when the projector follows the remote), and measures the tint again through it. The
    // per-side tint chained by the device just before must be over first (one device calibration at a time).
    let colours = null;
    if (ok) {
      for (let i = 0, idle = 0; i < 40 && idle < 2; i++) {
        await sleep(500);
        await readState().catch(() => {});
        idle = S.calibration?.active ? 0 : idle + 1;
      }
      if (S.currentMode !== MODE.CAPTURE) await cmd('setMode', MODE.CAPTURE);
      colours = await runBoxCalibration('colours', t('Camera colours'));
      await readState().catch(() => {});
      if (colours && colours.code !== 0) { cls = 'warnc'; msg += ' ' + t('Colour matrix not measured: colours as seen by the camera.'); }
      screenShows('white');
    }
    // the device chains the per-side tint (ZONE_GAINS): its log gives the correction
    calLog.replaceChildren(...(S.calibrationLog || []).map((l) => h('div', {}, l)));
    renderCapture();
    calW.show(
      h('b', { class: cls }, title),
      calLog,
      h('p', {}, msg),
      h('p', { class: 'hint' }, t('Gains kept by the device: R {r} · G {g} · B {b}.', { r: signed(S.cameraSettings.gainR), g: signed(S.cameraSettings.gainG), b: signed(S.cameraSettings.gainB) })),
      h('div', { class: 'btns' },
        h('button', { class: 'btn', onclick: async () => {
          if (!confirmed(await cmd('calibrate', 'undo'))) return; // restores the pre-calibration snapshot on the device
          await readState();
          markCameraCalibrated(false);
          renderCapture();
          toast(t('Previous settings restored'));
          calW.hide();
        } }, t('Undo and restore')),
        h('button', { class: 'btn primary', onclick: () => calW.hide() }, t('Close'))),
    );
  } catch (e) {
    calW.show(h('b', { class: 'bad' }, t('Error')), calLog, h('p', {}, e.message), h('div', { class: 'btns' }, h('button', { class: 'btn', onclick: () => calW.hide() }, t('Close'))));
  }
});

$('#calibReset').addEventListener('click', () => {
  Object.assign(S.cameraSettings, { gainR: 0, gainG: 0, gainB: 0 });
  const base = gammaBase() ?? 100; // the strip's gamma stays: only the wall correction goes
  S.scale = [255, 255, 255]; S.gammas = [base, base, base];
  const n = [100, 100, 100];
  batch(['cameraGains', S.cameraSettings], ['scale', [255, 255, 255]], ['gammas', S.gammas], ['zoneGains', { l: n, t: n, r: n, b: n }], ['clearColorWizard'])
    .then((r) => { if (confirmed(r)) toast(t('Camera gains, per-side tint, gammas and LED scale reset')); });
  markCameraCalibrated(false);
  renderCapture();
  calW.hide();
});

const areaSliders = {};
// Preview: the last photo with the zones as the device reads them (live update)
areasView = sv('svg', { viewBox: '0 0 640 480', class: 'track areas-view' });
$('#areas').append(areasView, h('p', { class: 'hint' }, t('Zones read by the device for each side (curved the way the lens sees the screen). "Take a photo" in the card above refreshes the picture.')));
function renderAreasView() {
  if (!areasView) return;
  areasView.replaceChildren();
  if (photoUrl) areasView.append(photoImage());
  areasView.append(sv('path', { d: quadPath(S.trackingPoints, S.lens), class: 'quad outline' }));
  drawBands(areasView, 'band');
}
// Widths: from 0 (= up to the centre: the 4 zones cover the whole screen) to 50 %; thin bands (< 5 %) are
// accepted
const widthFmt = (v) => (v === 0 ? t('all (up to the centre)') : pct(v));
const W_ENDS = [t('− thin band right at the edge'), t('deeper towards the centre +')];
const O_ENDS = [t('− against the edge of the screen'), t('moved inwards +')];
for (const [k, label, fmt, ends] of [
  ['sidesWidth', t('Left/right zone width'), widthFmt, W_ENDS], ['sidesOffset', t('Left/right offset'), pct, O_ENDS],
  ['topBottomWidth', t('Top/bottom zone height'), widthFmt, W_ENDS], ['topBottomOffset', t('Top/bottom offset'), pct, O_ENDS],
]) {
  areaSliders[k] = slider({
    key: `area-${k}`, label, min: 0, max: 0.5, step: 0.01, fmt, ends,
    onInput: (v) => { S.captureAreas[k] = v; renderAreasView(); renderTrack(); },
    onChange: (v) => { S.captureAreas[k] = v; cmd('captureAreas', S.captureAreas); },
  });
  $('#areas').append(areaSliders[k].el);
}


function renderCapture() {
  lensSlider.set(Math.round((S.lens?.k || 0) * 100));
  if (!isEditing('track')) renderTrack();
  for (const k of Object.keys(areaSliders)) areaSliders[k].set(S.captureAreas[k]);
  renderCalibState();
}

// ------------------------------------------------------------------------------------------------
// Profile
// ------------------------------------------------------------------------------------------------
const prof = () => S.profiles[profileSel];
const sendProfile = () => cmd('profile', profileSel, prof());
// Real meaning of each setting (firmware: effects.cpp, Smoother::process), explained to the user
const profSliders = {
  smoothing: slider({
    // the device stores it as an integer 0..30 (PR_SMOOTHING): the slider uses those 31 steps, so the
    // value chosen is the one read back (with 0.01 steps, 25 % came back as 8/30 = 27 %)
    key: 'p-smooth', label: t('Smoothing (reaction speed)'), min: 0, max: 1, step: 1 / 30,
    fmt: (v) => (v === 0 ? t('none') : pct(v)),
    ends: [t('− reacts right away'), t('slow and soft transitions +')],
    hint: t('The LEDs catch up with the colour of the picture gradually. 0: they follow instantly (lively, may flicker); high: they glide from one colour to the next (calm, but late on hard cuts).'),
    onChange: (v) => { prof().smoothing = v; renderPreset(); sendProfile(); },
  }),
  mixingRatio: slider({
    key: 'p-mix', label: t('Mix with the average screen colour'), min: 0, max: 1, step: 0.01, fmt: pct,
    ends: [t('− each LED follows its edge'), t('all the same colour +')],
    hint: t('Each LED takes the colour of its zone, mixed with the average colour of the whole screen. 0 %: contrasted, each side different; 100 %: the whole strip a single colour, more soothing.'),
    onChange: (v) => { prof().mixingRatio = v; renderPreset(); sendProfile(); },
  }),
};
// Presets: shortcuts that set the two sliders above (the device has a single profile, the former capture styles
// folded into it). Absolute values around the firmware's defaults (smoothing 15/30, mixing 30 %): Fast divides the
// smoothing by 3, Soft doubles it, Single colour mixes everything, as the original styles did. Values matching none
// of them show "Custom".
const PROFILE_PRESETS = {
  fast: { smoothing: 5, mixingRatio: 30 },
  balanced: { smoothing: 15, mixingRatio: 30 },
  soft: { smoothing: 30, mixingRatio: 30 },
  single: { smoothing: 15, mixingRatio: 100 },
};
const presetOf = (p) => Object.keys(PROFILE_PRESETS).find((k) => Math.round(p.smoothing * 30) === PROFILE_PRESETS[k].smoothing
  && Math.round(p.mixingRatio * 100) === PROFILE_PRESETS[k].mixingRatio) || 'custom';
const presetBox = h('div', { class: 'segmented small' },
  ...[['fast', t('Fast')], ['balanced', t('Balanced')], ['soft', t('Soft')], ['single', t('Single colour')], ['custom', t('Custom')]]
    .map(([v, label]) => h('button', { 'data-v': v, type: 'button' }, label)));
const PRESET_HINTS = {
  fast: 'The LEDs follow the picture almost instantly: lively, for games and sport.',
  balanced: 'Quick enough to follow the action, calm enough not to flicker: for most films.',
  soft: 'Slow glides from one colour to the next: calm, but late on hard cuts.',
  single: 'The whole strip takes the average colour of the screen: the most soothing.',
  custom: 'Your own values: choose a preset to start again from it.',
};
const presetHint = h('p', { class: 'hint' });
const setPresetPick = segmented(presetBox, async (v) => {
  const p = PROFILE_PRESETS[v];
  if (!p) { setPresetPick(presetOf(prof())); return; } // "Custom" is a state, not a choice
  const before = { ...prof() };
  const next = { smoothing: p.smoothing / 30, mixingRatio: p.mixingRatio / 100 };
  Object.assign(prof(), next);
  // Forced, and marked as being edited: a slider moved less than 2.5 s earlier ignored set(), and a state read
  // before the click (old values) would put the old position back
  for (const [k, s] of Object.entries(profSliders)) { touch(s.key); s.set(next[k], true); }
  renderPreset();
  const r = await sendProfile();
  if (!confirmed(r)) {
    Object.assign(prof(), before);
    for (const [k, s] of Object.entries(profSliders)) s.set(before[k], true);
    renderPreset();
  }
});
// From the sliders as shown (a state read before a change would otherwise flip it back to Custom for a moment)
function renderPreset() {
  const [s, m] = [profSliders.smoothing, profSliders.mixingRatio].map((x) => +x.input.value);
  const v = presetOf({ smoothing: s, mixingRatio: m });
  setPresetPick(v);
  presetHint.textContent = t(PRESET_HINTS[v]);
}
const darkFloor = slider({
  key: 'darkFloor', label: t('Residual white in the dark'), min: 0, max: 40, fmt: (v) => (v === 0 ? t('off') : v <= 10 ? t('very faint') : v <= 20 ? t('faint') : v <= 30 ? t('medium') : t('strong')),
  ends: [t('− fade to black'), t('more white +')],
  hint: t('A faint white added to the LEDs in dark scenes: they never go fully off and the camera noise does not show as colours. It fades out on brighter LEDs. At 0, dark scenes go black.'),
  onChange: (v) => { S.darkFloor = v; cmd('darkFloor', v); },
});
$('#profileCard').append(
  h('p', { class: 'explain' }, t('How the LEDs follow the picture in Screen mode.')),
  presetBox, presetHint,
  ...Object.values(profSliders).map((s) => s.el),
  h('div', { class: 'row-title mt' }, h('span', {}, t('Dark scenes'))),
  darkFloor.el,
);
function renderProfiles(force = false) {
  if (force) editing.clear();
  if (typeof S.darkFloor === 'number') darkFloor.set(S.darkFloor);
  for (const [k, s] of Object.entries(profSliders)) s.set(prof()[k]);
  renderPreset();
}

// ------------------------------------------------------------------------------------------------
// Settings
// ------------------------------------------------------------------------------------------------
// Interface language (English by default, French available); reload to apply everywhere
const setLangPick = segmented($('#langPick'), (v) => { if (v !== LANG) { setLang(v); location.reload(); } });
setLangPick(LANG);
let transport = 'udp';
const setTransport = segmented($('#transport'), (v) => { transport = v; });
$('#discover').addEventListener('click', async () => {
  const j = job(t('Searching…'));
  try {
    const { devices } = await api('/api/discover', {});
    j.end(devices.length ? t('{n} device(s) found', { n: devices.length }) : t('No device found'));
  } catch (e) { j.end(e.message); }
});
$('#refresh').addEventListener('click', async () => {
  const j = job(t('Reading the settings…'));
  j.end(await readState() ? t('Settings read from the device') : t('The device did not answer'));
});
$('#connectIp').addEventListener('click', () => {
  const ip = $('#manualIp').value.trim();
  if (!/^\d+\.\d+\.\d+\.\d+$/.test(ip)) return toast(t('Invalid IP address'));
  api('/api/select', { ip, transport }).then(() => toast(t('Connecting to {ip}', { ip }))).catch((e) => toast(e.message));
});
// Current network of the device prefilled (the password is never sent back by the device)
$('#wifiCard').addEventListener('toggle', (e) => {
  if (e.target.open && !$('#ssid').value && S.networkName) $('#ssid').value = S.networkName;
});
$('#sendWifi').addEventListener('click', async () => {
  const ssid = $('#ssid').value; const password = $('#wifiPw').value;
  if (ssid.trim().length < 3) return toast(t('Network name too short'));
  if (/5\s?G$/i.test(ssid.trim()) && !confirm(t('This network looks like 5 GHz, which the device does not support. Continue?'))) return;
  if (password.length < 4) return toast(t('Password too short'));
  const j = job(t('Sending the Wi-Fi credentials…'));
  try {
    const r = await api('/api/wifi', { ssid, password });
    j.end();
    const msg = r.sealed ? t('Sent encrypted') : t('Sent unencrypted (the device or this app does not support encryption)');
    $('#wifiResult').textContent = status.onBox
      ? t('{msg}. The device joins your network: reconnect this machine to your Wi-Fi, then open http://ambivision.local.', { msg })
      : t('{msg}. The device joins your network: reconnect this machine to your Wi-Fi and press "Search".', { msg });
  } catch (e) { j.end(e.message); }
});

// Factory reset: the device confirms, erases, then restarts into its setup access point. The remote shows a
// spinner until the device leaves (offline), then says where to find it.
async function factoryReset() {
  const j = job(t('Factory reset: the device erases its settings…'));
  if (!confirmed(await cmd('factoryReset'))) { j.end(t('The device did not confirm the reset: nothing was erased')); return; }
  j.set(t('Erased: the device restarts…'));
  const t0 = Date.now();
  while (status.online && Date.now() - t0 < 45000) await sleep(500);
  j.end(status.online ? t('The device is still answering: the reset may not have finished')
    : t('The device restarted: join the "ambivisionpro" Wi-Fi network to set it up again'));
}

// State of the strip controller (MagicLink), from the ping answer every 5 s
function linkLine(d) {
  // Active device with the WLED output: its state comes from "5" (the ping only speaks of the MagicLink)
  const w = d.ip === status.ip ? S.wled : null;
  if (w?.enabled) {
    return h('small', { class: `link ${w.online ? 'ok' : 'ko'}` }, w.online
      ? t('LED strip: WLED {a} ({n} LEDs, version {v})', { a: w.addr, n: w.leds, v: w.version || '?' })
      : t('LED strip: WLED {a} not answering', { a: w.addr }));
  }
  const ml = d.magicLink;
  if (!ml) return null;
  return h('small', { class: `link ${ml.connected ? 'ok' : 'ko'}` }, ml.connected
    ? t('LED strip: MagicLink connected (firmware {fw})', { fw: ml.firmware }) + (ml.id ? ` · n° ${ml.id}` : '')
    : t('LED strip: MagicLink not connected'));
}

function renderDevices() {
  for (const el of document.querySelectorAll('.off-box')) el.hidden = !!status.onBox; // served by the box: nothing to look for
  for (const el of document.querySelectorAll('.on-box')) el.hidden = !status.onBox;
  const box = $('#devices');
  box.replaceChildren();
  if (!status.devices.length && !status.ip) box.append(h('div', { class: 'empty' }, t('No device found yet.')));
  const list = [...status.devices];
  if (status.ip && !list.some((d) => d.ip === status.ip)) list.unshift({ ip: status.ip, name: S.deviceName || 'AmbiVision' });
  for (const d of list) {
    box.append(h('div', {
      class: `device${d.ip === status.ip ? ' active' : ''}`,
      onclick: () => api('/api/select', { ip: d.ip, transport }).catch((e) => toast(e.message)),
    }, h('div', {}, h('b', {}, d.name || 'AmbiVision'), h('small', {}, d.ip === status.ip ? boxLabel() : d.ip), linkLine(d)),
    h('span', {}, d.ip === status.ip ? (status.online ? t('Connected') : t('Offline')) : t('Select'))));
  }
  setTransport(status.transport || 'udp');
  transport = status.transport || 'udp';
}

$('#misc').append(h('p', { class: 'hint' }, t('The device can obey an infrared remote (TV or other): start the learning, then press the keys as the device manual describes.')), h('div', { class: 'btns' },
  h('button', { class: 'btn', onclick: async () => { if (confirmed(await cmd('programRemote'))) toast(t('IR remote learning started: follow the manual')); } }, t('Learn an IR remote'))));

// --- Allumage / extinction automatiques -----------------------------------------------------------

const applyAll = toggle({
  key: 'm-all', label: t('Apply to every mode'), hint: t('Otherwise only Screen mode switches on and off by itself'),
  onChange: (v) => { S.misc.applyAutomationToAll = v; cmd('misc', S.misc); },
});

// Standby on MOVING PICTURES: replaces the former brightness thresholds, which no longer act.
// The firmware raises the threshold above the camera noise it measures (activity.h): dim light (dawn, dusk)
// makes the camera "fizz" at high gain. Sensitivity = three presets of (minimum threshold, margin above noise).
const MOTION_PRESETS = { high: { threshold: 3, margin: 1 }, normal: { threshold: 4, margin: 1.5 }, low: { threshold: 6, margin: 2.5 } };
const sendMotion = () => cmd('motionStandby', S.motionStandby);
const motionPreset = () => Object.keys(MOTION_PRESETS).find((k) => MOTION_PRESETS[k].threshold === S.motionStandby.threshold
  && Math.abs(MOTION_PRESETS[k].margin - (S.motionStandby.margin ?? 1.5)) < 0.05) || 'custom';
const sensPick = h('div', { class: 'segmented small', id: 'motionSens' },
  h('button', { 'data-v': 'high' }, t('Very sensitive')), h('button', { 'data-v': 'normal' }, t('Normal')),
  h('button', { 'data-v': 'low' }, t('Not very sensitive')));
const setSens = segmented(sensPick, (v) => {
  touch('motionSens');
  Object.assign(S.motionStandby, MOTION_PRESETS[v]);
  sendMotion(); renderMotion();
});
const motionIdle = slider({
  key: 'mo-idle', label: t('Switch-off without moving picture'), min: 10, max: 600, step: 10,
  fmt: (v) => (v % 60 ? `${v} s` : `${v / 60} min`),
  ends: [t('− switches off quickly'), t('waits longer +')],
  onChange: (v) => { S.motionStandby.idleSeconds = v; sendMotion(); },
});
// Live gauge: camera noise (grey zone), measured motion (bar), wake-up threshold (line)
const GAUGE_MAX = 10;
const gauge = {
  noise: h('i', { class: 'mg-noise' }), bar: h('i', { class: 'mg-bar' }), line: h('i', { class: 'mg-thr' }),
  state: h('span', { class: 'mg-state' }), text: h('small', { class: 'mg-text' }),
};
const gaugeEl = h('div', { class: 'motion-gauge' },
  h('div', { class: 'row-title' }, h('span', {}, t('What the camera sees, live')), gauge.state),
  h('div', { class: 'mg-track' }, gauge.noise, gauge.bar, gauge.line),
  h('div', { class: 'mg-legend' }, h('span', {}, h('i', { class: 'k-noise' }), t('camera noise')),
    h('span', {}, h('i', { class: 'k-bar' }), t('motion')), h('span', {}, h('i', { class: 'k-thr' }), t('wake-up threshold'))),
  gauge.text);
function noiseWord(f) { return f < 2 ? t('low (good light or dark room)') : f < 3.2 ? t('medium') : t('high (dim light)'); }
function renderMotion() {
  setSens(motionPreset());
  motionIdle.set(S.motionStandby.idleSeconds);
  const L = S.motionLive;
  const fresh = L && Date.now() - L.at < 5000 && status.online;
  gaugeEl.classList.toggle('stale', !fresh);
  if (!L) { gauge.text.textContent = t('Waiting for the device (firmware with live measure needed)…'); gauge.state.textContent = ''; return; }
  const x = (v) => `${Math.max(0, Math.min(100, (v / GAUGE_MAX) * 100))}%`;
  gauge.noise.style.width = x(L.floor);
  gauge.bar.style.width = x(L.m);
  gauge.bar.classList.toggle('over', L.m > L.threshold);
  gauge.line.style.left = x(L.threshold);
  gauge.state.textContent = L.active ? t('● LEDs on') : t('○ Standby');
  gauge.state.classList.toggle('on', L.active);
  const auto = (S.motionStandby.adapt ?? true) && L.threshold > (S.motionStandby.threshold ?? 0) + 0.01;
  gauge.text.textContent = t('Camera noise: {n} · threshold {t}{a}', {
    n: noiseWord(L.floor), t: L.threshold.toFixed(1), a: auto ? t(' (raised automatically)') : '',
  });
}
// Live measure: the settings are read back every second, only while this card is on screen
let motionPoll = null;
new IntersectionObserver(([e]) => {
  clearInterval(motionPoll); motionPoll = null;
  if (e.isIntersecting) motionPoll = setInterval(() => { if (!document.hidden && status.online) api('/api/refresh', {}).catch(() => {}); }, 1000);
}).observe(gaugeEl);

$('#thresholds').append(
  h('p', { class: 'explain' },
    t('The device camera watches your screen. As long as the picture MOVES (film, game), the AmbiVision runs; when nothing moves any more (projector off, frozen screen) for the chosen delay, it goes to standby. '),
    t('A uniform light change (sun, cloud) does not count as motion. No standby during a calibration.')),
  gaugeEl,
  h('div', { class: 'row-title mt' }, h('span', {}, t('Sensitivity'))), sensPick,
  motionIdle.el,
  h('details', { class: 'tips' }, h('summary', {}, t('Which setting to change?')),
    h('ul', {},
      h('li', {}, h('b', {}, t('It wakes up while the screen is off')), t(' → choose "Not very sensitive". The gauge shows whether the motion bar crosses the line.')),
      h('li', {}, h('b', {}, t('It goes to standby during a very calm scene')), t(' → choose "Very sensitive" or lengthen the delay.')),
      h('li', {}, h('b', {}, t('It stays on too long after the projector is switched off')), t(' → shorten the delay.')))),
  h('div', { class: 'row-title mt' }, h('span', {}, t('Scope'))),
  applyAll.el,
);

// --- Philips Hue ---------------------------------------------------------------------------------
// The device (not the app) talks to the bridge. Enabling Hue starts pairing: the round button of the bridge
// must then be pressed. The device then sends the list of lights (HUE_LIGHTS) back, and each light must be
// placed around the screen to know which zone of the picture to follow.
let pairing = null; // { until, timer }
const hueEnabled = toggle({
  key: 'h-on', label: t('Sync the Hue lights'), hint: t('The device drives the bridge directly'),
  onChange: (v) => { S.hue.enabled = v; cmd('hueEnabled', v); if (v) startPairing(); else stopPairing(); },
});
const hueStatus = h('div', { class: 'hue-status' });
const pairBox = h('div', { class: 'pair-box' });
const hueSliders = {
  brightness: slider({ key: 'h-b', label: t('Light brightness'), min: 0, max: 1, step: 0.01, fmt: pct,
    ends: [t('− like the LEDs'), t('up to 3× brighter +')], hint: t('Brightness of the Hue lights relative to the followed colour (0 % = the same, 100 % = three times brighter, capped at the maximum of the light).'), onChange: (v) => { S.hue.brightness = v; cmd('hueBrightness', v); } }),
  smoothing: slider({ key: 'h-s', label: t('Fade duration'), min: 0, max: 1, step: 0.05, fmt: (v) => `${(v * 2).toFixed(1)} s`,
    ends: [t('− immediate change'), t('slow fade +')], hint: t('Time a light takes to reach its new colour (bridge transition).'), onChange: (v) => { S.hue.smoothing = v; cmd('hueSmoothing', v); } }),
};

function startPairing() {
  stopPairing();
  const until = Date.now() + 45000;
  pairing = { until, timer: setInterval(() => {
    if (Date.now() > until || (S.hue.lights || []).length) { stopPairing(); return; }
    api('/api/refresh', {}).catch(() => {});
    renderHue();
  }, 3000) };
  renderHue();
}
function stopPairing() { if (pairing) clearInterval(pairing.timer); pairing = null; renderHue(); }

// Placement area: screen in the middle, lights to drop around it
const HW = 400; const HH = 300; const TV = { x: 110, y: 70, w: 180, h: 104 };
const TRAY_Y = 262;
const hueSvg = sv('svg', { viewBox: `0 0 ${HW} ${HH}`, class: 'hue-place' });
let hueDrag = -1;
let hueFrom = { x: 0, y: 0 }; // where the finger went down
let hueSel = 0; // id of the light whose zone the sliders set
const huePos = new Map(); // id -> {x,y} in svg coordinates while editing
const tvC = () => ({ x: TV.x + TV.w / 2, y: TV.y + TV.h / 2 });
const isPlaced = (l) => !(l.from === 0 && l.to === 0) && l.x != null && l.y != null && l.y * HH < TRAY_Y - 10;

function lightXY(l, i, n) {
  if (huePos.has(l.id)) return huePos.get(l.id);
  if (isPlaced(l)) return { x: l.x * HW, y: l.y * HH };
  return { x: (HW / (n + 1)) * (i + 1), y: TRAY_Y + 18 };
}
function renderHuePlace() {
  const lights = S.hue.lights || [];
  hueSvg.replaceChildren();
  hueSvg.append(sv('rect', { x: 0, y: TRAY_Y, width: HW, height: HH - TRAY_Y, rx: 10, class: 'tray' }));
  const tt = sv('text', { x: 10, y: TRAY_Y - 6, class: 'cap' }); tt.textContent = t('Unplaced lights ↓'); hueSvg.append(tt);
  hueSvg.append(sv('rect', { x: TV.x, y: TV.y, width: TV.w, height: TV.h, rx: 6, class: 'tvr' }));
  const tv = sv('text', { x: tvC().x, y: tvC().y + 5, class: 'tvl' }); tv.textContent = t('Screen'); hueSvg.append(tv);
  // the part of the picture each placed light takes its colour from
  lights.forEach((l, i) => {
    const p = lightXY(l, i, lights.length);
    if (!(isPlaced(l) || huePos.has(l.id)) || p.y >= TRAY_Y - 10) return;
    const z = hueZoneFromPosition(p.x / HW, p.y / HH, l.w, l.h);
    hueSvg.append(sv('rect', { x: TV.x + z.x * TV.w, y: TV.y + z.y * TV.h, width: z.w * TV.w, height: z.h * TV.h, rx: 4, class: l === hueSelected() ? 'zone sel' : 'zone' }));
  });
  lights.forEach((l, i) => {
    const p = lightXY(l, i, lights.length);
    const g = sv('g', { 'data-i': i, class: isPlaced(l) || huePos.has(l.id) ? 'bulb on' : 'bulb' });
    g.append(sv('circle', { cx: p.x, cy: p.y, r: 15 }));
    const t = sv('text', { x: p.x, y: p.y + 31 }); t.textContent = l.name.length > 14 ? `${l.name.slice(0, 13)}…` : l.name;
    g.append(t);
    hueSvg.append(g);
  });
}
// Light set by the zone sliders: the one tapped last, else the first placed one
const hueSelected = () => { const p = (S.hue.lights || []).filter(isPlaced); return p.find((l) => l.id === hueSel) || p[0]; };
const zoneTitle = h('span', {});
const zoneOf = {}; // id of the light each slider was last moved for
const zoneSlider = (k, label) => slider({ key: `hz-${k}`, label, min: HUE_ZONE.min * 100, max: Math.floor(HUE_ZONE.max * 100), fmt: (v) => `${v} %`,
  onInput: (v) => { const l = hueSelected(); if (l) { zoneOf[k] = l.id; setZone(l, k, v); renderHuePlace(); } },
  // sent a moment later: to the light that was being set, even if another one was tapped since
  onChange: (v) => { const l = (S.hue.lights || []).find((x) => x.id === zoneOf[k]); if (l) { setZone(l, k, v); renderHuePlace(); cmd('hueLights', S.hue.lights); } } });
const zoneSliders = { w: zoneSlider('w', t('Width')), h: zoneSlider('h', t('Height')) };
const zoneBox = h('div', {}, h('div', { class: 'row-title mt' }, zoneTitle), zoneSliders.w.el, zoneSliders.h.el);
function setZone(l, k, v) { l.w ||= HUE_ZONE.w; l.h ||= HUE_ZONE.h; l[k] = v / 100; } // both sizes are sent together
function renderZoneBox() {
  const l = hueSelected();
  zoneBox.hidden = !l;
  if (!l) return;
  zoneTitle.textContent = t('Zone of {name}', { name: l.name });
  for (const k of ['w', 'h']) zoneSliders[k].set(Math.round((l[k] || HUE_ZONE[k]) * 100));
}
function hueSvgPoint(e) {
  const r = hueSvg.getBoundingClientRect();
  return { x: Math.max(0, Math.min(HW, ((e.clientX - r.left) / r.width) * HW)), y: Math.max(0, Math.min(HH, ((e.clientY - r.top) / r.height) * HH)) };
}
hueSvg.addEventListener('pointerdown', (e) => {
  const lights = S.hue.lights || [];
  const p = hueSvgPoint(e); let best = -1; let bd = 1e9;
  lights.forEach((l, i) => { const q = lightXY(l, i, lights.length); const d = Math.hypot(q.x - p.x, q.y - p.y); if (d < bd) { bd = d; best = i; } });
  if (bd < 40) { hueSel = lights[best].id; renderHuePlace(); renderZoneBox(); hueFrom = p; hueDrag = best; hueSvg.setPointerCapture(e.pointerId); touch('hue-place'); }
});
hueSvg.addEventListener('pointermove', (e) => {
  if (hueDrag < 0) return;
  const l = S.hue.lights[hueDrag], p = hueSvgPoint(e);
  // a finger moves a little while tapping: only a real drag moves the light
  if (!huePos.has(l.id) && Math.hypot(p.x - hueFrom.x, p.y - hueFrom.y) < 10) return;
  huePos.set(l.id, p);
  touch('hue-place');
  renderHuePlace();
});
hueSvg.addEventListener('pointercancel', () => { hueDrag = -1; huePos.clear(); renderHuePlace(); });
hueSvg.addEventListener('pointerup', () => {
  if (hueDrag < 0) return;
  const l = S.hue.lights[hueDrag]; hueDrag = -1;
  const p = huePos.get(l.id); huePos.delete(l.id);
  if (!p) return;
  if (p.y >= TRAY_Y - 10) {
    Object.assign(l, { from: 0, to: 0, x: 0, y: (TRAY_Y + 18) / HH });
  } else {
    const c = tvC();
    Object.assign(l, hueRangeFromPosition(p.x, p.y, c.x, c.y, (S.ledsCount.offset || 0) > 0), { x: p.x / HW, y: p.y / HH });
  }
  cmd('hueLights', S.hue.lights);
  toast(p.y >= TRAY_Y - 10 ? t('{name} removed', { name: l.name }) : t('{name} follows the framed part of the picture', { name: l.name }));
  renderHue();
});

const hueRetry = h('button', { class: 'btn', onclick: () => { batch(['hueEnabled', false], ['hueEnabled', true]); S.hue.enabled = true; startPairing(); } }, t('Pair again'));
const hueReload = h('button', { class: 'btn', onclick: async () => {
  const j = job(t('Reading the lights…'));
  j.end(await readState() ? t('{n} light(s) read', { n: (S.hue.lights || []).length }) : t('The device did not answer'));
} }, t('Read the lights again'));

$('#hue').append(
  hueEnabled.el, hueStatus, pairBox,
  h('div', { class: 'row-title mt' }, h('span', {}, t('Light placement'))),
  h('p', { class: 'explain' }, t('Drag each light to where it stands relative to the screen: it takes the average colour of the part of the picture framed on the screen. Tap a light to set the size of its zone. A light left at the bottom follows nothing.')),
  hueSvg, zoneBox,
  h('div', { class: 'btns' }, hueRetry, hueReload),
  h('div', { class: 'row-title mt' }, h('span', {}, t('Settings shared by all the lights'))),
  ...Object.values(hueSliders).map((x) => x.el),
  h('details', { class: 'tips' }, h('summary', {}, t('Not working? Things to check')),
    h('ul', {},
      h('li', {}, h('b', {}, t('Bridge button')), t(': press it within ~30 s of enabling. Otherwise: "Pair again" then press it right away.')),
      h('li', {}, h('b', {}, t('Same network')), t(': the bridge (Ethernet cable on your router) and the AmbiVision (2.4 GHz Wi-Fi) must be on the same local network. A guest network, a repeater in isolated mode or the router "Wi-Fi isolation" block discovery.')),
      h('li', {}, h('b', {}, t('No light listed')), t(': pairing did not succeed. If the list stays empty after pressing the button, switch the AmbiVision off and on, then try again.')),
      h('li', {}, h('b', {}, t('Lights listed but not moving')), t(': they are not placed (all in the tray) — drag them around the screen.')),
      h('li', {}, h('b', {}, t('Compatible lights')), t(': only colour lights (White and Color Ambiance, Play, Lightstrip...) reproduce colours; White and White Ambiance only change intensity or white.')),
      h('li', {}, h('b', {}, t('Conflict')), t(': if a Hue Sync entertainment area (app, Sync Box, TV) is active on these lights, it takes over: stop it.')),
      h('li', {}, h('b', {}, t('Responsiveness')), t(': the bridge accepts about ten commands per second; with many lights, a slight delay and some smoothing are normal.')))),
);

// Matter bridge running on the device (MATTER=): pairing code to type in Google Home / Alexa ("Set up without a
// QR code"), and whether an assistant already paired. Shown only when the device carries the bridge.
function renderMatter() {
  const m = S.matter;
  $('#matterSection').hidden = !m;
  if (!m) return;
  const code = m.code && m.code.length === 11 ? `${m.code.slice(0, 4)}-${m.code.slice(4, 7)}-${m.code.slice(7)}` : m.code;
  $('#matterState').replaceChildren(h('b', { class: m.running ? 'good' : 'bad' }, !m.running
    ? t('Bridge not running (it starts about 30 s after the device)')
    : m.paired ? t('Paired with {n} assistant(s)', { n: m.fabrics }) : t('Ready to pair')));
  // QR code and code only while pairing is possible (the window closes once an assistant has paired)
  const open = m.running && !m.paired;
  $('#matterCode').hidden = !open || !code;
  $('#matterCode').textContent = code || '';
  const qrBox = $('#matterQr');
  qrBox.hidden = !open || !m.qr;
  if (open && m.qr && qrBox.dataset.qr !== m.qr) {
    try { qrBox.innerHTML = qrSvg(m.qr, 200); qrBox.dataset.qr = m.qr; } catch { qrBox.hidden = true; }
  }
  const steps = !m.running ? []
    : m.paired ? [t('To add another assistant, share the device from the first app: Google Home, Linked Matter apps & services; Alexa, Other Matter assistants; Apple Home, accessory settings > Turn on pairing mode (it gives a new code).')]
      : [t('Google Home: Add > Matter-enabled device, scan the QR code (or Set up without a QR code and type the code). The first time, register the device in the Google Home developer console: see integrations/matter/README.md.'),
        t('Alexa: Devices > + > Add device > Other > Matter, scan the QR code (or Try another way and type the code).'),
        t('Apple Home (needs a HomePod or an Apple TV as home hub): + > Add accessory, scan the QR code (or More options and type the code), then Add anyway on the "uncertified accessory" warning.')];
  $('#matterHow').replaceChildren(...steps.map((s) => h('li', {}, s)));
}

function renderHue() {
  const lights = S.hue.lights || [];
  const placed = lights.filter(isPlaced).length;
  hueEnabled.set(S.hue.enabled);
  let cls = 'muted'; let txt = t('Disabled');
  if (S.hue.enabled && !lights.length) { cls = 'warn'; txt = t('Enabled, but no light received from the bridge: pairing not finished'); }
  else if (S.hue.enabled && !placed) { cls = 'warn'; txt = t('{n} light(s) detected, none placed: they follow nothing', { n: lights.length }); }
  else if (S.hue.enabled) { cls = 'ok'; txt = t('Connected: {placed}/{n} light(s) placed', { placed, n: lights.length }); }
  hueStatus.className = `hue-status ${cls}`;
  hueStatus.textContent = txt;
  if (pairing) {
    const left = Math.max(0, Math.round((pairing.until - Date.now()) / 1000));
    pairBox.className = 'pair-box show';
    pairBox.replaceChildren(h('b', {}, t('Press the round button of the Hue bridge now')),
      h('span', { class: 'spin' }, t('Waiting for the lights… {left} s', { left })));
  } else pairBox.className = 'pair-box';
  if (!isEditing('hue-place') && !isEditing('hz-w') && !isEditing('hz-h')) { renderHuePlace(); renderZoneBox(); }
  for (const [k, x] of Object.entries(hueSliders)) x.set(S.hue[k]);
}

const autoUpd = toggle({ key: 'fw', label: t('Automatic updates'), onChange: (v) => { S.updateAutomatically = v; cmd('firmwareAutoUpdate', v); } });
// Update from a file: only where a server can serve it to the device (npm start, desktop app); the phone
// app (mobile/bridge.js) and the demo say so through globalThis.ambiCaps
const canUploadFirmware = globalThis.ambiCaps?.firmwareUpload !== false;
const kv = h('dl', { class: 'kv' });
$('#device').append(kv, autoUpd.el, h('div', { class: 'btns' },
  h('button', { class: 'btn', id: 'setTimeBtn', onclick: () => {
    const tz = Intl.DateTimeFormat().resolvedOptions().timeZone || '';
    cmd('setDateAndClock', new Date(), tz).then((r) => { if (confirmed(r)) toast(t('Time and time zone {tz} set', { tz })); });
  } }, t('Set the time')),
  canUploadFirmware ? h('button', { class: 'btn', onclick: () => updFile.click() }, t('Install an update…')) : null,
  h('button', { class: 'btn danger', onclick: () => {
    if (confirm(t('Factory reset: the device goes back to new. EVERYTHING is erased: LEDs, screen corners, calibrations, IR remote, Hue pairing, SSH access, saved Wi-Fi networks (the pairing with the strip controller, MagicLink, is kept). The device then restarts and opens its setup network \"ambivisionpro\": everything will have to be set up again.\n\nContinue?'))) factoryReset();
  } }, t('Factory reset')),
), ...(canUploadFirmware ? [h('p', { class: 'hint' }, t('Update: choose the .ambi file (tools/release-firmware.sh). The device checks its signature before installing, then restarts (~1 min).'))] : []),
h('div', { id: 'updNew', class: 'upd-new', hidden: true }, h('p', { class: 'upd-text' }),
  h('button', { class: 'btn primary', onclick: installRelease }, t('Install'))),
h('div', { id: 'updProgress', class: 'upd-progress', hidden: true }, h('div', { class: 'upd-bar' }, h('span', {})), h('p', { class: 'upd-text' })));
// Newer version on GitHub, found by the box (status.release, server/releases.js): only when it serves this page
async function installRelease() {
  const r = status.release;
  if (!r || !confirm(t('Install version {v} (build {b}) now? The LEDs go off while the device restarts (~1 min).', { v: r.version, b: r.build }))) return;
  try { await api('/api/update/install', {}); } catch (e) { toast(e.message); }
}
function renderRelease() {
  const box = $('#updNew'), r = status.release;
  if (!box) return;
  box.hidden = !r || !!status.update; // once sent to the device, the progress bar takes over
  if (box.hidden) return;
  const p = { v: r.version, b: r.build }, busy = r.phase === 'downloading';
  box.querySelector('p').textContent = busy ? t('Downloading version {v} from GitHub…', p)
    : r.phase === 'failed' ? t('Version {v} (build {b}) could not be installed.', p)
    : S.updateAutomatically ? t('Version {v} (build {b}) is available. It installs by itself once the LEDs are off or in standby.', p)
    : t('Version {v} (build {b}) is available.', p);
  box.querySelector('p').classList.toggle('spin', busy);
  box.querySelector('button').hidden = busy;
}
// Update by file: sent to the server, which serves it to the device (the device checks the signature)
const updFile = h('input', { type: 'file', accept: '.ambi', hidden: true, onchange: async () => {
  const f = updFile.files[0];
  updFile.value = '';
  if (!f || !confirm(t('Install {file} on the device? It restarts afterwards (~1 min).', { file: f.name }))) return;
  try {
    const res = await fetch('/api/update', { method: 'POST', headers: { 'Content-Type': 'application/octet-stream' }, body: f });
    const j = await res.json();
    if (!res.ok) throw new Error(j.error || res.statusText);
    toast(t('Version {v} (build {b}) sent: the device checks and installs it', { v: j.version, b: j.build }));
  } catch (e) { toast(e.message); }
} });
$('#device').append(updFile);

// --- SSH maintenance access ---------------------------------------------------------------------------
const sshToggle = toggle({ key: 'ssh-on', label: t('SSH enabled'), hint: t('SSH server of the device (maintenance)'), onChange: (v) => cmd('sshEnabled', v) });
const debugToggle = toggle({ key: 'dbg-log', label: t('Detailed log'), hint: t('Diagnostics: slows the device down a little, switch it off afterwards'), onChange: (v) => cmd('debugLog', v) });
$('#sshToggle').append(sshToggle.el, debugToggle.el);
$('#sendSshPw').addEventListener('click', async () => {
  const pw = $('#sshPw').value;
  if (pw !== $('#sshPw2').value) return toast(t('The two passwords differ'));
  if (!isValidSshPassword(pw)) return toast(t('8 to 64 ASCII characters, no space or { }'));
  try {
    const current = S.ssh?.passwordSet ? $('#sshOld').value : undefined;
    if (S.ssh?.passwordSet && !current) return toast(t('Enter the current password'));
    $('#sshState').textContent = t('Sending…'); $('#sshState').classList.add('spin');
    await api('/api/ssh-password', { password: pw, current });
    $('#sshPw').value = ''; $('#sshPw2').value = ''; $('#sshOld').value = '';
    // Followed until the device reports its result (renderSsh)
    sshPending = { seq: S.ssh?.result?.seq ?? 0, wasSet: !!S.ssh?.passwordSet, at: Date.now() };
    renderSsh();
  } catch (e) { toast(e.message); }
});
// --- Strip controller (MagicLink) address -------------------------------------------------------------------
// Shown from the state the device reports (never from what was sent). While it searches for its controller,
// the state is read again every 10 s as long as the card is open.
function renderMagicLink() {
  const el = $('#mlAddr'); const ml = S.magicLink;
  el.classList.toggle('spin', !!ml && !ml.wifi && !ml.addr && !!ml.searching);
  el.textContent = !ml ? ''
    : ml.wifi ? t('Strip controller over Wi-Fi (MagicLink Wi-Fi)')
    : ml.addr ? t('Strip controller: {a}', { a: ml.addr })
    : ml.searching ? t('Searching for the strip controller…')
    : t('No strip controller address');
  $('#forgetMlAddr').hidden = !ml?.addr || !!ml.wifi;
}
setInterval(() => {
  if (S.magicLink?.searching && !S.magicLink.addr && status.online && $('#syncCard').open && !document.hidden) api('/api/refresh', {}).catch(() => {});
}, 10000);
async function setMagicLinkAddr(a) {
  const j = job(a ? t('Sending the address {a}…', { a }) : t('Forgetting the address…'));
  const r = await cmd('magicLinkAddr', a);
  if (!confirmed(r)) return j.end(); // send() already reported it
  // The device answered "Ok": wait for the state that carries the new address
  const seen = await readState() && (S.magicLink?.addr ?? '') === a;
  if (!seen) return j.end(t('The device did not report the new address: check it in a moment'));
  if (a) $('#mlAddrIn').value = '';
  j.end(a ? t('Address {a} set: the device connects to it', { a }) : t('Address forgotten: the device searches for its strip controller'));
}
$('#sendMlAddr').addEventListener('click', () => {
  const a = normalizeBtAddr($('#mlAddrIn').value);
  if (!a) return toast(t('Invalid Bluetooth address (expected: AA:BB:CC:DD:EE:FF)'));
  setMagicLinkAddr(a);
});
$('#forgetMlAddr').addEventListener('click', () => {
  if (confirm(t('Forget the strip controller address? The LEDs stop until the device finds it again (it tries the nearby Bluetooth devices).'))) setMagicLinkAddr('');
});

// --- Strip output: MagicLink or WLED ----------------------------------------------------------------------
// Shown from the state the device reports. "WLED" with no WLED state = firmware without WLED: choice hidden.
let stripPick = null; // output picked in the remote but not applied yet (WLED needs an address first)
function renderWled() {
  const w = S.wled;
  $('#stripOut').hidden = !w;
  const out = stripPick ?? (w?.enabled ? 'wled' : 'magiclink');
  setStripOut(out);
  $('#wledBox').hidden = out !== 'wled';
  $('#mlBox').hidden = out === 'wled';
  if (!w) return;
  if (!isEditing('wledAddr') && document.activeElement !== $('#wledAddrIn') && w.addr) $('#wledAddrIn').value = w.addr;
  $('#wledState').textContent = !w.enabled ? t('WLED not in use: the MagicLink drives the strip.')
    : w.online ? t('WLED {a} answers: {n} LEDs, version {v}.', { a: w.addr, n: w.leds, v: w.version || '?' })
    : t('WLED {a} does not answer (checked every 10 s): is it on, on the same Wi-Fi, at this address?', { a: w.addr });
}
const setStripOut = segmented($('#stripOut'), async (v) => {
  if (!S.wled) return;
  if (v === 'wled') {
    // the address is sent with "Use WLED at this address"; an address already known is used right away
    stripPick = 'wled';
    if (!S.wled.enabled && S.wled.addr) await setWled(true, S.wled.addr);
    renderWled();
    return;
  }
  stripPick = null;
  if (S.wled.enabled) await setWled(false);
  renderWled();
});
async function setWled(on, addr, mac) {
  const j = job(on ? t('Switching the strip output to WLED {a}…', { a: addr }) : t('Switching the strip output to the MagicLink…'));
  let r;
  try { r = await cmd('wled', on, addr, mac); } catch (e) { return j.end(e.message); }
  if (!confirmed(r)) return j.end();
  const seen = await readState() && !!S.wled?.enabled === on && (!on || S.wled.addr === addr);
  stripPick = null;
  renderWled();
  if (!seen) return j.end(t('The device did not report the new output: check it in a moment'));
  j.end(on ? t('WLED output in use: {a}', { a: addr }) : t('MagicLink output in use'));
}
// Search by the box (mDNS): the list stays until the next search; a tap uses that controller (with its MAC)
let wledScanAsked = false;
function renderWledFound() {
  const f = S.wledFound; const box = $('#wledFound');
  $('#scanWled').disabled = !!f?.scanning;
  if (!f || f.scanning || !wledScanAsked) { box.replaceChildren(); return; }
  box.replaceChildren(...(f.devices.length ? f.devices.map((d) => h('button', {
    class: `btn wide${S.wled?.enabled && S.wled.addr === d.ip ? ' active' : ''}`,
    onclick: () => setWled(true, d.ip, d.mac),
  }, `${d.name || 'WLED'} · ${d.ip} · ${t('{n} LEDs', { n: d.leds })}`)) : [h('p', { class: 'hint' }, t('No WLED controller found: is it on and on the same Wi-Fi as the box? You can also enter its address.'))]));
}
$('#scanWled').addEventListener('click', async () => {
  const j = job(t('Searching for WLED controllers…'));
  const r = await cmd('wledScan');
  if (!confirmed(r)) return j.end();
  wledScanAsked = true;
  // the search takes 3 s of listening plus up to 3 s of checks: state read until it is over (15 s at most)
  const until = Date.now() + 15000;
  do { await sleep(1500); await readState(); } while (S.wledFound?.scanning !== false && Date.now() < until);
  renderWledFound();
  if (S.wledFound?.scanning !== false) return j.end(t('The search did not finish: try again'));
  const n = S.wledFound.devices.length;
  j.end(n ? t('{n} WLED controller(s) found: tap one to use it', { n }) : t('No WLED controller found'));
});
// Phone numeric keypads in some languages only offer a comma: it becomes a dot while typing
$('#wledAddrIn').addEventListener('input', (e) => {
  const el = e.target;
  if (!el.value.includes(',')) return;
  const pos = el.selectionStart;
  el.value = el.value.replace(/,/g, '.');
  el.setSelectionRange(pos, pos);
});
$('#sendWled').addEventListener('click', () => {
  const a = normalizeIPv4($('#wledAddrIn').value);
  if (!a) return toast(t('Invalid IP address (expected: 192.168.1.50)'));
  setWled(true, a);
});
$('#wledAddrIn').addEventListener('input', () => touch('wledAddr'));

function renderSync() {
  const st = S.syncStats;
  $('#syncStats').textContent = st
    ? t('Camera {fps} fps, processing {ms} ms', { fps: st.camFps ?? '?', ms: st.camProcMs ?? '?' })
      + (st.camAgeMs > 0 ? t(', picture age {age} ms', { age: st.camAgeMs }) : '') + ' · '
      + t('{fps} frames/s to the LEDs · age when sent {age} ms · write {w} ms', { fps: st.fps, age: st.ageMs, w: st.frameMs })
    : t('No sync statistics yet (the device reports them every 30 s; original firmware: never).');
}

let sshPending = null; // { seq, wasSet, at }: password sent, result awaited
let sshTick = 0;
const SSH_RESULTS = {
  3: 'Password refused: 8 to 64 characters, no space or brace',
  5: 'Current password wrong',
  6: 'The device could not check the current password',
  7: 'Too many failures: try again in 5 minutes',
  8: 'Enter the current password',
  9: 'A change is already in progress',
};
function renderSsh() {
  const ssh = S.ssh;
  $('#sshCard').hidden = false;
  if (!ssh) { $('#sshState').textContent = t('The device does not report SSH: original firmware?'); return; }
  sshToggle.set(ssh.enabled);
  debugToggle.set(S.debugLog?.enabled);
  $('#sshOldField').hidden = !ssh.passwordSet;
  let text = ssh.passwordSet ? t('A password has already been set.') : t('No password set yet.');
  if (sshPending) {
    const r = ssh.result;
    if (r && r.seq > sshPending.seq) { // answer of the device (build 105 and later)
      sshPending = null;
      const msg = r.code === 0 ? t('SSH password changed') : t(SSH_RESULTS[r.code] || 'The device refused the password (code {c})', { c: r.code });
      toast(msg);
      text = `${msg}. ${text}`;
    } else if (!r && !sshPending.wasSet && ssh.passwordSet) { // older firmware: only the marker tells
      sshPending = null;
      toast(t('SSH password changed'));
    } else if (Date.now() - sshPending.at > 16000) {
      sshPending = null;
      text = `${t('No confirmation from the device: check its log, or try again.')} ${text}`;
    } else {
      text = t('Setting the password on the device…');
      clearTimeout(sshTick); sshTick = setTimeout(renderSsh, 1000); // the timeout above must show without new data
    }
  }
  $('#sshState').textContent = text;
  $('#sshState').classList.toggle('spin', !!sshPending);
}

// Update state reported by the device (English, see firmware/src/updater.cpp) -> interface language
function updateText(st) {
  const rules = [
    [/^checking$/, () => t('Looking for an update')],
    [/^downloading (\d+)/, (m) => t('Downloading build {b}', { b: m[1] })],
    [/^checking the signature of (\d+)/, (m) => t('Checking the signature of build {b}', { b: m[1] })],
    [/^installing (\d+)/, (m) => t('Installing build {b}', { b: m[1] })],
    [/^build (\d+) installed, restarting/, (m) => t('Build {b} installed, restarting', { b: m[1] })],
    [/^updated to build (\d+)/, (m) => t('Updated to build {b}', { b: m[1] })],
    [/^build (\d+) did not start, back to build (\d+)/, (m) => t('Build {a} did not start: back to build {b}', { a: m[1], b: m[2] })],
    [/^up to date \((\d+)\)/, (m) => t('Up to date (build {b})', { b: m[1] })],
    [/^build (\d+) available/, (m) => t('Build {b} available', { b: m[1] })],
    [/^error: (.*)/, (m) => t('Update failed: {why}', { why: m[1] })],
    [/^no source$/, () => t('No update source')],
    [/^idle$/, () => t('Nothing in progress')],
  ];
  for (const [re, f] of rules) { const m = st.match(re); if (m) return f(m); }
  return st;
}

// Progress of an update sent from this remote (status.update, followed by the server)
let updShown = null; const updDoneAt = {};
function renderUpdate() {
  const box = $('#updProgress');
  if (!box) return;
  const u = status.update;
  // Finished on the expected build: shown at 100 % for a moment, then hidden (a toast says it once)
  const success = u?.phase === 'finished' && S.build === u.build;
  if (success && updShown !== u.startedAt) {
    updShown = u.startedAt;
    toast(t('Updated to build {b}', { b: u.build }));
    setTimeout(renderUpdate, 3100);
  }
  box.hidden = !u || (success && Date.now() - (updDoneAt[u.startedAt] ??= Date.now()) > 3000);
  if (box.hidden) return;
  const mb = (n) => (n / 1048576).toFixed(1);
  const st = S.updateState || '';
  let pct = 0, text;
  if (u.phase === 'sent') { pct = 2; text = t('Build {b} sent, the device is getting ready…', { b: u.build }); }
  else if (u.phase === 'downloading') {
    pct = 5 + Math.round((u.sent / u.total) * 70);
    text = t('The device downloads build {b}: {p} % ({s} / {t} MB)', { b: u.build, p: Math.round((u.sent * 100) / u.total), s: mb(u.sent), t: mb(u.total) });
  } else if (u.phase === 'interrupted') { text = t('Download interrupted: the device will report the error'); }
  else if (u.phase === 'downloaded') {
    pct = /restarting/.test(st) || !status.online ? 90 : /installing/.test(st) ? 85 : 80;
    text = !status.online ? t('The device restarts on build {b}…', { b: u.build }) : updateText(st);
  } else if (u.phase === 'finished') {
    pct = 100;
    text = S.build === u.build ? t('Updated to build {b}', { b: u.build }) : updateText(st);
  }
  else { text = t('No answer from the device for 6 min: check its state in Settings'); }
  box.querySelector('.upd-bar span').style.width = `${pct}%`;
  box.querySelector('.upd-bar').classList.toggle('failed', /^error|did not start/.test(st) || u.phase === 'interrupted' || u.phase === 'timeout');
  box.querySelector('.upd-text').textContent = text;
}

function renderSettings() {
  renderUpdate();
  renderRelease();
  renderDevices();
  renderMotion();
  applyAll.set(S.misc.applyAutomationToAll);
  renderHue();
  renderSsh();
  renderSync();
  renderMatter();
  renderMagicLink();
  renderWled();
  renderWledFound();
  autoUpd.set(S.updateAutomatically);
  // the device sets its clock over the Internet (NTP): the button is only for a device without Internet access
  $('#setTimeBtn').hidden = !!S.deviceTime?.ntp;
  kv.replaceChildren(...[
    [t('Model / firmware'), S.deviceName || '—'],
    [t('Address'), boxLabel() || '—'],
    ['Transport', (status.transport || 'udp').toUpperCase()],
    [t('Wi-Fi network'), S.networkName || '—'],
    [t('Device time'), S.deviceTime ? `${new Date((S.deviceTime.epoch * 1000) + (Date.now() - S.deviceTime.at)).toLocaleString(LANG === 'fr' ? 'fr-FR' : 'en-GB', { timeZone: S.deviceTime.tz || 'UTC', dateStyle: 'short', timeStyle: 'short' })} (${S.deviceTime.tz || '?'}${S.deviceTime.ntp ? t(', synchronised over the Internet') : ''})` : '—'],
    [t('Firmware build'), S.build ?? '—'],
    [t('Update'), S.updateState ? updateText(S.updateState) : '—'],
    [t('Link quality'), S.linkQuality ?? '—'],
  ].flatMap(([k, v]) => [h('dt', {}, k), h('dd', {}, String(v))]));
}

// Log of the exchanges
const logEl = $('#log');
function addLog(e) {
  const line = h('div', { class: e.level }, `${new Date(e.t).toLocaleTimeString()} ${{ tx: '→', rx: '←', error: '!' }[e.level] || '·'} ${e.msg.replace(/\n/g, '⏎')}`);
  logEl.append(line);
  while (logEl.childElementCount > 300) logEl.firstChild.remove();
  logEl.scrollTop = logEl.scrollHeight;
}

// ------------------------------------------------------------------------------------------------
// Synchronisation with the server
// ------------------------------------------------------------------------------------------------
let boxLedsType = null; // LED type read back from the device (reference to confirm a change)
const stateWaiters = [];
/** Asks the device for its full state ("5") and resolves true when a NEW state has arrived (false: timeout). */
function readState(timeout = 4000) {
  return new Promise((resolve) => {
    const tm = setTimeout(() => { const i = stateWaiters.indexOf(f); if (i >= 0) stateWaiters.splice(i, 1); resolve(false); }, timeout);
    const f = () => { clearTimeout(tm); resolve(true); };
    stateWaiters.push(f);
    api('/api/refresh', {}).catch(() => {});
  });
}
function applyStatus(s) {
  status = s;
  if (s.state && s.stateVersion !== stateVersion) {
    stateVersion = s.stateVersion;
    queueMicrotask(() => stateWaiters.splice(0).forEach((f) => f()));
    const incoming = { ...s.state };
    if (isEditing('mode')) for (const k of MODE_KEYS) delete incoming[k];
    merge(S, incoming);
    noteUserState(S);
    if (s.state.ledsType) boxLedsType = s.state.ledsType;
    if (S.currentMode !== MODE.TURN_OFF) S.lastOnMode = S.currentMode;
  }
  const pill = $('#statusPill');
  pill.classList.toggle('on', !!s.online);
  pill.classList.toggle('off', !s.online && !!s.ip);
  $('#statusText').textContent = s.online ? (S.deviceName || t('Connected')) : (s.ip ? t('Offline') : t('Searching…'));
  renderAll();
}
// --- Connection card: until a device answers, the home screen says what is going on -----------------
// Searching (spinner) for the first seconds, then what to check; the system blocking the local network
// (macOS asks once per app) is said as such, since nothing else would explain it.
const SEARCH_GRACE_MS = 10000;
let offlineSince = 0;
function renderConnect(s) {
  const card = $('#connectCard');
  const show = !s.online;
  document.body.classList.toggle('no-device', show);
  card.hidden = !show;
  if (!show) { offlineSince = 0; return; }
  offlineSince ||= Date.now();
  const searchAgain = h('button', { class: 'btn primary', onclick: async (e) => {
    e.target.disabled = true;
    offlineSince = Date.now();
    renderConnect(status);
    try { await api('/api/discover', {}); } catch (err) { toast(err.message); }
    e.target.disabled = false;
  } }, t('Search again'));
  const byAddress = h('button', { class: 'btn', onclick: () => { go('settings'); $('#manualIp').focus(); } }, t('Enter its address'));
  card.classList.toggle('warn', !!s.blocked);
  if (s.blocked) {
    card.replaceChildren(
      h('h3', {}, t('The local network is blocked for this app')),
      h('p', { class: 'explain' }, t('The system does not let the app talk to devices on your network, so it cannot find the AmbiVision.')),
      h('ul', {},
        h('li', {}, t('On a Mac: System Settings → Privacy & Security → Local Network, turn AmbiVision Pro on.')),
        h('li', {}, t('The box is found a few seconds later, no restart needed.'))),
      h('div', { class: 'btns' }, searchAgain));
  } else if (Date.now() - offlineSince < SEARCH_GRACE_MS) {
    card.replaceChildren(h('h3', { class: 'spin' }, s.ip ? t('Connecting to AmbiVision ({ip})…', { ip: boxHost(s) }) : t('Looking for your AmbiVision on the network…')));
  } else {
    card.replaceChildren(
      h('h3', {}, s.ip ? t('AmbiVision ({ip}) is not answering', { ip: boxLabel(s) }) : t('No AmbiVision found yet')),
      h('ul', {},
        h('li', {}, t('Is the box plugged in? Its front LED is green when it is ready.')),
        h('li', {}, t('Is this device on the same Wi-Fi as the box? A guest network blocks it.')),
        h('li', {}, t('A new or reset box is not on your Wi-Fi yet: join the "ambivisionpro" Wi-Fi, then set it up in Settings.'))),
      h('div', { class: 'btns' }, ...(s.onBox ? [] : [searchAgain, byAddress])));
  }
}

function renderAll() {
  renderConnect(status);
  renderHome();
  renderLeds();
  renderCapture();
  renderProfiles();
  renderSettings();
}

function connectEvents() {
  const es = new EventSource('/api/events');
  es.addEventListener('status', (e) => applyStatus(JSON.parse(e.data)));
  es.addEventListener('log', (e) => addLog(JSON.parse(e.data)));
  es.addEventListener('image', (e) => onImage(JSON.parse(e.data).version));
  es.onerror = () => {
    $('#statusText').textContent = t('Server unreachable');
    $('#statusPill').className = 'status off';
  };
}
api('/api/log').then((l) => l.forEach(addLog)).catch(() => {});
renderAll();
connectEvents();
// ------------------------------------------------------------------------------------------------
// Updates of the desktop app (Electron only: desktop/updater.js through desktop/preload.cjs)
// ------------------------------------------------------------------------------------------------
// The app checks GitHub Releases at start-up and every 4 hours. Windows / Linux AppImage: download in the
// background (progress bar), then a banner "Restart to update". macOS and .deb: a banner opening the release
// page. A check asked from the menu always ends with a message; an automatic one is silent when nothing is new.
function desktopUpdates(u) {
  let checkJob = null, dlJob = null, installJob = null;
  const bar = h('div', { class: 'app-update', role: 'status', hidden: true });
  document.body.append(bar);
  const banner = (text, ...buttons) => {
    bar.replaceChildren(h('span', {}, text), h('span', { class: 'btns' }, ...buttons,
      h('button', { class: 'btn', onclick: () => { bar.hidden = true; } }, t('Later'))));
    bar.hidden = false;
  };
  const endAll = (msg) => { for (const j of [checkJob, dlJob, installJob]) j?.end(); checkJob = dlJob = installJob = null; if (msg) toast(msg); };
  function show(s) {
    if (!s) return;
    switch (s.phase) {
      case 'checking':
        if (s.manual && !checkJob) checkJob = job(t('Checking for updates…'));
        break;
      case 'none':
        checkJob?.end(); checkJob = null;
        if (s.manual) toast(t('AmbiVision Pro {version} is up to date', { version: s.current }));
        break;
      case 'available':
        endAll();
        banner(t('AmbiVision Pro {version} is available (you have {current}).', s),
          h('button', { class: 'btn primary', onclick: async () => {
            bar.hidden = true;
            toast((await u.openReleasePage()) ? t('Release page opened in your browser') : t('Release page unknown'));
          } }, t('Download')));
        break;
      case 'downloading':
        checkJob?.end(); checkJob = null;
        dlJob ??= job(t('Downloading update {version}…', s));
        dlJob.set(t('Downloading update {version}… {percent} %', { version: s.version, percent: s.percent ?? 0 }), s.percent ?? 0);
        break;
      case 'ready':
        endAll();
        banner(t('AmbiVision Pro {version} is downloaded. It installs when the app restarts.', s),
          h('button', { class: 'btn primary', onclick: async () => {
            bar.hidden = true;
            installJob = job(t('Restarting to install {version}…', s));
            if (!(await u.install())) endAll(t('No downloaded update to install'));
          } }, t('Restart now')));
        break;
      case 'installing':
        installJob ??= job(t('Restarting to install {version}…', s));
        break;
      case 'updated':
        if (sessionStorage.getItem('ambi.updated') !== s.current) {
          sessionStorage.setItem('ambi.updated', s.current);
          toast(t('Updated to AmbiVision Pro {current}', s));
        }
        break;
      case 'error':
        endAll(s.manual ? t('Update failed: {why}', { why: s.error ? t(s.error) : '?' }) : null);
        break;
    }
  }
  u.onState(show);
  u.get().then(show).catch(() => {});
}
if (window.ambiDesktop?.update) desktopUpdates(window.ambiDesktop.update);

