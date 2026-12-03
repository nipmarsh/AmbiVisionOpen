// REFERENCE (dev tool, no longer served to the remote): camera calibration algorithm, ported to
// firmware/src/calib.cpp; used to produce the reference values of the firmware tests.
// Colour calibration from photos taken by the device camera — by model identification.
import { toImg } from '../public/lens.js';
// Pure module (no DOM): testable under Node.
//
// General principle:
//   1. work in LINEAR LIGHT: the photo is sRGB-encoded (gamma ~2.2), a regression on raw values would be
//      biased;
//   2. quality is measured in CHROMA C* (CIELAB): 0 = perfectly neutral grey; < ~2 imperceptible;
//   3. IDENTIFICATION: a few probes around the starting point, then multivariate regression
//      (least squares) of a model of the system response, cross-talk between channels included;
//   4. SOLVING: the parameters that cancel the cast according to the model are computed
//      (regularised least squares, bounds respected);
//   5. CHECKING: measure; each measurement enriches the model (refitted on the whole history);
//      stop when C* is below the threshold or no longer improves, and apply the BEST setting actually
//      measured (never worse than at the start).
//
// Camera step: white screen; parameters = camera R/G/B gains (CAMERA_EXPERIMENTAL, -100..100).
//   Local model: L = a + J·g   (L = measured linear RGB, g = gains, J = 3×3 Jacobian).
// fitLocalLinear (regression) and solveBounded (bounded least squares).

// --- Colorimetry ----------------------------------------------------------------------------------

/** 8-bit sRGB -> linear 0..1 */
export function srgbToLinear(v) {
  const c = Math.max(0, Math.min(255, v)) / 255;
  return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
}

/** Linear RGB -> CIELAB (D65). Returns {L, a, b, C} (C = chroma). */
export function linearToLab([r, g, b]) {
  const X = 0.4124 * r + 0.3576 * g + 0.1805 * b;
  const Y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
  const Z = 0.0193 * r + 0.1192 * g + 0.9505 * b;
  const f = (t) => (t > 216 / 24389 ? Math.cbrt(t) : (t * 24389 / 27 + 16) / 116);
  const fx = f(X / 0.95047); const fy = f(Y / 1.0); const fz = f(Z / 1.08883);
  const L = 116 * fy - 16; const A = 500 * (fx - fy); const B = 200 * (fy - fz);
  return { L, a: A, b: B, C: Math.hypot(A, B) };
}

/**
 * Chroma C* of a linear colour, after normalising its luminance (the TINT is judged, not the intensity:
 * a faint but neutral halo must have C* ≈ 0).
 */
export function chroma(lin) {
  const Y = 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
  if (Y <= 1e-6) return Infinity;
  const k = 0.5 / Y; // brings back to Y = 0.5 (L* ≈ 76)
  return linearToLab(lin.map((v) => v * k)).C;
}

const toLin = (m) => [srgbToLinear(m.r), srgbToLinear(m.g), srgbToLinear(m.b)];

// --- Minimal linear algebra -----------------------------------------------------------------------

/** Solves A·x = b (Gauss with partial pivoting). A: n×n. Returns null if singular. */
export function solve(A, b) {
  const n = A.length;
  const M = A.map((row, i) => [...row, b[i]]);
  for (let c = 0; c < n; c++) {
    let p = c;
    for (let r = c + 1; r < n; r++) if (Math.abs(M[r][c]) > Math.abs(M[p][c])) p = r;
    if (Math.abs(M[p][c]) < 1e-12) return null;
    [M[c], M[p]] = [M[p], M[c]];
    for (let r = 0; r < n; r++) {
      if (r === c) continue;
      const f = M[r][c] / M[c][c];
      for (let k = c; k <= n; k++) M[r][k] -= f * M[c][k];
    }
  }
  return M.map((row, i) => row[n] / row[i]);
}

/**
 * Multivariate linear regression by least squares (light ridge regularisation).
 * X: input rows (with or without 1 for the intercept), y: scalar outputs.
 * Returns the coefficients.
 */
export function leastSquares(X, y, ridge = 1e-9) {
  const k = X[0].length;
  const XtX = Array.from({ length: k }, () => new Array(k).fill(0));
  const Xty = new Array(k).fill(0);
  for (let i = 0; i < X.length; i++) {
    for (let a = 0; a < k; a++) {
      Xty[a] += X[i][a] * y[i];
      for (let b = 0; b < k; b++) XtX[a][b] += X[i][a] * X[i][b];
    }
  }
  for (let a = 0; a < k; a++) XtX[a][a] += ridge;
  return solve(XtX, Xty);
}

// --- Measurement on the photo -------------------------------------------------------------------------

/** Point in polygon (even-odd). */
function inPoly(poly, x, y) {
  let c = false;
  for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
    const [xi, yi] = poly[i]; const [xj, yj] = poly[j];
    if ((yi > y) !== (yj > y) && x < ((xj - xi) * (y - yi)) / (yj - yi) + xi) c = !c;
  }
  return c;
}

/** Quadrilateral grown / shrunk around its centre (f = 1: identical). */
export function scaleQuad(corners, f) {
  const cx = corners.reduce((s, p) => s + p.x, 0) / corners.length;
  const cy = corners.reduce((s, p) => s + p.y, 0) / corners.length;
  return corners.map((p) => [cx + (p.x - cx) * f, cy + (p.y - cy) * f]);
}

/**
 * Mean colour (8-bit sRGB) of the pixels inside a quadrilateral (outerF = null) or in the ring between two
 * quadrilaterals. The mean is computed IN LINEAR then re-encoded, so as not to bias it.
 * Saturated pixels (≥ 250) are ignored: their tint is wrong.
 */
export function meanColor(img, corners, innerF, outerF = null, camW = 640, camH = 480) {
  // corners in the logical 640×480 frame -> photo pixels (640×480 or 1280×720)
  const C = camW === 640 && camH === 480 ? corners.map((p) => toImg(p, img))
    : corners.map((p) => ({ x: (p.x * img.width) / camW, y: (p.y * img.height) / camH }));
  const inner = scaleQuad(C, innerF);
  const outer = outerF ? scaleQuad(C, outerF) : null;
  const step = Math.max(1, Math.round(Math.min(img.width, img.height) / 160));
  const lut = Array.from({ length: 256 }, (_, v) => srgbToLinear(v));
  let r = 0; let g = 0; let b = 0; let n = 0; let sat = 0;
  for (let y = 0; y < img.height; y += step) {
    for (let x = 0; x < img.width; x += step) {
      const inI = inPoly(inner, x + 0.5, y + 0.5);
      const take = outer ? (inPoly(outer, x + 0.5, y + 0.5) && !inI) : inI;
      if (!take) continue;
      const i = (y * img.width + x) * 4;
      const d = img.data;
      if (d[i] >= 250 || d[i + 1] >= 250 || d[i + 2] >= 250) { sat++; continue; }
      r += lut[d[i]]; g += lut[d[i + 1]]; b += lut[d[i + 2]]; n++;
    }
  }
  if (!n && !sat) return null;
  if (!n) return { r: 255, g: 255, b: 255, n: 0, saturated: 1 }; // everything saturated: unusable value, but reported
  const enc = (l) => {
    const c = l <= 0.0031308 ? 12.92 * l : 1.055 * l ** (1 / 2.4) - 0.055;
    return c * 255;
  };
  return { r: enc(r / n), g: enc(g / n), b: enc(b / n), n, saturated: sat / (n + sat) };
}

/** Simple deviation from grey (ratios to the mean) — kept for the "estimated correction" fallback. */
export function colorCast(c) {
  const m = (c.r + c.g + c.b) / 3 || 1;
  const ratio = { r: c.r / m, g: c.g / m, b: c.b / m };
  const error = Math.max(Math.abs(ratio.r - 1), Math.abs(ratio.g - 1), Math.abs(ratio.b - 1));
  return { ratio, error };
}

/** One-shot proportional correction (fallback when looping is impossible). */
export function nextGains(gains, cast, sign = { r: 1, g: 1, b: 1 }, k = 120) {
  const out = { ...gains };
  for (const c of ['r', 'g', 'b']) {
    const key = { r: 'gainR', g: 'gainG', b: 'gainB' }[c];
    out[key] = Math.max(-100, Math.min(100, Math.round((gains[key] ?? 0) - sign[c] * k * (cast.ratio[c] - 1))));
  }
  return out;
}

// --- Camera gains ---------------------------------------------------------------------------------

const G = ['gainR', 'gainG', 'gainB'];
const clampG = (v) => Math.max(-100, Math.min(100, Math.round(v)));

/**
 * LOCAL linear model y = a + J·x by regression (weighted least squares, one channel at a time over the
 * 3 parameters + intercept; full J = cross-talk / coupling between channels included). Measurements close
 * to the last one weigh more (local validity), "dist" = half-weight distance.
 * @param {{x:number[], y:number[]}[]} samples
 */
export function fitLocalLinear(samples, dist) {
  if (samples.length < 4) return null;
  const last = samples[samples.length - 1].x;
  const rows = []; const W = [];
  for (const s of samples) {
    const d = Math.hypot(...s.x.map((v, i) => v - last[i]));
    rows.push([1, ...s.x]); W.push(1 / (1 + (d / dist) ** 2));
  }
  const J = []; const a = [];
  for (let c = 0; c < samples[0].y.length; c++) {
    const Xw = rows.map((r, i) => r.map((v) => v * Math.sqrt(W[i])));
    const yw = samples.map((s, i) => s.y[c] * Math.sqrt(W[i]));
    const coef = leastSquares(Xw, yw, 1e-9);
    if (!coef) return null;
    a.push(coef[0]); J.push(coef.slice(1));
  }
  return { a, J };
}

/**
 * Optimal parameters according to the model — BOUNDED least squares, free target level.
 * We want y_r = y_g = y_b = t: only the TINT matters (C* is computed at normalised luminance), so t is an
 * unknown, just pulled towards T (starting level) so as not to darken for no reason:
 *   min Σ_c (a_c + J_c·x − t)² + λ‖x − x_current‖² + μ(t − T)²,   lo ≤ x ≤ hi
 * Active-set bounds: a parameter leaving [lo, hi] is fixed at its bound and the others are recomputed
 * (not simply clipped). Seen on a real device: blue camera gain at its +100 limit; the only way out was to
 * lower red and green, which a solve with t = T imposed + clipping did not find (stuck at C* ≈ 7).
 */
export function solveBounded(model, T, xCur, lambda, lo, hi) {
  const { a, J } = model;
  const mu = 0.05; // weak pull: the tint matters more than the level
  const fixed = [null, null, null];
  for (let pass = 0; pass < 4; pass++) {
    const free = [0, 1, 2].filter((i) => fixed[i] === null);
    const n = free.length + 1; // free parameters + t
    const A = Array.from({ length: n }, () => new Array(n).fill(0)); const b = new Array(n).fill(0);
    for (let c = 0; c < 3; c++) {
      const row = [...free.map((i) => J[c][i]), -1];
      const rhs = -(a[c] + [0, 1, 2].reduce((acc, i) => acc + (fixed[i] === null ? 0 : J[c][i] * fixed[i]), 0));
      for (let i = 0; i < n; i++) { b[i] += row[i] * rhs; for (let j = 0; j < n; j++) A[i][j] += row[i] * row[j]; }
    }
    free.forEach((xi, k) => { A[k][k] += lambda; b[k] += lambda * xCur[xi]; });
    A[n - 1][n - 1] += mu; b[n - 1] += mu * T;
    const x = solve(A, b);
    if (!x) return null;
    const out = fixed.map((v, i) => (v === null ? x[free.indexOf(i)] : v));
    const viol = free.filter((i) => out[i] > hi || out[i] < lo);
    if (!viol.length) return out;
    const worst = viol.reduce((p, q) => (Math.max(out[q] - hi, lo - out[q]) > Math.max(out[p] - hi, lo - out[p]) ? q : p));
    fixed[worst] = out[worst] > hi ? hi : lo;
  }
  return null;
}

/**
 * Generic BOUNDED least squares (target = 0): min ‖a + J·x‖² + λ‖x − x_current‖², lo ≤ x ≤ hi,
 * by active set (a parameter out of bounds is fixed at its bound, the others are recomputed).
 */
function solveBoundedLS(model, xCur, lambda, lo, hi) {
  const { a, J } = model; const n0 = xCur.length;
  const fixed = new Array(n0).fill(null);
  for (let pass = 0; pass <= n0; pass++) {
    const free = [...Array(n0).keys()].filter((i) => fixed[i] === null);
    if (!free.length) return fixed;
    const n = free.length;
    const A = Array.from({ length: n }, () => new Array(n).fill(0)); const b = new Array(n).fill(0);
    for (let c = 0; c < a.length; c++) {
      const row = free.map((i) => J[c][i]);
      const rhs = -(a[c] + fixed.reduce((acc, v, i) => acc + (v === null ? 0 : J[c][i] * v), 0));
      for (let i = 0; i < n; i++) { b[i] += row[i] * rhs; for (let j = 0; j < n; j++) A[i][j] += row[i] * row[j]; }
    }
    free.forEach((xi, k) => { A[k][k] += lambda; b[k] += lambda * xCur[xi]; });
    const x = solve(A, b);
    if (!x) return null;
    const out = fixed.map((v, i) => (v === null ? x[free.indexOf(i)] : v));
    const viol = free.filter((i) => out[i] > hi || out[i] < lo);
    if (!viol.length) return out;
    const worst = viol.reduce((p, q) => (Math.max(out[q] - hi, lo - out[q]) > Math.max(out[p] - hi, lo - out[p]) ? q : p));
    fixed[worst] = out[worst] > hi ? hi : lo;
  }
  return null;
}

const fitCameraModel = (all) => fitLocalLinear(all.filter((s) => !s.unreliable).map((s) => ({ x: s.g, y: s.lin })), 60);
const solveCamera = (model, T, gCur, lambda) => solveBounded(model, T, gCur, lambda, -100, 100)?.map(clampG) ?? null;

/**
 * Camera gain calibration.
 * @param {() => Promise<{r,g,b}>} o.measure  photo + mean colour (8-bit sRGB) of the white screen
 * @param {(gains) => Promise<void>} o.apply  envoie {gainR,gainG,gainB}
 * @param {{gainR,gainG,gainB}} o.gains       starting point
 * @param {number} [o.tol]   chroma threshold C* (default 2)
 * @param {number} [o.probe] amplitude of the identification probes (gain points)
 */
export async function calibrateCamera({ measure, apply, gains, log = () => {}, maxIter = 30, tol = 2, probe = 20, gainLimit = 60 }) {
  // LIMITED gains (±60 by default): seen on a real device, gains at their limits (R −100, B +100) amplified
  // the tint differences between picture zones -> pink top LEDs, green bottom ones; with moderate gains the
  // strip is homogeneous. The remaining global cast is corrected per side afterwards.
  const cl = (v) => Math.max(-gainLimit, Math.min(gainLimit, Math.round(v)));
  const g0 = G.map((k) => cl(gains[k] ?? 0));
  const samples = [];
  const history = [];
  const take = async (g, label) => {
    await apply(Object.fromEntries(G.map((k, i) => [k, g[i]])));
    const m = await measure();
    if (!m) throw new Error('Cannot measure the screen on the photo.');
    const lin = toLin(m);
    const unreliable = (m.saturated ?? 0) > 0.3 || Math.max(m.r, m.g, m.b) >= 249;
    const C = unreliable ? Infinity : chroma(lin);
    samples.push({ g: [...g], lin, C, m, unreliable });
    history.push({ gains: Object.fromEntries(G.map((k, i) => [k, g[i]])), color: m, chroma: C, label, unreliable });
    log(`${label}: R ${m.r.toFixed(0)} · G ${m.g.toFixed(0)} · B ${m.b.toFixed(0)} — ${unreliable ? 'saturated, ignored' : `C* ${C.toFixed(1)}`}`);
    return samples[samples.length - 1];
  };
  try {
    // initial measurement (nothing new sent: the existing settings are re-applied)
    let s0 = await take(g0, 'Start');
    // AUTOMATIC EXPOSURE: saturated white screen -> the 3 gains are lowered together (the tint does not move,
    // only the exposure goes down), up to 3 times, before calibrating. Each installation (screen, projector,
    // distance) exposes differently: nothing to set by hand.
    for (let k = 1; s0.unreliable && k <= 3; k++) {
      const g = g0.map((v) => cl(v - 30 * k));
      if (g.every((v, i) => v === samples[samples.length - 1].g[i])) break; // already at the low limit
      s0 = await take(g, `Auto exposure (gains −${30 * k})`);
    }
    if (s0.unreliable) return finish(false, 'The white screen still saturates the camera with the gains at their lowest: lower the brightness of the pattern (light grey) or of the projector, then try again.', { saturated: true });
    const gb = s0.g; // exposed starting point
    if (s0.C < tol) return finish(true, 'Already neutral.', { completed: true });
    const T = 0.2126 * s0.lin[0] + 0.7152 * s0.lin[1] + 0.0722 * s0.lin[2];

    // identification: one probe per channel (moving away from the edge if needed)
    const probes = [];
    for (let i = 0; i < 3; i++) {
      const g = [...gb];
      const bright = [s0.m.r, s0.m.g, s0.m.b][i] > 180;     // close to saturation: probe downwards
      const dir = bright || gb[i] + probe > 100 ? -1 : 1;
      g[i] = cl(gb[i] + dir * probe);
      probes.push(await take(g, `Probe ${'RGB'[i]}`));
    }
    // does the system react? (relative change of the probes vs start, reliable measurements only)
    const sens = probes.map((s, i) => (s.unreliable ? 1 : Math.abs(s.lin[i] - s0.lin[i]) / Math.max(1e-4, s0.lin[i])));
    if (Math.max(...sens) < 0.02) { // below ~2 %: indistinguishable from measurement noise
      return finish(false, 'The gains have no effect on the photo: the device does not apply them to the transmitted picture.', { noEffect: true });
    }

    // loop: model -> solution -> check -> refit
    let lambda = 1e-6; let stall = 0;
    for (let it = 0; it < maxIter; it++) {
      const model = fitCameraModel(samples);
      if (!model) break;
      const best = bestSample();
      const g = solveBounded(model, T, best.g, lambda, -gainLimit, gainLimit)?.map(cl) ?? null;
      if (!g) break;
      if (samples.some((s) => s.g.every((v, i) => v === g[i]))) { stall++; lambda *= 10; if (stall > 2) break; continue; }
      const s = await take(g, `Try ${it + 1}`);
      if (s.C < tol) break;
      if (s.unreliable) { lambda = Math.max(lambda * 10, 1e-4); stall++; if (stall > 2) break; continue; }
      if (s.C >= best.C) { stall++; lambda = Math.max(lambda * 10, 1e-4); if (stall > 2) break; } else { stall = 0; }
    }
    const best = bestSample();
    const atLimit = best.g.some((v) => Math.abs(v) >= gainLimit);
    return finish(best.C < tol * 1.5, best.C < tol * 1.5 ? undefined
      : atLimit ? `Partial neutrality: gains limited to ±${gainLimit} (beyond, tint differences between picture zones are amplified). The remaining cast is corrected per side.`
        : 'No complete convergence: check that the screen really shows pure white, without reflections.', { completed: true });
  } catch (e) {
    return finish(false, e.message);
  }

  function bestSample() { return samples.reduce((a, b) => (b.C < a.C ? b : a)); }
  async function finish(ok, reason, extra = {}) {
    if (!samples.length) return { ok: false, reason, history, ...extra };
    const best = bestSample();
    const last = samples[samples.length - 1];
    // always finish on the best measured setting (never worse than at the start)
    if (last !== best || extra.noEffect) await apply(Object.fromEntries(G.map((k, i) => [k, extra.noEffect ? g0[i] : best.g[i]])));
    const bestGains = Object.fromEntries(G.map((k, i) => [k, extra.noEffect ? g0[i] : best.g[i]]));
    const first = samples.find((q) => !q.unreliable) || samples[0]; // "before" = 1st usable measurement
    return {
      ok, reason, history, gains: bestGains,
      chromaBefore: first.C, chromaAfter: extra.noEffect ? first.C : best.C,
      first: first.m, bestColor: best.m, measurements: samples.length, ...extra,
    };
  }
}
