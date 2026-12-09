import { test } from 'node:test';
import assert from 'node:assert/strict';
import { qrMatrix, qrSvg } from '../public/qr.js';

// Reference: matter.js's own encoder (QrCode.get, version 1-L, mask 0) for this pairing payload, plus the dark
// module at (13, 8) that the standard requires and matter.js leaves out
const REF = `
#######...#.#.#######
#.....#..#.#..#.....#
#.###.#.#.#.#.#.###.#
#.###.#..#.#..#.###.#
#.###.#..#..#.#.###.#
#.....#..###..#.....#
#######.#.#.#.#######
........#.###........
###.#####.#####...#..
.##....#.###.#.#..#.#
...##.#.#..####..#...
##.....#..###....##.#
####..##..#.#...##.#.
........#.#..#....#.#
#######.#.....##.##.#
#.....#.##..##....#.#
#.###.#.#.....#..##..
#.###.#..#.#..###.##.
#.###.#.##.......##.#
#.....#.#.#.#..#.####
#######.#......#..#.#`.trim().split('\n');

test('QR: same modules as the matter.js encoder (version 1-L, mask 0)', () => {
  const m = qrMatrix('MT:Y.K90AFN003RO456L00', { version: 1, level: 'L', mask: 0 });
  assert.deepEqual(m.map((r) => r.map((v) => (v ? '#' : '.')).join('')), REF);
});

test('QR: a Matter payload fits version 2-M (25 modules), with its alignment pattern', () => {
  const m = qrMatrix('MT:Y.K90AFN003RO456L00');
  assert.equal(m.length, 25);
  const at = (r, c) => (m[r][c] ? '#' : '.');
  assert.deepEqual([16, 17, 18, 19, 20].map((r) => [16, 17, 18, 19, 20].map((c) => at(r, c)).join('')),
    ['#####', '#...#', '#.#.#', '#...#', '#####']);
  assert.equal(m[25 - 8][8], true); // dark module
  assert.match(qrSvg('MT:Y.K90AFN003RO456L00'), /^<svg [^>]*viewBox="0 0 33 33"/);
  assert.throws(() => qrMatrix('mt:lowercase'));
});
