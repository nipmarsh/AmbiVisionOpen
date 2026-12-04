// Automatic updates of the desktop app, from the project's GitHub Releases (electron-updater).
//
// Where an update can be installed in place:
//   - Windows (NSIS installer) and Linux AppImage: downloaded in the background, installed on restart;
//   - macOS (Squirrel.Mac only accepts an app signed with a Developer ID, and the releases are not signed) and
//     Linux .deb (installing needs root): the remote only says that a new version exists and opens its release
//     page. Set AMBI_UPDATE_INSTALL=1 to force in-place installs (tests, or a future signed macOS build).
//
// Checks: 10 s after start-up, then every 4 hours, and from the menu. The state goes to the window through the
// preload (`ambiDesktop.update`); public/app.js shows it (progress bar, "Restart to update", result message).
// AMBI_UPDATE_FEED=<url> replaces GitHub by a plain folder served over HTTP holding latest*.yml and the
// installers: used to test the whole chain without publishing a release.
import fs from 'node:fs';
import path from 'node:path';

export const FIRST_CHECK_MS = 10_000;
export const CHECK_EVERY_MS = 4 * 3600_000;
const INSTALL_TIMEOUT_MS = 20_000;

/** a > b for dotted versions (1.10.0 > 1.9.2); a pre-release suffix is ignored. */
export function newer(a, b) {
  const n = (v) => String(v).split('-')[0].split('.').map((x) => Number(x) || 0);
  const [x, y] = [n(a), n(b)];
  for (let i = 0; i < Math.max(x.length, y.length); i++) if ((x[i] ?? 0) !== (y[i] ?? 0)) return (x[i] ?? 0) > (y[i] ?? 0);
  return false;
}

/** owner/repo of the GitHub provider, read from the app-update.yml electron-builder puts in the app. */
export function releasePageFrom(yml) {
  const owner = /^owner:\s*['"]?([^'"\s]+)/m.exec(yml)?.[1];
  const repo = /^repo:\s*['"]?([^'"\s]+)/m.exec(yml)?.[1];
  return owner && repo ? `https://github.com/${owner}/${repo}/releases` : null;
}

/**
 * Wires electron-updater to the window. Everything outside comes in as a parameter, so the state machine is
 * tested with a fake updater (test/desktop-updater.test.js).
 * @param {object} o
 * @param {import('electron-updater').AppUpdater} o.updater
 * @param {(state: object) => void} o.send   pushes the state to the window
 * @param {(url: string) => void} o.openExternal
 * @param {string} o.currentVersion
 * @param {string} [o.platform]
 * @param {object} [o.env]
 * @param {string} [o.resourcesPath]  where app-update.yml lives
 * @param {string} [o.statePath]      file remembering the last version run (to say "updated to …")
 * @param {boolean} [o.packaged]
 */
export function createUpdater(o) {
  const env = o.env ?? process.env;
  const platform = o.platform ?? process.platform;
  const u = o.updater;
  const feed = env.AMBI_UPDATE_FEED || '';
  const canInstall = env.AMBI_UPDATE_INSTALL === '1' || platform === 'win32' || (platform === 'linux' && !!env.APPIMAGE);
  let releasePage = null;
  if (o.resourcesPath) {
    try { releasePage = releasePageFrom(fs.readFileSync(path.join(o.resourcesPath, 'app-update.yml'), 'utf8')); } catch { /* not packaged */ }
  }
  if (feed) {
    u.setFeedURL({ provider: 'generic', url: feed });
    releasePage = feed;
  }
  // Without a packaged app (npm start) there is nothing to update, unless a test feed is given
  const active = !!(o.packaged || feed);
  if (feed && !o.packaged) u.forceDevUpdateConfig = true;
  u.autoDownload = canInstall;
  u.autoInstallOnAppQuit = canInstall; // "Later" still installs when the app is closed
  u.allowDowngrade = false;
  u.logger = null;

  /** What the window shows. phase: idle | checking | none | available | downloading | ready | installing | updated | error */
  let state = { phase: 'idle', canInstall, active, current: o.currentVersion, releasePage };
  let manual = false; // the running check was asked for by the user: its result is always shown
  const set = (patch) => { state = { ...state, ...patch }; o.send(state); };

  // Last version run: after an install, the first start says so (the result of "Restart to update")
  if (o.statePath) {
    let last = null;
    try { last = JSON.parse(fs.readFileSync(o.statePath, 'utf8')).version; } catch { /* first run */ }
    if (last && newer(o.currentVersion, last)) state = { ...state, phase: 'updated', from: last };
    try { fs.writeFileSync(o.statePath, JSON.stringify({ version: o.currentVersion })); } catch { /* read-only */ }
  }

  u.on('checking-for-update', () => set({ phase: 'checking', manual, error: null }));
  u.on('update-not-available', () => { set({ phase: 'none', manual }); manual = false; });
  u.on('update-available', (info) => {
    set({ phase: canInstall ? 'downloading' : 'available', manual, version: info.version, percent: 0 });
    manual = false;
  });
  u.on('download-progress', (p) => set({ phase: 'downloading', percent: Math.round(p.percent ?? 0) }));
  u.on('update-downloaded', (info) => set({ phase: 'ready', version: info.version, percent: 100 }));
  u.on('error', (e) => {
    // A failure of an automatic check (offline, no release yet) is only shown if it was asked for or if a
    // download was running; the next check comes 4 hours later
    const shown = manual || state.phase === 'downloading' || state.phase === 'installing';
    set({ phase: 'error', manual: shown, error: String(e?.message || e).split('\n')[0].slice(0, 200) });
    manual = false;
  });

  let checking = null;
  /** Checks now; resolves once the check is over (its result goes through the events). */
  function check(byUser = false) {
    if (!active) { if (byUser) set({ phase: 'error', manual: true, error: 'Updates only work in the installed app' }); return Promise.resolve(); }
    if (state.phase === 'downloading' || state.phase === 'ready' || state.phase === 'installing') {
      if (byUser) o.send({ ...state, manual: true }); // already under way: show where it stands
      return Promise.resolve();
    }
    if (checking) return checking;
    manual = byUser;
    checking = Promise.resolve()
      .then(() => u.checkForUpdates())
      .catch((e) => { if (state.phase !== 'error') u.emit('error', e); }) // some failures reject without an 'error' event
      .finally(() => { checking = null; });
    return checking;
  }

  function install() {
    if (state.phase !== 'ready') return false;
    set({ phase: 'installing' });
    setTimeout(() => { if (state.phase === 'installing') set({ phase: 'error', manual: true, error: 'The installer did not start' }); }, INSTALL_TIMEOUT_MS).unref?.();
    setImmediate(() => { try { u.quitAndInstall(false, true); } catch (e) { u.emit('error', e); } });
    return true;
  }

  function openReleasePage() {
    if (releasePage) o.openExternal(releasePage);
    return !!releasePage;
  }

  let timers = [];
  function start() {
    if (!active) return;
    timers.push(setTimeout(() => check(false), FIRST_CHECK_MS));
    timers.push(setInterval(() => check(false), CHECK_EVERY_MS));
    for (const t of timers) t.unref?.();
  }
  function stop() { for (const t of timers) { clearTimeout(t); clearInterval(t); } timers = []; }

  return { check, install, openReleasePage, start, stop, get state() { return state; } };
}
