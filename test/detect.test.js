// Tests of the corner detection on synthetic 640×480 photos.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { detectScreen } from '../tools/detect-ref.js';
import { sortTrackingPoints } from '../public/protocol.js';

function rng(seed) { let s = seed; return () => ((s = (s * 1664525 + 1013904223) >>> 0) / 4294967296); }

function inside(poly, x, y) {
  let c = false;
  for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
    const [xi, yi] = poly[i]; const [xj, yj] = poly[j];
    if ((yi > y) !== (yj > y) && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) c = !c;
  }
  return c;
}

/** Builds a photo: background, screen (quad), lamp / window / content / noise options. */
function photo({ quad, W = 640, H = 480, screen = [235, 235, 230], bg = 35, gradient = 0, lamp = null, window: win = null, content = false, noise = 8, seed = 1, screenOn = true, warp = null }) {
  const r = rng(seed);
  const data = new Uint8ClampedArray(W * H * 4);
  for (let y = 0; y < H; y++) {
    for (let x = 0; x < W; x++) {
      let v = [bg + gradient * (x / W), bg + gradient * (x / W), bg + gradient * (x / W)];
      if (win && x >= win[0] && x < win[2] && y >= win[1] && y < win[3]) v = [200, 205, 215];
      if (lamp && Math.hypot(x - lamp[0], y - lamp[1]) < lamp[2]) v = [255, 250, 220];
      if (screenOn) {
        // 2×2 anti-aliasing
        let k = 0;
        for (const [ox, oy] of [[0.25, 0.25], [0.75, 0.25], [0.25, 0.75], [0.75, 0.75]]) {
          const [qx, qy] = warp ? warp(x + ox, y + oy) : [x + ox, y + oy];
          if (inside(quad, qx, qy)) k++;
        }
        if (k) {
          let s = screen;
          if (content && Math.abs(x - 320) < 40 && Math.abs(y - 240) < 25) s = [20, 20, 20]; // sous-titre / logo sombre
          v = v.map((c, i) => (c * (4 - k) + s[i] * k) / 4);
        }
      }
      const i = (y * W + x) * 4;
      for (let c = 0; c < 3; c++) data[i + c] = v[c] + (r() - 0.5) * 2 * noise;
      data[i + 3] = 255;
    }
  }
  return { width: W, height: H, data };
}

function maxErr(found, truth) {
  const a = sortTrackingPoints(found);
  const b = sortTrackingPoints(truth.map(([x, y]) => ({ x, y })));
  return Math.max(...a.map((p, i) => Math.hypot(p.x - b[i].x, p.y - b[i].y)));
}

const QUADS = {
  face: [[150, 110], [500, 120], [490, 330], [160, 345]],
  perspective: [[90, 140], [560, 80], [600, 400], [60, 360]],
  small: [[250, 190], [400, 195], [395, 290], [255, 285]],
  rotated: [[180, 60], [520, 120], [460, 420], [120, 360]],
};

for (const [name, quad] of Object.entries(QUADS)) {
  test(`white screen, dark room — ${name}`, () => {
    const res = detectScreen(photo({ quad, seed: 3 }));
    assert.ok(res.ok, res.reason);
    const e = maxErr(res.corners, quad);
    assert.ok(e < 1.5, `error ${e.toFixed(1)} px`);
    assert.ok(res.confidence > 0.85, `confiance ${res.confidence}`);
  });
}

test('lit room + gradient + dark content on the screen', () => {
  const quad = QUADS.perspective;
  const res = detectScreen(photo({ quad, bg: 90, gradient: 50, content: true, noise: 12, seed: 7 }));
  assert.ok(res.ok, res.reason);
  const e = maxErr(res.corners, quad);
  assert.ok(e < 1.5, `error ${e.toFixed(1)} px`);
});

function blur(img, passes = 3) {
  const { width: W, height: H } = img; let d = img.data;
  for (let p = 0; p < passes; p++) {
    const o = new Uint8ClampedArray(d.length);
    for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) for (let c = 0; c < 4; c++) {
      let s = 0; let n = 0;
      for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
        const xx = x + dx; const yy = y + dy; if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
        s += d[(yy * W + xx) * 4 + c]; n++;
      }
      o[(y * W + x) * 4 + c] = s / n;
    }
    d = o;
  }
  return { width: W, height: H, data: d };
}

test('blurry, dim and noisy photo', () => {
  const quad = QUADS.rotated;
  const res = detectScreen(blur(photo({ quad, screen: [150, 140, 120], bg: 45, noise: 20, seed: 21 }), 4));
  assert.ok(res.ok, res.reason);
  const e = maxErr(res.corners, quad);
  assert.ok(e < 2, `error ${e.toFixed(1)} px`);
});

test('very bright window at the edge: 1-photo mode', () => {
  const quad = QUADS.small;
  const res = detectScreen(photo({ quad, window: [0, 0, 120, 480], lamp: [560, 420, 50], bg: 60, seed: 11 }));
  assert.ok(res.ok, res.reason);
  assert.ok(maxErr(res.corners, quad) < 1.5);
});

test('lamp on next to the screen (1 photo)', () => {
  const quad = QUADS.face;
  const res = detectScreen(photo({ quad, lamp: [585, 60, 35], seed: 9 }));
  assert.ok(res.ok, res.reason);
  assert.ok(maxErr(res.corners, quad) < 1.5);
});

test('very bright window at the edge: 2-photo mode (white − black)', () => {
  const quad = QUADS.small;
  const opts = { quad, window: [0, 0, 120, 480], lamp: [560, 420, 50], bg: 60, seed: 11 };
  const white = photo({ ...opts });
  const black = photo({ ...opts, screen: [25, 25, 25], seed: 12 });
  const res = detectScreen(white, black);
  assert.ok(res.ok, res.reason);
  const e = maxErr(res.corners, quad);
  assert.ok(e < 1.5, `error ${e.toFixed(1)} px`);
});

test('photo at another resolution (320×240) -> coordinates brought back to 640×480', () => {
  const quad = QUADS.rotated.map(([x, y]) => [x / 2, y / 2]);
  const res = detectScreen(photo({ quad, W: 320, H: 240, seed: 5 }));
  assert.ok(res.ok);
  assert.ok(maxErr(res.corners, QUADS.rotated) < 2.5);
});

test('screen off: explicit failure', () => {
  const res = detectScreen(photo({ quad: QUADS.face, screenOn: false, seed: 2 }));
  assert.equal(res.ok, false);
});

// Device camera: fisheye lens (barrel distortion) -> curved screen edges.
// Real photo: edges bulging by ~10-15 px; a refinement with straight lines extended the central part
// of the edges and put the corners 10 to 17 px outside the screen.
test('fisheye camera: curved edges, corners on the real corner', () => {
  const c = [320, 240]; const k = 0.22; const R2 = 320 * 320;
  // photo pixel (distorted) -> scene point (undistorted)
  const undistort = (x, y) => { const dx = x - c[0]; const dy = y - c[1]; const f = 1 + (k * (dx * dx + dy * dy)) / R2; return [c[0] + dx * f, c[1] + dy * f]; };
  // scene point -> photo pixel (fixed-point inversion)
  const distort = ([X, Y]) => {
    let x = X; let y = Y;
    for (let i = 0; i < 50; i++) { const [ux, uy] = undistort(x, y); x -= (ux - X) * 0.7; y -= (uy - Y) * 0.7; }
    return [x, y];
  };
  const scene = [[150, 150], [500, 95], [690, 290], [40, 345]];
  const truth = scene.map(distort);
  const res = detectScreen(photo({ quad: scene, warp: undistort, bg: 25, noise: 6, seed: 5 }));
  assert.ok(res.ok, res.reason);
  const e = maxErr(res.corners, truth);
  assert.ok(e < 3, `error ${e.toFixed(1)} px (truth ${truth.map(([x, y]) => `${x.toFixed(0)},${y.toFixed(0)}`).join(' ')}; found ${res.corners.map((p) => `${p.x},${p.y}`).join(' ')})`);
});

test('fisheye: the distortion is recovered from the detection photo', async () => {
  const { undistort, distort } = await import('../public/lens.js');
  const { estimateK } = await import('../tools/lens-fit-ref.js');
  for (const k0 of [-0.18, -0.1]) {
    const real = [[110, 85], [530, 85], [530, 395], [110, 395]];
    // photo pixel -> real point: a real rectangular screen looks bulged
    const warp = (x, y) => { const p = undistort({ x, y }, k0); return [p.x, p.y]; };
    const bright = photo({ quad: real, warp, seed: 3 });
    const dark = photo({ quad: real, warp, seed: 4, screenOn: false });
    const r = detectScreen(bright, dark);
    assert.ok(r.ok && r.edges.every((e) => e.length >= 10), 'edges sampled');
    const est = estimateK(r.edges);
    assert.ok(est.ok && Math.abs(est.k - k0) <= 0.02, `k0=${k0} estimated ${est.k}`);
    // the detected corners are those of the photo (distorted)
    const truth = real.map(([x, y]) => { const p = distort({ x, y }, k0); return [p.x, p.y]; });
    assert.ok(maxErr(r.corners, truth) < 4, `coins ${maxErr(r.corners, truth)}`);
  }
  // photo without distortion: nothing to correct
  const r0 = detectScreen(photo({ quad: QUADS.face, seed: 5 }), photo({ quad: QUADS.face, seed: 6, screenOn: false }));
  assert.equal(estimateK(r0.edges).k, 0);
});

test('1280×720 photo: corners returned in the logical 640×480 frame', () => {
  // screen whose logical corners are QUADS.face, photographed at 1280×720 (×2, −60 logical rows)
  const real = QUADS.face.map(([x, y]) => [x * 2, (y - 60) * 2]);
  const bright = photo({ quad: real, W: 1280, H: 720, seed: 9 });
  const dark = photo({ quad: real, W: 1280, H: 720, seed: 10, screenOn: false });
  const r = detectScreen(bright, dark);
  assert.ok(r.ok);
  assert.ok(maxErr(r.corners, QUADS.face) < 2, `error ${maxErr(r.corners, QUADS.face)}`);
});
