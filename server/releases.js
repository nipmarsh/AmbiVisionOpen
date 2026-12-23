// Updates from GitHub, on the box only (the firmware has no TLS). Looks for a newer release than the running build,
// tells the remote (status.release) and hands the .ambi file to the updater of the firmware, which checks its signature.
// By itself (FIRMWARE_AUTO_UPDATE) only while the LEDs are off or in standby: installing restarts the program.
const REPO = 'nipmarsh/AmbiVisionOpen';
export const RELEASE_API = `https://api.github.com/repos/${REPO}/releases/latest`;
const MAX_SIZE = 40e6;

/** The box update in a GitHub release: { build, version, name, url, size }, or null. */
export function pickRelease(json) {
  for (const a of Array.isArray(json?.assets) ? json.assets : []) {
    const m = /^ambivision-\w+-(\d+)\.ambi$/.exec(a?.name || '');
    if (m && a.size > 0 && a.size <= MAX_SIZE && a.browser_download_url) {
      return { build: +m[1], version: String(json.tag_name || '').replace(/^v/, ''), name: a.name, url: a.browser_download_url, size: a.size };
    }
  }
  return null;
}

/** Nothing on the LEDs: switched off, or capture in standby (no moving picture), and no calibration. */
export function isIdle(s) {
  if (!s || s.calibration?.active) return false;
  if (s.currentMode === 4) return true;
  return s.currentMode === 1 && !!s.motionLive && !s.motionLive.active && Date.now() - s.motionLive.at < 30000;
}

export class Releases {
  /**
   * @param {{api?: string, state: () => object, refresh: () => void, busy: () => boolean,
   *   deliver: (file: Buffer, release: object) => Promise<void>, changed: () => void, log: (m: string) => void,
   *   failed?: number, saveFailed?: (build: number) => void, fetch?: typeof fetch}} o
   *   state: last state of the device; busy: an update is being installed; failed: build that did not install before
   */
  constructor(o) {
    Object.assign(this, { failed: 0, saveFailed() {}, fetch: globalThis.fetch }, o);
    this.api ||= RELEASE_API;
    this.release = null; // newer release found
    this.phase = 'available'; // or 'downloading', 'failed'
    this.idleSeen = 0;
    this.retryAt = 0; // after a failed download, not by itself before
  }

  /** For the remote; null when there is nothing newer. */
  view() {
    const r = this.release, running = this.state().build;
    return r && running && r.build > running ? { build: r.build, version: r.version, phase: this.phase } : null;
  }

  start({ firstMs = 60000, checkMs = 6 * 3600e3, tickMs = 60000 } = {}) {
    const look = () => this.check().catch((e) => this.log(`GitHub releases: ${e.message}`));
    this.timers = [setTimeout(look, firstMs), setInterval(look, checkMs), setInterval(() => this.tick().catch((e) => this.log(`Update from GitHub: ${e.message}`)), tickMs)];
  }

  stop() { for (const t of this.timers || []) clearTimeout(t); }

  async get(url, timeoutMs, accept) {
    const r = await this.fetch(url, { headers: { Accept: accept, 'User-Agent': 'ambi-web' }, signal: AbortSignal.timeout(timeoutMs) });
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    return r;
  }

  async check() {
    if (this.phase === 'downloading' || this.busy()) return;
    const found = pickRelease(await (await this.get(this.api, 20000, 'application/vnd.github+json')).json());
    if (found?.build === this.release?.build) return;
    this.release = found;
    this.phase = found && found.build === this.failed ? 'failed' : 'available';
    this.idleSeen = 0;
    if (this.view()) this.log(`Version ${found.version} (build ${found.build}) available on GitHub`);
    this.changed();
  }

  /** Every minute: installs by itself once the LEDs have been idle twice in a row. */
  async tick() {
    if (!this.view() || this.phase !== 'available' || this.busy() || !this.state().updateAutomatically || Date.now() < this.retryAt) { this.idleSeen = 0; return; }
    this.idleSeen = isIdle(this.state()) ? this.idleSeen + 1 : 0;
    if (this.idleSeen >= 2) return this.install(true);
    this.refresh(); // fresh state for the next minute
  }

  async install(whenIdle = false) {
    const r = this.release;
    if (!this.view()) throw new Error('No newer version');
    if (this.phase === 'downloading' || this.busy()) throw new Error('An update is already in progress');
    this.phase = 'downloading';
    this.idleSeen = 0;
    this.changed();
    try {
      const file = Buffer.from(await (await this.get(r.url, 5 * 60000, 'application/octet-stream')).arrayBuffer());
      if (file.length !== r.size) throw new Error('Incomplete download');
      // The LEDs may have come back on during the download: later, then
      if (whenIdle && !isIdle(await this.freshState())) { this.log('Update postponed: the LEDs are in use'); return; }
      await this.deliver(file, r);
    } catch (e) {
      this.retryAt = Date.now() + 3600e3;
      throw e;
    } finally {
      this.phase = 'available'; // a failed download is tried again in an hour; a failed installation is not (done)
      this.changed();
    }
  }

  async freshState() {
    this.refresh();
    await new Promise((resolve) => setTimeout(resolve, this.settleMs ?? 1500));
    return this.state();
  }

  /** Result of the installation, reported by the device: a build that failed is not tried again by itself. */
  done(build, ok) {
    if (ok || build !== this.release?.build) return this.changed();
    this.failed = build;
    this.saveFailed(build);
    this.phase = 'failed';
    this.changed();
  }
}
