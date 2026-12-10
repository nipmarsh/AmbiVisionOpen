// The test pattern exists twice: public/mire.html (served by the remote's server, or opened by hand) and the page the
// device serves (firmware/src/mire.cpp). The remote numbers colours the same way for both: the lists must match.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';

const hexes = (file) => [...readFileSync(new URL(file, import.meta.url), 'utf8').matchAll(/\['(#[0-9a-f]{6})'/gi)].map((m) => m[1].toLowerCase());

test('test pattern colours: the device page and mire.html match', () => {
  const html = hexes('../public/mire.html');
  const fw = hexes('../firmware/src/mire.cpp');
  assert.equal(html.length, 12);
  assert.deepEqual(fw, html);
  const count = +/COUNT = (\d+)/.exec(readFileSync(new URL('../firmware/src/mire.h', import.meta.url), 'utf8'))[1];
  assert.equal(count, html.length);
});
