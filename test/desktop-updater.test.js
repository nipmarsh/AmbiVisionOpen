// Desktop app updater (desktop/updater.js): state shown to the remote, per platform, with a fake electron-updater.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { EventEmitter } from 'node:events';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { createUpdater, releasePageFrom, newer } from '../desktop/updater.js';

class FakeUpdater extends EventEmitter {
  constructor(script) { super(); this.script = script; this.installed = 0; this.feed = null; }
  setFeedURL(f) { this.feed = f; }
  async checkForUpdates() { await this.script(this); }
  quitAndInstall() { this.installed++; }
}

function make(script, opts = {}) {
  const states = [];
  const opened = [];
  const updater = new FakeUpdater(script);
  const up = createUpdater({
    updater, send: (s) => states.push(s), openExternal: (u) => opened.push(u), currentVersion: '1.1.0',
    packaged: true, platform: 'win32', env: {}, ...opts,
  });
  return { up, updater, states, opened, phases: () => states.map((s) => s.phase) };
}

test('app-update.yml -> release page', () => {
  assert.equal(releasePageFrom('owner: nico\nrepo: ambivision-open\nprovider: github\n'), 'https://github.com/nico/ambivision-open/releases');
  assert.equal(releasePageFrom('provider: generic\nurl: http://x\n'), null);
});

test('Windows: found, downloaded with progress, ready, installed on request', async () => {
  const { up, updater, states, phases } = make(async (u) => {
    u.emit('checking-for-update');
    u.emit('update-available', { version: '1.2.0' });
    u.emit('download-progress', { percent: 41.6 });
    u.emit('update-downloaded', { version: '1.2.0' });
  });
  assert.equal(updater.autoDownload, true);
  await up.check(true);
  assert.deepEqual(phases(), ['checking', 'downloading', 'downloading', 'ready']);
  assert.equal(states[0].manual, true);
  assert.equal(states[2].percent, 42);
  assert.equal(up.install(), true);
  await new Promise((r) => setImmediate(r));
  assert.equal(updater.installed, 1);
  assert.equal(up.state.phase, 'installing');
  up.stop();
});

test('macOS (unsigned): no download, the release page is offered', async () => {
  const { up, updater, phases, opened } = make(async (u) => {
    u.emit('checking-for-update');
    u.emit('update-available', { version: '1.2.0' });
  }, { platform: 'darwin', resourcesPath: null });
  assert.equal(updater.autoDownload, false);
  assert.equal(updater.autoInstallOnAppQuit, false);
  await up.check(false);
  assert.deepEqual(phases(), ['checking', 'available']);
  assert.equal(up.state.canInstall, false);
  assert.equal(up.install(), false); // nothing downloaded
  assert.equal(up.openReleasePage(), false); // no app-update.yml here
  assert.deepEqual(opened, []);
});

test('Linux: only the AppImage installs in place', () => {
  assert.equal(make(async () => {}, { platform: 'linux', env: { APPIMAGE: '/x.AppImage' } }).updater.autoDownload, true);
  assert.equal(make(async () => {}, { platform: 'linux', env: {} }).updater.autoDownload, false);
  assert.equal(make(async () => {}, { platform: 'darwin', env: { AMBI_UPDATE_INSTALL: '1' } }).updater.autoDownload, true);
});

test('errors: shown after a manual check, silent after an automatic one', async () => {
  const fail = async (u) => { u.emit('checking-for-update'); throw new Error('net::ERR_INTERNET_DISCONNECTED\nstack'); };
  const a = make(fail);
  await a.up.check(false);
  assert.deepEqual(a.phases(), ['checking', 'error']);
  assert.equal(a.states[1].manual, false);
  const b = make(fail);
  await b.up.check(true);
  assert.equal(b.states[1].manual, true);
  assert.equal(b.states[1].error, 'net::ERR_INTERNET_DISCONNECTED');
});

test('nothing new: "none", manual flag kept for the message', async () => {
  const { up, states } = make(async (u) => { u.emit('checking-for-update'); u.emit('update-not-available', {}); });
  await up.check(true);
  assert.deepEqual(states.map((s) => [s.phase, s.manual]), [['checking', true], ['none', true]]);
});

test('not packaged without a test feed: inactive, a manual check says why', async () => {
  const { up, phases, updater } = make(async () => { throw new Error('must not run'); }, { packaged: false });
  await up.check(true);
  assert.deepEqual(phases(), ['error']);
  assert.equal(updater.feed, null);
});

test('AMBI_UPDATE_FEED: generic provider, even unpackaged', async () => {
  const { up, updater, phases } = make(async (u) => { u.emit('checking-for-update'); u.emit('update-not-available', {}); },
    { packaged: false, env: { AMBI_UPDATE_FEED: 'http://127.0.0.1:9/' } });
  assert.deepEqual(updater.feed, { provider: 'generic', url: 'http://127.0.0.1:9/' });
  await up.check(true);
  assert.deepEqual(phases(), ['checking', 'none']);
});

test('after an install, the first start says "updated"', () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ambi-upd-'));
  const statePath = path.join(dir, 'last-version.json');
  fs.writeFileSync(statePath, JSON.stringify({ version: '1.0.0' }));
  const { up } = make(async () => {}, { statePath });
  assert.equal(up.state.phase, 'updated');
  assert.equal(up.state.from, '1.0.0');
  assert.equal(JSON.parse(fs.readFileSync(statePath, 'utf8')).version, '1.1.0');
  assert.equal(make(async () => {}, { statePath }).up.state.phase, 'idle');
  fs.writeFileSync(statePath, JSON.stringify({ version: '1.2.0' })); // went back by hand: nothing to announce
  assert.equal(make(async () => {}, { statePath }).up.state.phase, 'idle');
  assert.ok(newer('1.10.0', '1.9.2') && !newer('1.1.0', '1.1.0') && !newer('1.1.0', '1.1.1'));
  fs.rmSync(dir, { recursive: true });
});
