// REFERENCE (dev tool, no longer served to the remote): screen detection is done by the device
// (firmware/src/screenfinder.cpp); edgesFromCorners is ported to firmware/src/lens_fit.cpp.
// Detection of the 4 screen corners in the photo taken by the device camera.
import { toImg, fromImg } from '../public/lens.js';
// Pure module (no DOM): works in the browser and under Node (tests).
//
// Principle: the screen shows a white picture -> it is the largest bright and compact area.
//   1. reduced grey levels (~240 px wide) + blur
//   2. (optional) difference with a 2nd photo with a black screen: removes lamps, windows, reflections
//   3. automatic Otsu threshold, morphological opening/closing
//   4. most "screen-like" connected component (large, compact, central)
//   5. convex hull -> maximum-area quadrilateral
//   6. refinement: local tangents on both sides of each corner (orthogonal least squares),
//      corners = intersections — robust to the curved edges of the fisheye lens
//
// Returned coordinates are in the AmbiVision camera frame (640 × 480 by default).

const WORK_W = 240;

/** RGBA -> luminance reduced to WORK_W wide (block average). */
export function toGray(img, workW = WORK_W) {
  const scale = Math.min(1, workW / img.width);
  const w = Math.max(8, Math.round(img.width * scale));
  const h = Math.max(6, Math.round(img.height * scale));
  const sum = new Float32Array(w * h);
  const cnt = new Float32Array(w * h);
  const d = img.data;
  for (let y = 0; y < img.height; y++) {
    const gy = Math.min(h - 1, Math.floor((y * h) / img.height));
    for (let x = 0; x < img.width; x++) {
      const gx = Math.min(w - 1, Math.floor((x * w) / img.width));
      const i = (y * img.width + x) * 4;
      sum[gy * w + gx] += 0.299 * d[i] + 0.587 * d[i + 1] + 0.114 * d[i + 2];
      cnt[gy * w + gx]++;
    }
  }
  for (let i = 0; i < sum.length; i++) sum[i] /= cnt[i] || 1;
  return { w, h, g: sum, sx: img.width / w, sy: img.height / h };
}

function boxBlur(g, w, h) {
  const out = new Float32Array(g.length);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      let s = 0; let n = 0;
      for (let dy = -1; dy <= 1; dy++) {
        const yy = y + dy; if (yy < 0 || yy >= h) continue;
        for (let dx = -1; dx <= 1; dx++) {
          const xx = x + dx; if (xx < 0 || xx >= w) continue;
          s += g[yy * w + xx]; n++;
        }
      }
      out[y * w + x] = s / n;
    }
  }
  return out;
}

/** Otsu threshold on 0..255 values. */
export function otsu(g) {
  const hist = new Float64Array(256);
  for (const v of g) hist[Math.max(0, Math.min(255, Math.round(v)))]++;
  const total = g.length;
  let sumAll = 0;
  for (let i = 0; i < 256; i++) sumAll += i * hist[i];
  let sumB = 0; let wB = 0; let best = 0; let thr = 128;
  for (let t = 0; t < 256; t++) {
    wB += hist[t]; if (!wB) continue;
    const wF = total - wB; if (!wF) break;
    sumB += t * hist[t];
    const mB = sumB / wB; const mF = (sumAll - sumB) / wF;
    const between = wB * wF * (mB - mF) ** 2;
    if (between > best) { best = between; thr = t; }
  }
  return thr;
}

function morph(mask, w, h, erode) {
  const out = new Uint8Array(mask.length);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      let v = erode ? 1 : 0;
      for (let dy = -1; dy <= 1 && v === (erode ? 1 : 0); dy++) {
        for (let dx = -1; dx <= 1; dx++) {
          const xx = x + dx; const yy = y + dy;
          const m = xx < 0 || yy < 0 || xx >= w || yy >= h ? 0 : mask[yy * w + xx];
          if (erode && !m) { v = 0; break; }
          if (!erode && m) { v = 1; break; }
        }
      }
      out[y * w + x] = v;
    }
  }
  return out;
}

/** Composantes connexes (4-voisinage). */
function components(mask, w, h) {
  const label = new Int32Array(mask.length).fill(-1);
  const comps = [];
  const stack = [];
  for (let start = 0; start < mask.length; start++) {
    if (!mask[start] || label[start] >= 0) continue;
    const id = comps.length;
    const c = { id, area: 0, sx: 0, sy: 0, minX: w, maxX: 0, minY: h, maxY: 0, border: 0, pts: [] };
    stack.push(start); label[start] = id;
    while (stack.length) {
      const p = stack.pop();
      const x = p % w; const y = (p - x) / w;
      c.area++; c.sx += x; c.sy += y;
      if (x < c.minX) c.minX = x; if (x > c.maxX) c.maxX = x;
      if (y < c.minY) c.minY = y; if (y > c.maxY) c.maxY = y;
      let edge = false;
      for (const [nx, ny] of [[x + 1, y], [x - 1, y], [x, y + 1], [x, y - 1]]) {
        if (nx < 0 || ny < 0 || nx >= w || ny >= h) { edge = true; continue; }
        const q = ny * w + nx;
        if (!mask[q]) { edge = true; continue; }
        if (label[q] < 0) { label[q] = id; stack.push(q); }
      }
      if (edge) c.pts.push([x + 0.5, y + 0.5]);
      if (x === 0 || y === 0 || x === w - 1 || y === h - 1) c.border++;
    }
    comps.push(c);
  }
  return comps;
}

const cross = (o, a, b) => (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);

/** Convex hull (Andrew's monotone chain), counter-clockwise. */
export function convexHull(points) {
  const p = [...points].sort((a, b) => a[0] - b[0] || a[1] - b[1]);
  if (p.length < 3) return p;
  const lower = [];
  for (const q of p) { while (lower.length >= 2 && cross(lower[lower.length - 2], lower[lower.length - 1], q) <= 0) lower.pop(); lower.push(q); }
  const upper = [];
  for (let i = p.length - 1; i >= 0; i--) { const q = p[i]; while (upper.length >= 2 && cross(upper[upper.length - 2], upper[upper.length - 1], q) <= 0) upper.pop(); upper.push(q); }
  upper.pop(); lower.pop();
  return lower.concat(upper);
}

export function polyArea(poly) {
  let a = 0;
  for (let i = 0; i < poly.length; i++) { const p = poly[i]; const q = poly[(i + 1) % poly.length]; a += p[0] * q[1] - q[0] * p[1]; }
  return Math.abs(a) / 2;
}

/** Maximum-area quadrilateral inscribed in the hull (exhaustive search over ≤ 40 vertices). */
export function maxAreaQuad(hull) {
  let H = hull;
  if (H.length > 40) { const step = H.length / 40; H = Array.from({ length: 40 }, (_, i) => hull[Math.floor(i * step)]); }
  const n = H.length;
  if (n < 4) return null;
  let best = -1; let quad = null;
  const tri = (a, b, c) => Math.abs(cross(a, b, c)) / 2;
  for (let i = 0; i < n; i++) {
    for (let j = i + 1; j < n; j++) {
      // for diagonal (i,k) the best j between i and k and the best l after k are chosen independently
      for (let k = j + 1; k < n; k++) {
        const a1 = tri(H[i], H[j], H[k]);
        let bestL = -1; let la = -1;
        for (let l = k + 1; l < n; l++) { const a2 = tri(H[i], H[k], H[l]); if (a2 > la) { la = a2; bestL = l; } }
        if (bestL < 0) continue;
        if (a1 + la > best) { best = a1 + la; quad = [H[i], H[j], H[k], H[bestL]]; }
      }
    }
  }
  return quad;
}

/** Orthogonal least squares line: returns {px,py,dx,dy} (point + unit direction). */
function fitLine(pts) {
  const n = pts.length;
  let mx = 0; let my = 0;
  for (const [x, y] of pts) { mx += x; my += y; }
  mx /= n; my /= n;
  let sxx = 0; let syy = 0; let sxy = 0;
  for (const [x, y] of pts) { sxx += (x - mx) ** 2; syy += (y - my) ** 2; sxy += (x - mx) * (y - my); }
  const theta = 0.5 * Math.atan2(2 * sxy, sxx - syy);
  return { px: mx, py: my, dx: Math.cos(theta), dy: Math.sin(theta) };
}

function intersect(l1, l2) {
  const det = l1.dx * l2.dy - l1.dy * l2.dx;
  if (Math.abs(det) < 1e-6) return null;
  const t = ((l2.px - l1.px) * l2.dy - (l2.py - l1.py) * l2.dx) / det;
  return [l1.px + t * l1.dx, l1.py + t * l1.dy];
}

/** Rejects outliers (edge hidden by an object) then fits a line; null if too few points. */
function robustLine(pts, minPts = 4) {
  if (pts.length < minPts) return null;
  let L = fitLine(pts);
  const res = pts.map(([x, y]) => Math.abs((x - L.px) * -L.dy + (y - L.py) * L.dx));
  const med = [...res].sort((p, q) => p - q)[Math.floor(res.length / 2)];
  const keep = pts.filter((_, i) => res[i] <= Math.max(0.8, 3 * med));
  if (keep.length >= minPts) L = fitLine(keep);
  return L;
}

/**
 * LOCAL tangents around corner C: contour points at a distance from C between rmin and rmax, split
 * between the side towards P (previous corner) and the side towards N (next corner) according to their
 * direction, then one robust line per side.
 * The device camera is a fisheye: the screen edges are curved. A line fitted on the whole edge (or
 * selected in a band around the chord) misses the corner by 10 to 17 px on a real photo; tangents taken
 * on the real contour near the corner find it, and on straight edges the result is the same.
 */
function localSides(C, P, N, pts, rmin, rmax) {
  const dir = (A) => { const dx = A[0] - C[0]; const dy = A[1] - C[1]; const n = Math.hypot(dx, dy) || 1; return [dx / n, dy / n]; };
  const uP = dir(P); const uN = dir(N);
  const sideP = []; const sideN = [];
  for (const q of pts) {
    const vx = q[0] - C[0]; const vy = q[1] - C[1]; const r = Math.hypot(vx, vy);
    if (r < rmin || r > rmax) continue;
    const cp = (vx * uP[0] + vy * uP[1]) / r; const cn = (vx * uN[0] + vy * uN[1]) / r;
    if (Math.max(cp, cn) < 0.85) continue; // more than ~32° from both sides: something else
    (cp > cn ? sideP : sideN).push(q);
  }
  return [robustLine(sideP), robustLine(sideN)];
}

/** Orients the direction of a line from C towards A. */
function towards(L, C, A) {
  return (A[0] - C[0]) * L.dx + (A[1] - C[1]) * L.dy >= 0 ? L : { ...L, dx: -L.dx, dy: -L.dy };
}

/**
 * Refines the quadrilateral on the low-resolution contour: corners = intersections of the local tangents.
 * Also returns those tangents (oriented towards the neighbouring corner) for the sub-pixel refinement.
 */
function refineQuad(quad, contour) {
  const corners = []; const sides = [];
  for (let s = 0; s < 4; s++) {
    const C = quad[s]; const P = quad[(s + 3) % 4]; const N = quad[(s + 1) % 4];
    const lmin = Math.min(Math.hypot(P[0] - C[0], P[1] - C[1]), Math.hypot(N[0] - C[0], N[1] - C[1]));
    // near the tip, the contour is rounded by the morphological opening: it is discarded
    const [lp, ln] = localSides(C, P, N, contour, Math.max(2.5, lmin * 0.04), lmin * 0.3);
    const p = lp && ln ? intersect(lp, ln) : null;
    // safety net: if the refinement moves too far, keep the raw corner
    const ok = p && Math.hypot(p[0] - C[0], p[1] - C[1]) < Math.max(8, lmin * 0.1);
    corners.push(ok ? p : C);
    sides.push(ok ? [towards(lp, C, P), towards(ln, C, N)] : null);
  }
  return { quad: corners, sides };
}

/** Full-resolution luminance (white − black difference if provided), bilinear interpolation. */
function sampler(img, dark) {
  const { width: W, height: H, data } = img;
  const lum = (d, i) => 0.299 * d[i] + 0.587 * d[i + 1] + 0.114 * d[i + 2];
  const L = new Float32Array(W * H);
  for (let p = 0; p < W * H; p++) L[p] = lum(data, p * 4) - (dark && dark.width === W && dark.height === H ? lum(dark.data, p * 4) : 0);
  return (xc, yc) => {
    const x = xc - 0.5; const y = yc - 0.5; // a pixel's value is that of its centre
    if (x < 0 || y < 0 || x >= W - 1 || y >= H - 1) return NaN;
    const x0 = Math.floor(x); const y0 = Math.floor(y); const fx = x - x0; const fy = y - y0;
    const i = y0 * W + x0;
    return L[i] * (1 - fx) * (1 - fy) + L[i + 1] * fx * (1 - fy) + L[i + W] * (1 - fx) * fy + L[i + W + 1] * fx * fy;
  };
}

/**
 * Sub-pixel refinement, corner by corner: the two local tangents of the corner (which follow the edge even
 * when curved) are followed with perpendicular profiles in the full-resolution picture; the edge is where
 * the luminance crosses halfway between inside and outside. One robust line per side, corner =
 * intersection. A corner that cannot be refined keeps its previous value.
 */
function subpixelRefine(quad, sides, img, dark, sx, sy) {
  const S = sampler(img, dark);
  const Q = quad.map(([x, y]) => [x * sx, y * sy]);
  const cx = Q.reduce((a, p) => a + p[0], 0) / 4; const cy = Q.reduce((a, p) => a + p[1], 0) / 4;
  const span = Math.max(4, 2.5 * Math.max(sx, sy));
  const out = []; let refined = 0;
  for (let s = 0; s < 4; s++) {
    const C = Q[s]; const nb = [Q[(s + 3) % 4], Q[(s + 1) % 4]];
    const lines = [];
    for (let k = 0; k < 2; k++) {
      const A = nb[k]; const len = Math.hypot(A[0] - C[0], A[1] - C[1]);
      if (len < 10) break;
      // direction: local tangent if available, otherwise the chord
      let ux; let uy;
      if (sides[s]) { ux = sides[s][k].dx; uy = sides[s][k].dy; } else { ux = (A[0] - C[0]) / len; uy = (A[1] - C[1]) / len; }
      let nx = -uy; let ny = ux; // normal, pointing outside the screen
      const pts = [];
      for (let d = len * 0.04; d <= len * 0.25; d += 1.5) {
        const px = C[0] + ux * d; const py = C[1] + uy * d;
        if ((px - cx) * nx + (py - cy) * ny < 0) { nx = -nx; ny = -ny; }
        const prof = [];
        for (let e = -span; e <= span + 1e-9; e += 0.25) prof.push([e, S(px + nx * e, py + ny * e)]);
        if (prof.some(([, v]) => Number.isNaN(v))) continue;
        const vin = prof.slice(0, 4).reduce((m, [, v]) => m + v, 0) / 4;
        const vout = prof.slice(-4).reduce((m, [, v]) => m + v, 0) / 4;
        if (vin - vout < 20) continue;
        const half = (vin + vout) / 2;
        for (let i = 1; i < prof.length; i++) {
          const [e0, v0] = prof[i - 1]; const [e1, v1] = prof[i];
          if (v0 >= half && v1 < half) { const ee = e0 + ((v0 - half) / (v0 - v1)) * (e1 - e0); pts.push([px + nx * ee, py + ny * ee]); break; }
        }
      }
      const L = robustLine(pts, 6);
      if (!L) break;
      lines.push(L);
    }
    const p = lines.length === 2 ? intersect(lines[0], lines[1]) : null;
    if (p && Math.hypot(p[0] - C[0], p[1] - C[1]) <= 3 * span) { out.push([p[0] / sx, p[1] / sy]); refined++; } else out.push(quad[s]);
  }
  return refined ? out : null;
}

/**
 * Points of the REAL CONTOUR along each edge (full resolution), to estimate the lens distortion
 * (lens.js): profiles perpendicular to the chord between two corners, edge = halfway crossing between
 * inside and outside. On a fisheye the edge bulges: the search range covers that bulge. Returns 4
 * arrays (edge corner s -> corner s+1) in the image frame.
 */
function edgePoints(quad, img, dark, sx, sy, minStep = 20) {
  const S = sampler(img, dark);
  const Q = quad.map(([x, y]) => [x * sx, y * sy]);
  const cx = Q.reduce((a, p) => a + p[0], 0) / 4; const cy = Q.reduce((a, p) => a + p[1], 0) / 4;
  const out = [];
  for (let s = 0; s < 4; s++) {
    const A = Q[s]; const B = Q[(s + 1) % 4];
    const len = Math.hypot(B[0] - A[0], B[1] - A[1]);
    const pts = [];
    if (len >= 20) {
      const ux = (B[0] - A[0]) / len; const uy = (B[1] - A[1]) / len;
      let nx = -uy; let ny = ux;
      const mx = (A[0] + B[0]) / 2; const my = (A[1] + B[1]) / 2;
      if ((mx - cx) * nx + (my - cy) * ny < 0) { nx = -nx; ny = -ny; } // normal pointing outside
      const span = Math.max(12, len * 0.08);
      for (let t = 0.12; t <= 0.88 + 1e-9; t += 0.76 / 24) {
        const px = A[0] + (B[0] - A[0]) * t; const py = A[1] + (B[1] - A[1]) * t;
        const prof = [];
        for (let e = -span; e <= span + 1e-9; e += 0.5) prof.push([e, S(px + nx * e, py + ny * e)]);
        if (prof.some(([, v]) => Number.isNaN(v))) continue;
        const vin = prof.slice(0, 4).reduce((m, [, v]) => m + v, 0) / 4;
        const vout = prof.slice(-4).reduce((m, [, v]) => m + v, 0) / 4;
        // STRONGEST transition (bright inside -> dark outside), not only the ends of the profile: a thin
        // frame then a dark background (curtain) would distort the comparison of the ends
        let bi = -1; let bd = 0;
        for (let i = 4; i < prof.length - 4; i++) {
          const a = (prof[i - 4][1] + prof[i - 3][1] + prof[i - 2][1]) / 3;
          const b = (prof[i + 2][1] + prof[i + 3][1] + prof[i + 4][1]) / 3;
          if (a - b > bd) { bd = a - b; bi = i; }
        }
        if (bi < 0 || bd < minStep || vin - vout < -minStep) continue;
        const hi = (prof[bi - 4][1] + prof[bi - 3][1] + prof[bi - 2][1]) / 3;
        const lo = (prof[bi + 2][1] + prof[bi + 3][1] + prof[bi + 4][1]) / 3;
        const half = (hi + lo) / 2;
        for (let i = Math.max(1, bi - 3); i <= Math.min(prof.length - 1, bi + 4); i++) {
          const [e0, v0] = prof[i - 1]; const [e1, v1] = prof[i];
          if (v0 >= half && v1 < half) { const ee = e0 + ((v0 - half) / (v0 - v1)) * (e1 - e0); pts.push([px + nx * ee, py + ny * ee]); break; }
        }
      }
    }
    out.push(pts);
  }
  return out;
}

/**
 * Screen edge points from KNOWN corners (logical 640×480 frame, any order): used to estimate the lens
 * distortion when automatic detection is not usable (corners placed by hand). `dark`: black-screen photo
 * to subtract (optional). Edges corner -> next corner.
 */
export function edgesFromCorners(img, corners, opts = {}) {
  // corners (logical frame) -> photo pixels; order around the quadrilateral: angular sort
  const c = corners.map((p) => toImg(p, img));
  const mx = c.reduce((a, p) => a + p.x, 0) / 4; const my = c.reduce((a, p) => a + p.y, 0) / 4;
  c.sort((a, b) => Math.atan2(a.y - my, a.x - mx) - Math.atan2(b.y - my, b.x - mx));
  const toCam = ([x, y]) => fromImg({ x, y }, img);
  // photo often DARK (room in the dark, LEDs off): contrast threshold relative to the typical
  // inside/outside difference of the photo (≥ 6 levels), instead of the 20 levels of the detection
  const lum = (x, y) => { const i = (Math.round(y) * img.width + Math.round(x)) * 4; const d = img.data; return 0.299 * d[i] + 0.587 * d[i + 1] + 0.114 * d[i + 2]; };
  const inside = lum(mx, my); let ring = 0; let n = 0;
  for (const p of c) { const ox = p.x + (p.x - mx) * 0.15; const oy = p.y + (p.y - my) * 0.15;
    if (ox >= 0 && oy >= 0 && ox < img.width && oy < img.height) { ring += lum(ox, oy); n++; } }
  const step = Math.max(6, Math.min(20, Math.abs(inside - (n ? ring / n : inside)) * 0.3));
  const edges = edgePoints(c.map((p) => [p.x, p.y]), img, opts.dark || null, 1, 1, step).map((e) => e.map(toCam));
  edges.corners = c.map((p) => fromImg(p, img)); // corners in edge order (edges[i]: corner i -> i+1)
  return edges;
}

/**
 * Detects the screen.
 * @param {{width,height,data}} bright  photo with the screen white
 * @param {{width,height,data}} [dark]  photo with the screen black (optional, more robust)
 * Corners and edges returned in the logical 640×480 frame (1280×720 photo: central 16:9 band).
 * @returns {{ok:boolean, corners?:{x,y}[], confidence:number, reason?:string, debug:object}}
 */
export function detectScreen(bright, dark = null, opts = {}) {
  const A = toGray(bright);
  let g = A.g;
  if (dark) {
    const B = toGray(dark);
    if (B.w === A.w && B.h === A.h) {
      g = new Float32Array(A.g.length);
      for (let i = 0; i < g.length; i++) g[i] = Math.max(0, A.g[i] - B.g[i]);
      // normalises the difference over 0..255 for Otsu
      let mx = 1; for (const v of g) if (v > mx) mx = v;
      for (let i = 0; i < g.length; i++) g[i] = (g[i] / mx) * 255;
    }
  }
  const { w, h } = A;
  g = boxBlur(boxBlur(g, w, h), w, h);
  const thr = otsu(g);
  let mask = new Uint8Array(g.length);
  for (let i = 0; i < g.length; i++) mask[i] = g[i] > thr ? 1 : 0;
  mask = morph(morph(mask, w, h, true), w, h, false); // opening: removes isolated points
  mask = morph(morph(mask, w, h, false), w, h, true); // closing: fills small holes

  const comps = components(mask, w, h).filter((c) => c.area > w * h * 0.02);
  if (!comps.length) return { ok: false, confidence: 0, reason: 'No bright area large enough: is the screen really showing white?', debug: { thr, w, h } };

  let best = null;
  for (const c of comps) {
    const hull = convexHull(c.pts);
    const hullArea = polyArea(hull) || 1;
    const solidity = Math.min(1, c.area / hullArea);
    const cx = c.sx / c.area / w - 0.5; const cy = c.sy / c.area / h - 0.5;
    const central = 1 - Math.min(0.6, Math.hypot(cx, cy));
    // a screen is rarely cut by the photo frame; a window / lit wall often is
    // (measured on the bounding box: the morphological opening erodes the image border)
    c.sides = (c.minX <= 2) + (c.minY <= 2) + (c.maxX >= w - 3) + (c.maxY >= h - 3);
    const borderPenalty = [1, 0.5, 0.2, 0.1, 0.05][c.sides];
    const score = c.area * solidity ** 2 * central * borderPenalty;
    if (!best || score > best.score) best = { c, hull, solidity, score };
  }

  // inside / outside contrast: screen off or uniform photo -> clear failure
  let inS = 0; let inN = 0; let outS = 0; let outN = 0;
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const v = g[y * w + x];
    if (mask[y * w + x]) { inS += v; inN++; } else { outS += v; outN++; }
  }
  const contrast = inS / Math.max(1, inN) - outS / Math.max(1, outN);
  if (contrast < (dark ? 40 : 30)) {
    return { ok: false, confidence: 0, reason: 'Not enough contrast: show a full-screen white picture and switch the light off if possible.', debug: { thr, w, h, contrast: Math.round(contrast) } };
  }

  const quad0 = maxAreaQuad(best.hull);
  if (!quad0) return { ok: false, confidence: 0, reason: 'Unusable contour', debug: { thr, w, h } };
  // put the corners back in hull order (counter-clockwise)
  const ref = refineQuad(quad0, best.c.pts);
  let quad = ref.quad;
  quad = subpixelRefine(quad, ref.sides, bright, dark, A.sx, A.sy) || quad;
  const qArea = polyArea(quad) || 1;
  const fill = Math.min(1, best.c.area / qArea);
  const areaFrac = qArea / (w * h);
  // confidence: fill ratio of the quadrilateral (≈1 for a sharp screen) and reasonable size
  let confidence = fill;
  if (areaFrac < 0.05) confidence *= areaFrac / 0.05;
  if (best.c.sides > 0) confidence *= 0.7; // screen cut by the photo frame?
  // photo pixels -> logical 640×480 frame (640×480 photo: identity; 1280×720: ÷2, +60)
  const corners = quad.map(([x, y]) => {
    const p = fromImg({ x: x * A.sx, y: y * A.sy }, bright);
    return { x: Math.max(0, Math.min(639, Math.round(p.x))), y: Math.max(0, Math.min(479, Math.round(p.y))) };
  });
  // edge points (logical 640×480 frame) for the lens distortion estimation
  const toCam = ([x, y]) => fromImg({ x, y }, bright);
  const edges = edgePoints(quad, bright, dark, A.sx, A.sy).map((e) => e.map(toCam));
  edges.corners = quad.map(([x, y]) => fromImg({ x: x * A.sx, y: y * A.sy }, bright)); // not rounded, edge order
  let reason;
  if (confidence < 0.75) reason = 'Uncertain detection: check the corners and fix them by hand if needed.';
  return { ok: true, corners, edges, edgeCorners: edges.corners, confidence: +confidence.toFixed(2), reason, debug: { thr, w, h, contrast: Math.round(contrast), fill: +fill.toFixed(2), areaFrac: +areaFrac.toFixed(2), sides: best.c.sides } };
}
