// Tests of the calibration by model identification, on realistic simulated systems:
// non-linear response, sRGB encoding, cross-talk between channels, noise, inverted gain, LED exponent.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import {
  calibrateCamera, meanColor, chroma, srgbToLinear, linearToLab, leastSquares, solve,
} from '../tools/calib-ref.js';

function rng(seed) { let s = seed; return () => ((s = (s * 1664525 + 1013904223) >>> 0) / 4294967296); }
const enc = (l) => 255 * (l <= 0.0031308 ? 12.92 * l : 1.055 * Math.max(0, l) ** (1 / 2.4) - 0.055);

/**
 * Simulated camera: screen white (linear) × cast, each gain acts exponentially (digital gain),
 * cross-talk matrix, sRGB encoding, ±noise in 8 bits.
 */
function fakeCamera({ cast = [0.92, 0.78, 0.52], slope = [1, 1, 1], crosstalk = 0.08, noise = 0.8, effect = true, seed = 1 } = {}) {
  const r = rng(seed);
  let g = [0, 0, 0];
  const X = [[1 - 2 * crosstalk, crosstalk, crosstalk], [crosstalk, 1 - 2 * crosstalk, crosstalk], [crosstalk, crosstalk, 1 - 2 * crosstalk]];
  let applied = 0;
  return {
    get applied() { return applied; },
    apply: async (gains) => { applied++; g = [gains.gainR, gains.gainG, gains.gainB]; },
    measure: async () => {
      const lin0 = cast.map((v, i) => v * (effect ? Math.exp((slope[i] * g[i]) / 140) : 1));
      const lin = X.map((row) => row.reduce((a, x, k) => a + x * lin0[k], 0));
      const [R, Gr, B] = lin.map((l) => Math.min(249, enc(Math.min(1, l)) + (r() - 0.5) * 2 * noise));
      return { r: R, g: Gr, b: B };
    },
  };
}

test('colorimetry: sRGB and CIELAB', () => {
  assert.ok(Math.abs(srgbToLinear(255) - 1) < 1e-9);
  assert.ok(Math.abs(srgbToLinear(128) - 0.2158) < 1e-3);
  const w = linearToLab([1, 1, 1]);
  assert.ok(Math.abs(w.L - 100) < 0.1 && w.C < 0.1, JSON.stringify(w));
  assert.ok(chroma([0.2, 0.2, 0.2]) < 0.1);           // grey: neutral whatever the intensity
  assert.ok(chroma([0.5, 0.4, 0.25]) > 10);           // warm: clear cast
});

test('regression: finds a known linear model', () => {
  const X = [[1, 0, 0], [1, 1, 0], [1, 0, 1], [1, 2, 3], [1, -1, 2]];
  const y = X.map(([a, b, c]) => 2 * a + 3 * b - 0.5 * c);
  const coef = leastSquares(X, y);
  assert.deepEqual(coef.map((v) => +v.toFixed(6)), [2, 3, -0.5]);
  assert.deepEqual(solve([[2, 1], [1, 3]], [3, 5]).map((v) => +v.toFixed(6)), [0.8, 1.4]);
});

test('camera: warm cast neutralised (C* < 2) in few photos', async () => {
  const cam = fakeCamera({ seed: 3 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: 0, gainG: 0, gainB: 0 } });
  assert.ok(res.ok, res.reason);
  assert.ok(res.chromaAfter < 2, `C* ${res.chromaAfter}`);
  assert.ok(res.chromaBefore > 10, `C* avant ${res.chromaBefore}`);
  assert.ok(res.measurements <= 10, `${res.measurements} photos`);
});

test('camera: blue gain wired backwards and strong cross-talk', async () => {
  const cam = fakeCamera({ slope: [1, 0.7, -1.3], crosstalk: 0.15, seed: 5 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: 0, gainG: 0, gainB: 0 } });
  assert.ok(res.ok, res.reason);
  assert.ok(res.chromaAfter < 2, `C* ${res.chromaAfter}`);
  assert.ok(res.gains.gainB < 0, 'the blue gain must go negative');
});

// Real case (real device): initial gains R −51 · G −14 · B +100, white seen as R 162 · G 161 · B 151,
// moderate gain effect (R −50 -> 162 → 148). Blue is AT ITS LIMIT: the only way out is to lower R and G.
// A solve with a fixed luminance target + gains simply clipped at the bounds was stuck at C* ~7.
test('camera: blue gain at its limit -> lowers red and green (bounded least squares)', async () => {
  const k = 0.56; // gain effect ≈ real: exp(0.56·g/140)
  const cam = fakeCamera({ cast: [0.45, 0.38, 0.2], slope: [k, k, k], crosstalk: 0.03, noise: 0.8, seed: 17 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: -51, gainG: -14, gainB: 100 }, gainLimit: 100 });
  assert.ok(res.chromaBefore > 4, `C* avant ${res.chromaBefore}`);
  assert.ok(res.ok, `${res.reason} (C* ${res.chromaAfter})`);
  assert.ok(res.chromaAfter < 2, `C* ${res.chromaAfter}`);
  assert.ok(res.gains.gainB >= 95, `gain B ${res.gains.gainB}`);
  for (const kk of ['gainR', 'gainG', 'gainB']) assert.ok(Math.abs(res.gains[kk]) <= 100);
});

test('camera: never worse than at the start, even with huge noise', async () => {
  const cam = fakeCamera({ noise: 25, seed: 9 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: 0, gainG: 0, gainB: 0 } });
  assert.ok(res.chromaAfter <= res.chromaBefore + 1e-9);
});

test('camera: gains without effect -> stop and back to the initial setting', async () => {
  const cam = fakeCamera({ effect: false });
  const res = await calibrateCamera({ ...cam, gains: { gainR: 5, gainG: 0, gainB: -5 } });
  assert.equal(res.ok, false);
  assert.ok(res.noEffect);
  assert.deepEqual(res.gains, { gainR: 5, gainG: 0, gainB: -5 });
});

test('measurement: mean inside the screen and on the wall ring (in linear)', () => {
  const W = 640; const H = 480; const data = new Uint8ClampedArray(W * H * 4);
  const corners = [{ x: 200, y: 150 }, { x: 440, y: 150 }, { x: 440, y: 330 }, { x: 200, y: 330 }];
  for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
    const i = (y * W + x) * 4; const inS = x >= 200 && x < 440 && y >= 150 && y < 330;
    data.set(inS ? [220, 200, 160, 255] : [60, 70, 90, 255], i);
  }
  const img = { width: W, height: H, data };
  const s = meanColor(img, corners, 0.7);
  assert.deepEqual([s.r, s.g, s.b].map(Math.round), [220, 200, 160]);
  const ring = meanColor(img, corners, 1.1, 1.5);
  assert.deepEqual([ring.r, ring.g, ring.b].map(Math.round), [60, 70, 90]);
});

test('camera: white screen close to saturation -> probes downwards, no failure', async () => {
  // very bright white (≈ 245/255): an upward probe would saturate red
  const cam = fakeCamera({ cast: [0.98, 0.86, 0.62], seed: 13 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: 0, gainG: 0, gainB: 0 } });
  assert.ok(res.ok, res.reason);
  assert.ok(res.chromaAfter < 2, `C* ${res.chromaAfter}`);
  assert.ok(!res.history.some((h) => h.unreliable), 'no saturated measurement expected');
});

test('camera: saturated screen at the start -> automatic exposure then calibration', async () => {
  const cam = fakeCamera({ cast: [1.6, 1.5, 1.4], seed: 14 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: 0, gainG: 0, gainB: 0 }, gainLimit: 100 });
  assert.ok(res.history.some((h) => /Auto exposure/.test(h.label)), 'automatic exposure expected');
  assert.ok(res.ok, res.reason);
  assert.ok(res.chromaAfter < 2, `C* ${res.chromaAfter}`);
  assert.ok(Number.isFinite(res.chromaBefore), 'C* "before" = 1st usable measurement');
});

test('camera: screen saturated even with the gains at their lowest -> explicit advice', async () => {
  const cam = fakeCamera({ cast: [6, 6, 6], seed: 14 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: 0, gainG: 0, gainB: 0 } });
  assert.equal(res.ok, false);
  assert.ok(res.saturated);
  assert.match(res.reason, /saturates/);
});

test('camera: gains limited to ±60 by default -> never beyond, step finished even if partial', async () => {
  const k = 0.56;
  const cam = fakeCamera({ cast: [0.45, 0.38, 0.2], slope: [k, k, k], crosstalk: 0.03, noise: 0.8, seed: 17 });
  const res = await calibrateCamera({ ...cam, gains: { gainR: -100, gainG: -14, gainB: 100 } });
  for (const kk of ['gainR', 'gainG', 'gainB']) assert.ok(Math.abs(res.gains[kk]) <= 60, `${kk} ${res.gains[kk]}`);
  assert.ok(res.completed, 'step finished');
  assert.ok(res.chromaAfter <= res.chromaBefore + 1e-9);
});
