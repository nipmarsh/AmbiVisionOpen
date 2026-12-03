// Lens distortion (fisheye / barrel) — PURE module, shared by the browser and the tests.
//
// One-coefficient "division" model around the OPTICAL centre c (not necessarily the image centre),
// radius normalised by the half-diagonal of the 640×480 logical frame (R = 400):
//   p_real = c + (p_photo − c) / (1 + k · ρ²),   ρ = |p_photo − c| / R
// k < 0: barrel (straight edges bulge outwards on the photo); k = 0: no correction.
// Chosen on a real photo: it fits a wide-angle lens much better than the 1 + kρ² polynomial (0.5 px
// edge error vs 5 px), with a closed-form inverse in both directions.
// The firmware (ledmapper.cpp) applies exactly the same model.
//
// Here: the MODEL only (curved frame drawing, zone preview). Estimation is done by the
// box (firmware/src/lens_fit.cpp); its JS reference is tools/lens-fit-ref.js.

// 640×480 LOGICAL FRAME = full 4:3 sensor field (corners, distortion, protocol). A 1280×720
// photo is its central 16:9 band at double resolution (measured on the box): pixel = logical
// × s, shifted vertically. Same relation as the firmware (LedMapper). 640×480 photo: identity.
export function frameOf(img) { const s = img.width / 640; return { s, y0: (480 - img.height / s) / 2 }; }
export const toImg = (p, img) => { const { s, y0 } = frameOf(img); return { x: p.x * s, y: (p.y - y0) * s }; };
export const fromImg = (p, img) => { const { s, y0 } = frameOf(img); return { x: p.x / s, y: p.y / s + y0 }; };

// Coefficient bounds (division model, see header). Box lens: k ≈ −0.8.
export const K_MIN = -1;
export const K_MAX = 0.3;

/** Lens: number (k only, image centre) or { k, cx, cy } (centre in logical frame). */
export const lensOf = (L, cam) => {
  const w = cam?.w ?? 640; const h = cam?.h ?? 480;
  const o = typeof L === 'number' || L == null ? { k: L || 0 } : L;
  return { k: o.k || 0, cx: o.cx ?? w / 2, cy: o.cy ?? h / 2, R: Math.hypot(w, h) / 2 };
};

/** Real (undistorted) point -> point on the photo. Closed form: ru = rd/(1 + k·rd²). */
export function distort(p, L, cam) {
  const { k, cx, cy, R } = lensOf(L, cam);
  if (!k) return { x: p.x, y: p.y };
  const dx = p.x - cx; const dy = p.y - cy;
  const ru = Math.hypot(dx, dy) / R;
  if (ru < 1e-12) return { x: p.x, y: p.y };
  // k·ru·rd² − rd + ru = 0 -> rd = 2ru / (1 + √(1 − 4k·ru²)) (stable root; k > 0: bounded)
  const s = 2 / (1 + Math.sqrt(Math.max(0, 1 - 4 * k * ru * ru)));
  return { x: cx + dx * s, y: cy + dy * s };
}

/** Point on the photo -> real point (exact inverse of distort). */
export function undistort(p, L, cam) {
  const { k, cx, cy, R } = lensOf(L, cam);
  if (!k) return { x: p.x, y: p.y };
  const dx = p.x - cx; const dy = p.y - cy;
  const rd2 = (dx * dx + dy * dy) / (R * R);
  const s = 1 / Math.max(0.05, 1 + k * rd2); // out of domain (extreme corner, strong k): clamped
  return { x: cx + dx * s, y: cy + dy * s };
}

/**
 * Screen edge as it appears on the photo, between two (photo) corners: real straight line between the
 * undistorted corners, then distorted. Returns n+1 points (to draw a curve).
 */
export function curvedEdge(a, b, k, cam, n = 24) {
  if (!lensOf(k).k) return [{ x: a.x, y: a.y }, { x: b.x, y: b.y }];
  const ua = undistort(a, k, cam); const ub = undistort(b, k, cam);
  const out = [];
  for (let i = 0; i <= n; i++) {
    const t = i / n;
    out.push(distort({ x: ua.x + (ub.x - ua.x) * t, y: ua.y + (ub.y - ua.y) * t }, k, cam));
  }
  return out;
}

/**
 * Rectified screen image (u, v ∈ [0, 1], u to the right, v down) -> photo point
 * (logical frame), like the firmware (LedMapper::project): homography on the UNDISTORTED corners then
 * lens distortion. real = real screen corners [bottom-left, top-left, top-right,
 * bottom-right] (orientation already applied).
 */
export function screenMapper(real, k, cam) {
  const U = real.map((p) => undistort(p, k, cam));
  const [p01, p00, p10, p11] = U; // (0,1) bas-gauche, (0,0), (1,0), (1,1)
  const x0 = p00.x, x1 = p10.x, x2 = p11.x, x3 = p01.x, y0 = p00.y, y1 = p10.y, y2 = p11.y, y3 = p01.y;
  const dx1 = x1 - x2, dx2 = x3 - x2, dx3 = x0 - x1 + x2 - x3;
  const dy1 = y1 - y2, dy2 = y3 - y2, dy3 = y0 - y1 + y2 - y3;
  let g = 0; let h = 0;
  const den = dx1 * dy2 - dx2 * dy1;
  if ((Math.abs(dx3) > 1e-9 || Math.abs(dy3) > 1e-9) && Math.abs(den) > 1e-12) {
    g = (dx3 * dy2 - dx2 * dy3) / den;
    h = (dx1 * dy3 - dx3 * dy1) / den;
  }
  const a = x1 - x0 + g * x1, b = x3 - x0 + h * x3, c = x0;
  const d = y1 - y0 + g * y1, e = y3 - y0 + h * y3, f = y0;
  return (u, v) => {
    const w = g * u + h * v + 1;
    return distort({ x: (a * u + b * v + c) / w, y: (d * u + e * v + f) / w }, k, cam);
  };
}

/**
 * Rectangles of the 4 capture zones in the rectified image ([u0, v0, u1, v1]), like the firmware:
 * width 0 = up to the centre; invalid values -> default 2 % / 23 %.
 */
export function captureBands(ca) {
  let so = ca.sidesOffset ?? 0.02; let to = ca.topBottomOffset ?? 0.02;
  let sw = ca.sidesWidth > 0 ? ca.sidesWidth : 0.5 - so;
  let tw = ca.topBottomWidth > 0 ? ca.topBottomWidth : 0.5 - to;
  if (!(so >= 0 && to >= 0 && sw > 0 && tw > 0 && so + sw <= 0.6 + 1e-9 && to + tw <= 0.6 + 1e-9)) { so = to = 0.02; sw = tw = 0.23; }
  return {
    left: [so, to, so + sw, 1 - to], top: [so, to, 1 - so, to + tw],
    right: [1 - so - sw, to, 1 - so, 1 - to], bottom: [so, 1 - to - tw, 1 - so, 1 - to],
  };
}

/** Value sent to the box (LENS_DISTORTION= k{n}): n = 1000 + k·1000, positive integer. */
export const kToWire = (k) => Math.round(1000 + Math.max(K_MIN, Math.min(K_MAX, k)) * 1000);
export const kFromWire = (n) => (n - 1000) / 1000;
/** Optical centre sent in tenths of a logical pixel (x{3200} y{2400} = image centre). */
export const centreToWire = (v) => Math.round(v * 10);
