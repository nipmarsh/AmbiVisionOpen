// Minimal QR code encoder (ISO/IEC 18004), enough for a Matter pairing payload ("MT:..." in the alphanumeric
// alphabet): alphanumeric mode, versions 1-2, error correction L or M (single block), the best of the 8 masks.
// Pure ES module, no dependency. qrMatrix(text) -> array of rows, true = dark module (no quiet zone).

const ALNUM = '0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:';
// [total codewords, EC codewords L, EC codewords M] per version (one block each)
const VERSIONS = { 1: [26, 7, 10], 2: [44, 10, 16] };

// --- Reed-Solomon over GF(256), polynomial 0x11D -----------------------------------------------------------------
const EXP = new Uint8Array(512), LOG = new Uint8Array(256);
for (let i = 0, x = 1; i < 255; i++) { EXP[i] = x; LOG[x] = i; x <<= 1; if (x & 0x100) x ^= 0x11d; }
for (let i = 255; i < 512; i++) EXP[i] = EXP[i - 255];
const mul = (a, b) => (a && b ? EXP[LOG[a] + LOG[b]] : 0);
function rsRemainder(data, n) {
  let gen = [1];
  for (let i = 0; i < n; i++) { // (x - a^i)
    const next = new Array(gen.length + 1).fill(0);
    gen.forEach((g, j) => { next[j] ^= g; next[j + 1] ^= mul(g, EXP[i]); });
    gen = next;
  }
  const rem = new Array(n).fill(0);
  for (const d of data) {
    const f = d ^ rem.shift(); rem.push(0);
    for (let j = 0; j < n; j++) rem[j] ^= mul(gen[j + 1], f);
  }
  return rem;
}

/** Data + EC codewords of text for a version and level ('L' | 'M'), or null when it does not fit. */
function codewords(text, version, level) {
  const [total, ecL, ecM] = VERSIONS[version];
  const ec = level === 'L' ? ecL : ecM, cap = total - ec;
  const bits = [];
  const put = (v, n) => { for (let i = n - 1; i >= 0; i--) bits.push((v >>> i) & 1); };
  put(0b0010, 4); put(text.length, 9);
  for (let i = 0; i < text.length; i += 2) {
    const a = ALNUM.indexOf(text[i]);
    if (i + 1 < text.length) put(a * 45 + ALNUM.indexOf(text[i + 1]), 11); else put(a, 6);
  }
  if (bits.length > cap * 8) return null;
  put(0, Math.min(4, cap * 8 - bits.length));
  while (bits.length % 8) bits.push(0);
  const data = [];
  for (let i = 0; i < bits.length; i += 8) data.push(bits.slice(i, i + 8).reduce((v, b) => (v << 1) | b, 0));
  for (let p = 0; data.length < cap; p ^= 1) data.push(p ? 0x11 : 0xec);
  return [...data, ...rsRemainder(data, ec)];
}

const MASKS = [
  (r, c) => (r + c) % 2 === 0, (r) => r % 2 === 0, (r, c) => c % 3 === 0, (r, c) => (r + c) % 3 === 0,
  (r, c) => (Math.floor(r / 2) + Math.floor(c / 3)) % 2 === 0, (r, c) => ((r * c) % 2) + ((r * c) % 3) === 0,
  (r, c) => (((r * c) % 2) + ((r * c) % 3)) % 2 === 0, (r, c) => (((r + c) % 2) + ((r * c) % 3)) % 2 === 0,
];

function build(version, level, cw, mask) {
  const n = 17 + 4 * version;
  const m = Array.from({ length: n }, () => new Array(n).fill(false));
  const fixed = Array.from({ length: n }, () => new Array(n).fill(false));
  const set = (r, c, v) => { if (r >= 0 && r < n && c >= 0 && c < n) { m[r][c] = v; fixed[r][c] = true; } };
  for (const [r0, c0] of [[0, 0], [0, n - 7], [n - 7, 0]]) { // finders + separators
    for (let r = -1; r <= 7; r++) for (let c = -1; c <= 7; c++) {
      const ring = Math.max(Math.abs(r - 3), Math.abs(c - 3));
      set(r0 + r, c0 + c, ring !== 2 && ring !== 4);
    }
  }
  for (let i = 8; i < n - 8; i++) { set(6, i, i % 2 === 0); set(i, 6, i % 2 === 0); } // timing
  if (version >= 2) { // alignment pattern at (18, 18) for version 2
    const p = 4 * version + 10;
    for (let r = -2; r <= 2; r++) for (let c = -2; c <= 2; c++) set(p + r, p + c, Math.max(Math.abs(r), Math.abs(c)) !== 1);
  }
  set(n - 8, 8, true); // dark module
  // format information (reserved now, written below)
  // [row, col] of format bit i, both copies (around the top-left finder; split between the two other finders)
  const fmtCells = [];
  for (let i = 0; i < 15; i++) {
    const first = i <= 5 ? [i, 8] : i === 6 ? [7, 8] : i === 7 ? [8, 8] : i === 8 ? [8, 7] : [8, 14 - i];
    const second = i <= 7 ? [8, n - 1 - i] : [n - 15 + i, 8];
    fmtCells.push([first, second]);
  }
  for (const pair of fmtCells) for (const [r, c] of pair) set(r, c, false);
  // data, zigzag from the bottom right, two columns at a time, skipping the vertical timing column
  const bits = cw.flatMap((b) => [7, 6, 5, 4, 3, 2, 1, 0].map((i) => (b >>> i) & 1));
  let k = 0;
  for (let right = n - 1; right >= 1; right -= 2) {
    if (right === 6) right = 5;
    for (let vert = 0; vert < n; vert++) {
      for (let j = 0; j < 2; j++) {
        const c = right - j, upward = ((right + 1) & 2) === 0, r = upward ? n - 1 - vert : vert;
        if (fixed[r][c]) continue;
        const b = k < bits.length ? bits[k++] === 1 : false;
        m[r][c] = b !== MASKS[mask](r, c);
      }
    }
  }
  // format bits: level (L 01, M 00) + mask, BCH(15,5), XOR 0x5412
  const d = ((level === 'L' ? 1 : 0) << 3) | mask;
  let rem = d;
  for (let i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >>> 9) * 0x537);
  const fmt = ((d << 10) | rem) ^ 0x5412;
  fmtCells.forEach((pair, i) => { const v = ((fmt >>> i) & 1) === 1; for (const [r, c] of pair) m[r][c] = v; });
  return m;
}

// Penalty of the standard (rules 1-4), to pick the mask
function penalty(m) {
  const n = m.length; let p = 0;
  const lines = [...m, ...m[0].map((_, c) => m.map((row) => row[c]))];
  for (const line of lines) {
    let run = 1;
    for (let i = 1; i <= n; i++) {
      if (i < n && line[i] === line[i - 1]) run++; else { if (run >= 5) p += run - 2; run = 1; }
    }
    const s = line.map((v) => (v ? 1 : 0)).join('');
    for (const pat of ['10111010000', '00001011101']) for (let i = s.indexOf(pat); i >= 0; i = s.indexOf(pat, i + 1)) p += 40;
  }
  for (let r = 0; r + 1 < n; r++) for (let c = 0; c + 1 < n; c++) {
    const v = m[r][c];
    if (m[r][c + 1] === v && m[r + 1][c] === v && m[r + 1][c + 1] === v) p += 3;
  }
  const dark = m.flat().filter(Boolean).length;
  p += Math.floor(Math.abs((dark * 20) / (n * n) - 10)) * 10;
  return p;
}

/**
 * QR code of text (alphanumeric alphabet only). Options: version / level / mask force a choice (tests).
 * @returns {boolean[][]} rows of modules, true = dark
 */
export function qrMatrix(text, { version, level = 'M', mask } = {}) {
  if ([...text].some((ch) => !ALNUM.includes(ch))) throw new Error('QR: alphanumeric text only');
  for (const v of version ? [version] : [1, 2]) {
    const cw = codewords(text, v, level);
    if (!cw) continue;
    if (mask != null) return build(v, level, cw, mask);
    let best = null, bestP = Infinity;
    for (let k = 0; k < 8; k++) { const mm = build(v, level, cw, k); const pp = penalty(mm); if (pp < bestP) { best = mm; bestP = pp; } }
    return best;
  }
  throw new Error('QR: text too long');
}

/** SVG of the code (black on white, 4-module quiet zone). */
export function qrSvg(text, size = 220) {
  const m = qrMatrix(text), n = m.length + 8;
  let d = '';
  m.forEach((row, r) => row.forEach((v, c) => { if (v) d += `M${c + 4} ${r + 4}h1v1h-1z`; }));
  return `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 ${n} ${n}" width="${size}" height="${size}" shape-rendering="crispEdges">`
    + `<rect width="${n}" height="${n}" fill="#fff"/><path d="${d}" fill="#000"/></svg>`;
}
