// REFERENCE (dev tool, no longer served to the remote): lens estimation, ported to
// firmware/src/lens_fit.cpp (same results on a real device photo).
import { lensOf, undistort, K_MIN, K_MAX } from '../public/lens.js';

// The optical centre may be offset from the image centre (measured: ~40 px); its search is bounded
export const CENTRE_RANGE = 100;

/** RMS distance of the points to their line (orthogonal least squares). */
export function lineResidual(pts) {
  const n = pts.length;
  if (n < 3) return 0;
  let mx = 0; let my = 0;
  for (const p of pts) { mx += p.x; my += p.y; }
  mx /= n; my /= n;
  let sxx = 0; let syy = 0; let sxy = 0;
  for (const p of pts) { const a = p.x - mx; const b = p.y - my; sxx += a * a; syy += b * b; sxy += a * b; }
  // smallest eigenvalue of the covariance = sum of the squared distances to the best line
  const tr = sxx + syy; const det = sxx * syy - sxy * sxy;
  const lmin = tr / 2 - Math.sqrt(Math.max(0, (tr * tr) / 4 - det));
  return Math.sqrt(Math.max(0, lmin) / n);
}

// Distance (PHOTO pixels) of a straightened point to a straightened line: the straightened distance is
// brought back to the photo scale, otherwise a k that "shrinks" the picture would look better.
const CAP = 3; // px: beyond, outlier (LED strip, reflection) -> capped (robust)
function edgeCost(pts, a, b, L, cam) {
  const U = pts.map((p) => undistort(p, L, cam));
  let ua; let ub; let scale;
  if (a && b) {
    ua = undistort(a, L, cam); ub = undistort(b, L, cam);
    scale = Math.hypot(b.x - a.x, b.y - a.y) / Math.max(1e-9, Math.hypot(ub.x - ua.x, ub.y - ua.y));
  } else {
    // without corners: least squares line (ends = projection of the extreme points)
    ua = U[0]; ub = U[U.length - 1];
    scale = Math.hypot(pts.at(-1).x - pts[0].x, pts.at(-1).y - pts[0].y) / Math.max(1e-9, Math.hypot(ub.x - ua.x, ub.y - ua.y));
    if (!a) return Math.min(CAP, lineResidual(U) * scale) ** 2;
  }
  const L2 = Math.hypot(ub.x - ua.x, ub.y - ua.y) || 1;
  let s = 0;
  for (const u of U) {
    const d = (((ub.x - ua.x) * (ua.y - u.y) - (ua.x - u.x) * (ub.y - ua.y)) / L2) * scale;
    s += Math.min(CAP * CAP, d * d);
  }
  return s / U.length;
}

/**
 * Cost of a lens: mean distance (photo px) of the sampled points to the straightened straight edges.
 * corners: the 4 photo corners, in edge order (edges[i] goes from corners[i] to corners[i+1]);
 * with them, the edge must go THROUGH the corners (that is what the app and the firmware draw).
 */
export function straightnessCost(edges, L, cam, corners = null) {
  let s = 0; let n = 0;
  edges.forEach((e, i) => {
    if (!e || e.length < 3) return;
    s += edgeCost(e, corners?.[i], corners?.[(i + 1) % 4], L, cam); n++;
  });
  return n ? Math.sqrt(s / n) : Infinity;
}

/**
 * Estimates the lens (k + optical centre) from points sampled along the screen edges.
 * "Division" model with a free centre: on a real device, 0.5 px residual versus 5 px with a centred
 * polynomial model.
 * @param {{x,y}[][]} edges  points per edge (at least 2 edges of ≥ 5 points)
 * @param {{cam?, corners?}} [opts]  corners: photo corners in edge order (recommended)
 * @returns {{k, cx, cy, cost, straight, ok}}  straight = cost without correction (px)
 */
export function estimateK(edges, opts = {}) {
  const r = fitLens(edges, opts);
  if (!r.ok || !r.perEdge) return r;
  // ROBUST to a polluted edge (seen on a real device: the lit LED strip under the screen sampled instead of
  // the bottom edge): an edge clearly more bent than the others is discarded, then the fit is redone
  const order = r.perEdge.map((c, i) => [c, i]).filter(([c]) => c >= 0).sort((x, y) => y[0] - x[0]);
  if (order.length < 4 || order[0][0] < Math.max(0.8, 3 * order[1][0])) return r;
  const kept = edges.map((e, i) => (i === order[0][1] ? null : e));
  const r2 = fitLens(kept, opts);
  return r2.ok ? { ...r2, straight: r.straight, dropped: order[0][1] } : r;
}

function fitLens(edges, opts = {}) {
  const { cam } = opts;
  const corners = opts.corners && opts.corners.length === 4 ? opts.corners : null;
  const idx = edges.map((e, i) => (e && e.length >= 5 ? i : -1)).filter((i) => i >= 0);
  const E = edges.map((e, i) => (idx.includes(i) ? e : null));
  const c0 = lensOf(0, cam);
  const cost = (m) => straightnessCost(E, m, cam, corners);
  const straight = cost({ k: 0 });
  const none = { k: 0, cx: c0.cx, cy: c0.cy, cost: straight, straight, ok: false };
  if (idx.length < 2) return none;
  // 1) k only, image centre (sweep); 2) free centre if ≥ 3 edges constrain it
  let best = { k: 0, cx: c0.cx, cy: c0.cy }; let bc = straight;
  for (let k = K_MIN; k <= K_MAX + 1e-9; k += 0.02) {
    const m = { ...best, k }; const c = cost(m);
    if (c < bc) { bc = c; best = m; }
  }
  const keys = idx.length >= 3 ? ['k', 'cx', 'cy'] : ['k'];
  const step = { k: 0.02, cx: 16, cy: 16 };
  for (let it = 0; it < 2000; it++) {
    let improved = false;
    for (const key of keys) {
      for (const sgn of [1, -1]) {
        const m = { ...best, [key]: best[key] + sgn * step[key] };
        if (m.k < K_MIN || m.k > K_MAX || Math.abs(m.cx - c0.cx) > CENTRE_RANGE || Math.abs(m.cy - c0.cy) > CENTRE_RANGE) continue;
        const c = cost(m);
        if (c < bc) { bc = c; best = m; improved = true; }
      }
    }
    if (!improved) {
      for (const key of keys) step[key] /= 2;
      if (step.k < 1e-5) break;
    }
  }
  // a correction is only kept if it CLEARLY straightens the edges (otherwise sampling noise)
  const ok = bc < straight * 0.7 && straight - bc > 0.15;
  if (!ok) return none;
  const perEdge = E.map((e, i) => (e ? Math.sqrt(edgeCost(e, corners?.[i], corners?.[(i + 1) % 4], best, cam)) : -1));
  return { k: +best.k.toFixed(3), cx: +best.cx.toFixed(1), cy: +best.cy.toFixed(1), cost: bc, straight, ok, perEdge };
}

