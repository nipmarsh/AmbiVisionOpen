import { test } from 'node:test';
import assert from 'node:assert/strict';
import { MODE, SUBMODE_MOOD } from '../../../public/protocol.js';
import {
  levelToPct, pctToLevel, hsToRgb, rgbToHs, xyToRgb, rgbToXy, miredsToRgb, colorFromMatter, matterFromBox, commandsFor,
} from '../mapping.js';

const near = (a, b, tol, msg) => assert.ok(Math.abs(a - b) <= tol, `${msg}: ${a} vs ${b}`);

test('level <-> percent', () => {
  assert.equal(levelToPct(254), 100);
  assert.equal(levelToPct(1), 1);
  assert.equal(levelToPct(127), 50);
  assert.equal(pctToLevel(100), 254);
  assert.equal(pctToLevel(0), 1);
  for (const p of [1, 20, 50, 80, 100]) assert.equal(levelToPct(pctToLevel(p)), p);
});

test('hue/saturation round trip on primaries', () => {
  assert.deepEqual(hsToRgb(0, 254), { r: 255, g: 0, b: 0 });
  assert.deepEqual(hsToRgb(0, 0), { r: 255, g: 255, b: 255 });
  const g = hsToRgb(Math.round(254 / 3), 254);
  assert.ok(g.g === 255 && g.r < 5 && g.b < 5, JSON.stringify(g));
  for (const c of [{ r: 255, g: 0, b: 0 }, { r: 0, g: 0, b: 255 }, { r: 255, g: 128, b: 0 }]) {
    const back = (({ hue, saturation }) => hsToRgb(hue, saturation))(rgbToHs(c));
    for (const k of ['r', 'g', 'b']) near(back[k], c[k], 4, `${JSON.stringify(c)} ${k}`);
  }
});

test('xy round trip, and the D65 white point gives white', () => {
  const w = xyToRgb(20542, 21547);
  for (const k of ['r', 'g', 'b']) near(w[k], 255, 3, `white ${k}`);
  for (const c of [{ r: 255, g: 0, b: 0 }, { r: 0, g: 255, b: 0 }, { r: 255, g: 128, b: 0 }]) {
    const { x, y } = rgbToXy(c);
    const back = xyToRgb(x, y);
    for (const k of ['r', 'g', 'b']) near(back[k], c[k], 4, `${JSON.stringify(c)} ${k}`);
  }
});

test('colour temperature: warm is red-heavy, 6500 K is near white', () => {
  const warm = miredsToRgb(1e6 / 2700);
  assert.ok(warm.r === 255 && warm.b < warm.g && warm.g < warm.r, JSON.stringify(warm));
  const d65 = miredsToRgb(1e6 / 6500);
  for (const k of ['r', 'g', 'b']) near(d65[k], 250, 10, `6500 K ${k}`);
});

test('colorFromMatter follows colorMode', () => {
  assert.deepEqual(colorFromMatter({ colorMode: 0, currentHue: 0, currentSaturation: 254 }), { r: 255, g: 0, b: 0 });
  assert.equal(colorFromMatter({ colorMode: 1, currentX: 20542, currentY: 21547 }).g >= 252, true);
  assert.equal(colorFromMatter({ colorMode: 2, colorTemperatureMireds: 370 }).r, 255);
});

test('matterFromBox: one device per mode, shared brightness', () => {
  const m = matterFromBox({ currentMode: MODE.CAPTURE, overallBrightness: 80, moodColor: { r: 255, g: 0, b: 0 } });
  assert.deepEqual(m.ambilight, { on: true, level: 203 });
  assert.equal(m.ambiance.on, false);
  assert.equal(m.ambiance.level, 203);
  assert.equal(m.ambiance.color.hue, 0);
  assert.equal(m.ambiance.color.saturation, 254);
  assert.equal(m.music.on, false);
  assert.equal(matterFromBox({ currentMode: MODE.TURN_OFF, overallBrightness: 0 }).ambilight.level, null);
  assert.equal(matterFromBox({ currentMode: MODE.AUDIO }).music.on, true);
});

test('commandsFor: switching on sets the mode and its submode', () => {
  const st = { currentMode: MODE.TURN_OFF, captureMode: 3, moodMode: SUBMODE_MOOD.RELAX, audioMode: 2 };
  assert.deepEqual(commandsFor(st, 'ambilight', { on: true }), [{ name: 'setMode', args: [MODE.CAPTURE] }, { name: 'setSubmode', args: [3] }]);
  assert.deepEqual(commandsFor(st, 'music', { on: true }), [{ name: 'setMode', args: [MODE.AUDIO] }, { name: 'setSubmode', args: [2] }]);
  assert.deepEqual(commandsFor({ ...st, currentMode: MODE.CAPTURE }, 'ambilight', { on: true }), []);
});

test('commandsFor: switching off only stops its own mode', () => {
  assert.deepEqual(commandsFor({ currentMode: MODE.CAPTURE }, 'ambilight', { on: false }), [{ name: 'turnOff', args: [] }]);
  assert.deepEqual(commandsFor({ currentMode: MODE.CAPTURE }, 'ambiance', { on: false }), []);
});

test('commandsFor: a colour makes the mood colour fixed (MANUAL)', () => {
  const red = { r: 255, g: 0, b: 0 };
  assert.deepEqual(commandsFor({ currentMode: MODE.CAPTURE, moodMode: SUBMODE_MOOD.RAINBOW }, 'ambiance', { color: red, on: true }), [
    { name: 'setColor', args: [red] },
    { name: 'setMode', args: [MODE.MOOD] }, { name: 'setSubmode', args: [SUBMODE_MOOD.MANUAL] },
  ]);
  assert.deepEqual(commandsFor({ currentMode: MODE.MOOD, moodMode: SUBMODE_MOOD.RAINBOW }, 'ambiance', { color: red }), [
    { name: 'setColor', args: [red] }, { name: 'setSubmode', args: [SUBMODE_MOOD.MANUAL] },
  ]);
  assert.deepEqual(commandsFor({ currentMode: MODE.MOOD }, 'ambilight', { level: 127 }), [{ name: 'overallBrightness', args: [50] }]);
});
