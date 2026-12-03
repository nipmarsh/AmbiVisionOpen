// Lens distortion (public/lens.js): model, inverse, estimation from curved edges.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { distort, undistort, curvedEdge, kToWire, kFromWire } from '../public/lens.js';
import { estimateK, lineResidual } from '../tools/lens-fit-ref.js';

const near = (a, b, tol) => Math.abs(a - b) <= tol;

test('distort / undistort: round trip', () => {
  for (const k of [-0.3, -0.12, 0, 0.1]) {
    for (const p of [{ x: 10, y: 10 }, { x: 600, y: 50 }, { x: 320, y: 240 }, { x: 100, y: 470 }]) {
      const q = undistort(distort(p, k), k);
      assert.ok(near(q.x, p.x, 1e-6) && near(q.y, p.y, 1e-6), `${k} ${JSON.stringify(p)}`);
    }
  }
  // barrel: an edge point is brought towards the centre on the photo
  const d = distort({ x: 620, y: 240 }, -0.15);
  assert.ok(d.x < 620 && near(d.y, 240, 1e-9));
});

// edges of a REAL rectangle, seen through the lens (k0), with a little sampling noise
function edgesOf(rect, k0, noise = 0, seed = 7) {
  let s = seed; const r = () => ((s = (s * 1664525 + 1013904223) >>> 0) / 4294967296 - 0.5) * 2 * noise;
  const [x0, y0, x1, y1] = rect;
  const C = [[x0, y0], [x1, y0], [x1, y1], [x0, y1]];
  return C.map((a, i) => {
    const b = C[(i + 1) % 4]; const pts = [];
    for (let t = 0.12; t <= 0.88; t += 0.04) {
      const p = distort({ x: a[0] + (b[0] - a[0]) * t, y: a[1] + (b[1] - a[1]) * t }, k0);
      pts.push({ x: p.x + r(), y: p.y + r() });
    }
    return pts;
  });
}

test('estimateK recovers the distortion from curved edges', () => {
  for (const k0 of [-0.25, -0.15, -0.08]) {
    const e = edgesOf([90, 70, 550, 410], k0, 0.3);
    const r = estimateK(e);
    assert.ok(r.ok, `k0=${k0}`);
    assert.ok(near(r.k, k0, 0.01), `k0=${k0} found ${r.k}`);
    assert.ok(r.cost < r.straight * 0.3);
  }
});

test('estimateK: straight edges -> no correction', () => {
  const r = estimateK(edgesOf([90, 70, 550, 410], 0, 0.3));
  assert.equal(r.k, 0);
  assert.equal(r.ok, false);
  // too few usable edges
  assert.equal(estimateK([[{ x: 1, y: 1 }]]).ok, false);
});

test('curvedEdge: the edge bulges outwards with barrel distortion', () => {
  const k = -0.15;
  const a = distort({ x: 90, y: 70 }, k); const b = distort({ x: 550, y: 70 }, k);
  const pts = curvedEdge(a, b, k);
  assert.ok(near(pts[0].x, a.x, 1e-6) && near(pts.at(-1).y, b.y, 1e-6));
  const mid = pts[pts.length >> 1];
  assert.ok(mid.y < Math.min(a.y, b.y) - 3, `middle ${mid.y} vs corners ${a.y}`); // top edge: bulging upwards
  assert.ok(lineResidual(pts) > 1);
  assert.equal(curvedEdge(a, b, 0).length, 2); // without distortion: straight segment
});

test('value sent to the device', () => {
  assert.equal(kToWire(-0.123), 877);
  assert.equal(kToWire(0), 1000);
  assert.equal(kToWire(-9), 0); // clamped to −1
  assert.ok(near(kFromWire(877), -0.123, 1e-12));
});

test('logical 640×480 frame <-> 1280×720 photo (16:9 band, double resolution)', async () => {
  const { toImg, fromImg } = await import('../public/lens.js');
  const hd = { width: 1280, height: 720 };
  assert.deepEqual(toImg({ x: 110, y: 85 }, hd), { x: 220, y: 50 });
  assert.deepEqual(fromImg({ x: 1060, y: 670 }, hd), { x: 530, y: 395 });
  assert.deepEqual(toImg({ x: 10, y: 20 }, { width: 640, height: 480 }), { x: 10, y: 20 });
});

test('screenMapper: exact corners, curved edges; captureBands: 0 = up to the centre', async () => {
  const { screenMapper, captureBands, distort } = await import('../public/lens.js');
  const k = -0.15;
  const real = [[110, 395], [110, 85], [530, 85], [530, 395]].map(([x, y]) => distort({ x, y }, k));
  const m = screenMapper(real, k);
  const tl = m(0, 0); const br = m(1, 1);
  assert.ok(Math.abs(tl.x - real[1].x) < 1e-6 && Math.abs(tl.y - real[1].y) < 1e-6);
  assert.ok(Math.abs(br.x - real[3].x) < 1e-6 && Math.abs(br.y - real[3].y) < 1e-6);
  const mid = m(0.5, 0); const ex = distort({ x: 320, y: 85 }, k); // middle of the top edge, on the curve
  assert.ok(Math.abs(mid.x - ex.x) < 1e-6 && Math.abs(mid.y - ex.y) < 1e-6);
  const b = captureBands({ sidesOffset: 0, sidesWidth: 0, topBottomOffset: 0.02, topBottomWidth: 0.01 });
  assert.deepEqual(b.left, [0, 0.02, 0.5, 0.98]);
  assert.ok(Math.abs(b.top[3] - 0.03) < 1e-12);
  assert.deepEqual(captureBands({ sidesOffset: 0.5, sidesWidth: 0.3, topBottomOffset: 0, topBottomWidth: 0.1 }).left, [0.02, 0.02, 0.25, 0.98]); // invalid -> default
});

// Division model with a free centre (real photo: k ≈ −0.81, centre ~(340, 255))
test('distort / undistort: round trip with an offset optical centre', () => {
  for (const L of [{ k: -0.85, cx: 360, cy: 255 }, { k: -0.3, cx: 290, cy: 220 }, { k: 0.25, cx: 330, cy: 250 }]) {
    // (the extreme corner of the field leaves the model domain for a strong k: points taken in the useful picture)
    for (const p of [{ x: 40, y: 40 }, { x: 600, y: 450 }, { x: 320, y: 240 }, { x: 100, y: 440 }]) {
      const q = distort(undistort(p, L), L);
      assert.ok(near(q.x, p.x, 1e-6) && near(q.y, p.y, 1e-6), `${JSON.stringify(L)} ${JSON.stringify(p)}`);
    }
  }
});

function edgesWithCorners(real, L, noise = 0.3, seed = 11) {
  let s = seed; const r = () => ((s = (s * 1664525 + 1013904223) >>> 0) / 4294967296 - 0.5) * 2 * noise;
  const corners = real.map(([x, y]) => distort({ x, y }, L));
  const edges = real.map((a, i) => {
    const b = real[(i + 1) % 4]; const pts = [];
    for (let t = 0.12; t <= 0.88; t += 0.03) {
      const p = distort({ x: a[0] + (b[0] - a[0]) * t, y: a[1] + (b[1] - a[1]) * t }, L);
      pts.push({ x: p.x + r(), y: p.y + r() });
    }
    return pts;
  });
  return { corners, edges };
}

test('estimateK recovers k AND the optical centre (screen seen in perspective, like on the device)', () => {
  // real trapezoid close to the device's (narrow top, far from the centre)
  const real = [[170, 140], [470, 100], [600, 280], [60, 300]];
  for (const L of [{ k: -0.8, cx: 345, cy: 255 }, { k: -0.5, cx: 300, cy: 230 }]) {
    const { corners, edges } = edgesWithCorners(real, L);
    const r = estimateK(edges, { corners });
    assert.ok(r.ok, JSON.stringify(r));
    assert.ok(near(r.k, L.k, 0.05), `k ${L.k} -> ${r.k}`);
    assert.ok(r.cost < 0.5, `error ${r.cost}`);
    // what matters: the redrawn edge goes through the sampled points (≤ 1 px everywhere)
    for (let i = 0; i < 4; i++) {
      const c = curvedEdge(corners[i], corners[(i + 1) % 4], r, undefined, 600);
      for (const p of edges[i]) assert.ok(Math.min(...c.map((q) => Math.hypot(q.x - p.x, q.y - p.y))) < 1.2, `bord ${i}`);
    }
  }
});

test('estimateK: a polluted edge (LED strip under the screen) does not distort the estimate', () => {
  const real = [[170, 140], [470, 100], [600, 280], [60, 300]];
  const L = { k: -0.8, cx: 345, cy: 255 };
  const { corners, edges } = edgesWithCorners(real, L);
  edges[2] = edges[2].map((p, i) => (i % 3 ? { x: p.x, y: p.y + 6 } : p)); // 2/3 of the points 6 px too low
  const r = estimateK(edges, { corners });
  assert.ok(r.ok && near(r.k, L.k, 0.08), JSON.stringify(r));
});
