// Updates of the box from GitHub releases (server/releases.js), without network.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Releases, isIdle, pickRelease } from '../server/releases.js';

const FILE = Buffer.from('an .ambi file');
const json = (build = 164, size = FILE.length) => ({ tag_name: 'v1.4.0', assets: [
  { name: `ambivision-36L-${build}.ambi.sha256`, size: 90, browser_download_url: 'http://x/sha' },
  { name: 'ambivision-36L-sd.img.xz', size: 5e8, browser_download_url: 'http://x/sd' },
  { name: `ambivision-36L-${build}.ambi`, size, browser_download_url: 'http://x/ambi' }] });
const standby = () => ({ build: 163, currentMode: 1, updateAutomatically: true, motionLive: { active: false, at: Date.now() } });
const film = () => ({ ...standby(), motionLive: { active: true, at: Date.now() } });

function make(state, { release = json(), body = FILE, ...more } = {}) {
  const seen = { delivered: [], saved: [], downloads: 0, state };
  const r = new Releases({
    state: () => seen.state, refresh() {}, busy: () => false, changed() {}, log() {}, settleMs: 0,
    deliver: async (file, rel) => { seen.delivered.push([file.toString(), rel.build]); },
    saveFailed: (b) => seen.saved.push(b),
    fetch: async (url) => {
      if (url === 'http://x/ambi') { seen.downloads++; if (!body) throw new Error('network'); return new Response(body); }
      return new Response(JSON.stringify(release));
    }, ...more });
  return { r, seen };
}

test('pickRelease: the .ambi file, its build number and version', () => {
  assert.deepEqual(pickRelease(json()), { build: 164, version: '1.4.0', name: 'ambivision-36L-164.ambi', url: 'http://x/ambi', size: FILE.length });
  for (const bad of [null, {}, { assets: [] }, { message: 'rate limit' }, json(164, 0), json(164, 1e9)]) assert.equal(pickRelease(bad), null);
});

test('isIdle: only with the LEDs off or in standby, never during a calibration', () => {
  assert.equal(isIdle(standby()), true);
  assert.equal(isIdle({ currentMode: 4 }), true);
  assert.equal(isIdle(film()), false);
  assert.equal(isIdle({ ...standby(), calibration: { active: true } }), false);
  assert.equal(isIdle({ ...standby(), currentMode: 2 }), false); // mood light
  assert.equal(isIdle({ ...standby(), motionLive: { active: false, at: Date.now() - 60000 } }), false); // old news
  assert.equal(isIdle({ currentMode: 1 }), false);
  assert.equal(isIdle({}), false);
});

test('installs by itself after two idle minutes in a row, not during a film', async () => {
  const { r, seen } = make(film());
  await r.check();
  assert.deepEqual(r.view(), { build: 164, version: '1.4.0', phase: 'available' });
  await r.tick(); await r.tick(); await r.tick();
  assert.equal(seen.downloads, 0);
  seen.state = standby(); await r.tick();
  seen.state = film(); await r.tick();
  seen.state = standby(); await r.tick();
  assert.equal(seen.downloads, 0);
  await r.tick();
  assert.deepEqual(seen.delivered, [[FILE.toString(), 164]]);
});

test('LEDs back on during the download: postponed', async () => {
  const { r, seen } = make(standby(), { refresh() { if (seen.downloads) seen.state = film(); } });
  await r.check(); await r.tick(); await r.tick();
  assert.equal(seen.downloads, 1);
  assert.deepEqual(seen.delivered, []);
  assert.equal(r.view().phase, 'available');
});

test('automatic updates off: shown, installed only on request, even during a film', async () => {
  const { r, seen } = make({ ...film(), updateAutomatically: false });
  await r.check(); await r.tick(); await r.tick(); await r.tick();
  assert.equal(seen.downloads, 0);
  assert.equal(r.view().build, 164);
  await r.install();
  assert.equal(seen.delivered.length, 1);
});

test('nothing shown for the same or an older build, or before the device has answered', async () => {
  for (const state of [{ ...standby(), build: 164 }, { ...standby(), build: 170 }, {}]) {
    const { r, seen } = make(state);
    await r.check(); await r.tick(); await r.tick();
    assert.equal(r.view(), null);
    await assert.rejects(r.install(), /No newer/);
    assert.equal(seen.downloads, 0);
  }
});

test('failed or incomplete download: reported, not tried again at once', async () => {
  for (const body of [null, Buffer.from('short')]) {
    const { r, seen } = make(standby(), { body });
    await r.check(); await r.tick();
    await assert.rejects(r.tick());
    assert.equal(r.view().phase, 'available');
    await r.tick(); await r.tick(); await r.tick();
    assert.equal(seen.downloads, 1);
    assert.deepEqual(seen.delivered, []);
  }
});

test('a build that did not install is not tried again by itself, after a restart either', async () => {
  const { r, seen } = make(standby());
  await r.check(); await r.tick(); await r.tick();
  r.done(164, false);
  assert.equal(r.view().phase, 'failed');
  await r.tick(); await r.tick(); await r.tick();
  assert.equal(seen.downloads, 1);
  assert.deepEqual(seen.saved, [164]);
  const again = make(standby(), { failed: 164 });
  await again.r.check(); await again.r.tick(); await again.r.tick();
  assert.equal(again.seen.downloads, 0);
  const next = make(standby(), { failed: 164, release: json(165) });
  await next.r.check(); await next.r.tick(); await next.r.tick();
  assert.equal(next.seen.downloads, 1);
});
