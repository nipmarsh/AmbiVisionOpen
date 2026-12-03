// Dev tool: estimates the fisheye distortion (k) from a photo taken by the device camera (24-bit BMP).
//   node tools/lens-from-photo.mjs photo.bmp [--invert]
// --invert: screen DARKER than the wall (projector off, wall lit) -> the screen becomes the bright area.
import fs from 'node:fs';
import { detectScreen, edgesFromCorners } from './detect-ref.js';
import { undistort } from '../public/lens.js';
import { estimateK } from './lens-fit-ref.js';

function readBmp(path) {
  const b = fs.readFileSync(path);
  const off = b.readUInt32LE(10); const w = b.readInt32LE(18); const hRaw = b.readInt32LE(22); const bpp = b.readUInt16LE(28);
  const h = Math.abs(hRaw); const bottomUp = hRaw > 0; const Bpp = bpp / 8; const stride = Math.ceil((w * Bpp) / 4) * 4;
  const data = new Uint8ClampedArray(w * h * 4);
  for (let y = 0; y < h; y++) {
    const row = off + (bottomUp ? h - 1 - y : y) * stride;
    for (let x = 0; x < w; x++) {
      const s = row + x * Bpp; const d = (y * w + x) * 4;
      data[d] = b[s + 2]; data[d + 1] = b[s + 1]; data[d + 2] = b[s]; data[d + 3] = 255;
    }
  }
  return { width: w, height: h, data };
}

const img = readBmp(process.argv[2]);
if (process.argv.includes('--invert')) for (let i = 0; i < img.data.length; i += 4) for (let c = 0; c < 3; c++) img.data[i + c] = 255 - img.data[i + c];
// --corners x,y,x,y,x,y,x,y: known corners (640×480 frame) instead of automatic detection
const ci = process.argv.indexOf('--corners');
let r;
if (ci > 0) {
  const v = process.argv[ci + 1].split(',').map(Number);
  const corners = [0, 1, 2, 3].map((i) => ({ x: v[2 * i], y: v[2 * i + 1] }));
  const edges = edgesFromCorners(img, corners); r = { ok: true, corners, confidence: 1, edges, edgeCorners: edges.corners };
} else r = detectScreen(img);
if (!r.ok) { console.log('detection failed:', r.reason); process.exit(1); }
const est = estimateK(r.edges, { corners: r.edgeCorners || r.edges.corners });
console.log(JSON.stringify({ corners: r.corners, confidence: r.confidence, edgePoints: r.edges.map((e) => e.length), ...est }));
if (est.ok) {
  // check: edge deviation from a straight line, before / after correction, edge by edge
  const res = (pts, k) => { if (pts.length < 2) return '-'; const u = pts.map((p) => undistort(p, k)); const a = u[0]; const b = u.at(-1); const L = Math.hypot(b.x - a.x, b.y - a.y);
    return Math.max(...u.map((p) => Math.abs((b.x - a.x) * (a.y - p.y) - (a.x - p.x) * (b.y - a.y)) / L)).toFixed(1); };
  console.log('max sag per edge (px) without correction:', r.edges.map((e) => res(e, 0)).join(' '), ' | corrected:', r.edges.map((e) => res(e, est)).join(' '));
}
