// AmbiVision network client, platform-neutral: discovery, presence, command sending, state reception.
// Follows the networking logic of the original mobile app. The platform supplies the sockets:
//   - Node (server/ambivision.js): dgram + net;
//   - mobile app (mobile/bridge.js): the native AmbiNet plugin (Capacitor).
// Subclasses implement:
//   udpSend(text, host)  send a latin-1 string to host:port over UDP
//   interfaces()         [{ address, netmask }] of the local IPv4 interfaces (non-internal)
// and may override tcpWrite(text) (TCP transport) and sendWifi(ssid, password).
import { PORT, PING, AP_ADDRESS, frame, parsePayload, countAcks, mergeState, build } from './protocol.js';
import { canSeal, sealWifi } from './seal.js';

const PING_INTERVAL_MS = 5000;
const OFFLINE_AFTER_MS = 16000;
const STALE_AFTER_MS = 120000;
const BLOCK_MEMORY = 3 * PING_INTERVAL_MS; // a block is reported until 3 ping rounds pass without a refused broadcast

export const ipToInt = (s) => s.split('.').reduce((a, o) => ((a << 8) | (Number(o) & 255)) >>> 0, 0) >>> 0;
export const intToIp = (n) => [(n >>> 24) & 255, (n >>> 16) & 255, (n >>> 8) & 255, n & 255].join('.');

/** IPv4 broadcast addresses of the given interfaces (+ the limited broadcast). */
export function broadcastAddresses(ifaces) {
  const out = new Set(['255.255.255.255']);
  for (const i of ifaces) {
    const ip = ipToInt(i.address), mask = ipToInt(i.netmask);
    out.add(intToIp((ip & mask) | (~mask >>> 0)));
  }
  return [...out];
}

/**
 * Every host address of the given IPv4 subnets (except network, broadcast and our own address). Used to look
 * for the device in UNICAST: a device in Wi-Fi power save ignores broadcasts, but the access point queues (and
 * wakes it up for) unicast packets addressed to it. Subnets larger than maxHosts (e.g. a /16) are skipped.
 */
export function subnetHosts(ifaces, maxHosts = 1024) {
  const hosts = [];
  for (const i of ifaces) {
    const ip = ipToInt(i.address), mask = ipToInt(i.netmask);
    const netAddr = (ip & mask) >>> 0, bcast = (netAddr | (~mask >>> 0)) >>> 0;
    if (bcast - netAddr - 1 < 1 || bcast - netAddr - 1 > maxHosts) continue;
    for (let a = netAddr + 1; a < bcast; a++) if (a !== ip) hosts.push(intToIp(a));
  }
  return hosts;
}

/** Minimal event emitter (same on/off/emit as Node's for what is used here). */
class Emitter {
  constructor() { this._ev = {}; }
  on(e, f) { (this._ev[e] ||= []).push(f); return this; }
  off(e, f) { this._ev[e] = (this._ev[e] || []).filter((g) => g !== f); return this; }
  emit(e, ...a) { for (const f of this._ev[e] || []) f(...a); return true; }
}

export class NetClient extends Emitter {
  /**
   * @param {object} opts
   * @param {string} [opts.ip]          device IP (otherwise discovery)
   * @param {'udp'|'tcp'} [opts.transport]
   * @param {string[]} [opts.extraTargets] extra discovery targets (e.g. 127.0.0.1)
   * @param {number} [opts.port]
   * @param {boolean} [opts.fixed]      the device is this machine (server on the box): never look for another one
   */
  constructor(opts = {}) {
    super();
    this.port = opts.port || PORT;
    this.transport = opts.transport === 'tcp' ? 'tcp' : 'udp';
    this.extraTargets = opts.extraTargets || [];
    this.devices = new Map(); // ip -> { ip, name, lastSeen }
    this.sealKeys = new Map(); // ip -> WIFI_SEAL key of the device (sealed Wi-Fi credentials)
    this.ip = opts.ip || null;
    this.fixed = !!opts.fixed;
    this.blockedAt = 0;      // last refused broadcast (see noteSendError)
    this.state = {};
    this.stateVersion = 0;
    this.acks = 0;           // "Ok" answers received from the selected device (one per command handled)
    this.ackWaiters = new Set();
    this.lastSeen = 0;
    this.image = null; // last photo from the device camera (JPEG bytes, Uint8Array)
    this.imageVersion = 0;
    this.imagePending = null; // JPEG being received (fragmented TCP)
    this.timer = null;
  }

  // --- Platform hooks ---------------------------------------------------------------------------
  udpSend(_text, _host) { throw new Error('udpSend not implemented'); }
  interfaces() { return []; }
  tcpWrite(text) { this.udpSend(text, this.ip); }

  /** Where Wi-Fi credentials go: the device's access point, or the device itself when we run on it. */
  get wifiTarget() { return this.fixed ? this.ip : AP_ADDRESS; }

  get online() {
    return !!this.ip && Date.now() - this.lastSeen < OFFLINE_AFTER_MS;
  }

  snapshot() {
    return {
      ip: this.ip,
      transport: this.transport,
      online: this.online,
      lastSeen: this.lastSeen || null,
      // On the box: the device is 127.0.0.1 for us, `address` is what the user and the projector can open
      onBox: this.fixed,
      address: this.fixed ? this.interfaces()[0]?.address || null : this.ip,
      devices: [...this.devices.values()],
      update: this.update || null, // firmware update followed by the server: { build, phase, sent, total }
      release: this.release || null, // on the box: newer version on GitHub, { build, version, phase } (server/releases.js)
      state: this.state,
      stateVersion: this.stateVersion,
      imageVersion: this.imageVersion,
      // The system refuses our datagrams (macOS "Local Network" permission not granted)
      blocked: this.blockedAt > 0 && Date.now() - this.blockedAt < BLOCK_MEMORY,
    };
  }

  /**
   * A failed send. A refused BROADCAST says the system blocks the local network (macOS 15 and later, until
   * the user allows the app): a broadcast needs no answer from any device, unlike a unicast to a box that is
   * off (EHOSTUNREACH too, once ARP gives up).
   */
  noteSendError(host, err) {
    if (/(^|\.)255$/.test(host) && /EHOSTUNREACH|EPERM|EACCES/.test(err?.code || err?.message || '')) {
      if (!this.blockedAt) this.log('error', 'The system blocks the local network: no datagram can leave');
      this.blockedAt = Date.now();
    }
  }

  /** Call once the socket is open. */
  startTimers() {
    this.timer = setInterval(() => this.keepAlive(), PING_INTERVAL_MS);
    if (this.ip) this.select(this.ip);
    else this.discover();
  }

  stop() { clearInterval(this.timer); }

  log(level, msg) {
    this.emit('log', { t: Date.now(), level, msg });
  }

  // --- Discovery & presence ---------------------------------------------------------------------

  /** Targets of a search cycle: broadcast + access point + the whole subnet in unicast. */
  discoveryTargets() {
    if (this.fixed) return [this.ip];
    const ifaces = this.interfaces();
    return [...broadcastAddresses(ifaces), AP_ADDRESS, ...subnetHosts(ifaces), ...this.extraTargets];
  }

  /** Sends "AmbiVisionPing" to every target, in small batches (the subnet can have hundreds of hosts). */
  sendDiscoveryPings() {
    const targets = this.discoveryTargets();
    let i = 0;
    const burst = () => {
      for (let n = 0; n < 48 && i < targets.length; n++, i++) this.udpSend(PING, targets[i]);
      if (i < targets.length) setTimeout(burst, 12);
    };
    burst();
  }

  /** Sends "AmbiVisionPing" in broadcast + unicast over the whole subnet; answers fill devices. */
  discover() {
    this.log('info', 'Searching for the device (broadcast + unicast subnet sweep)...');
    this.sendDiscoveryPings();
    // The real device may answer after several seconds (~4 s observed): automatic selection is also
    // attempted at each new answer (onMessage), not only at the end of this delay.
    return new Promise((resolve) => setTimeout(() => {
      this.autoSelect();
      resolve([...this.devices.values()]);
    }, 5000));
  }

  /**
   * Automatic selection if there is a single device (same name seen on several IPs = one). As long as the
   * selected device answers, nothing changes; if it no longer answers, switch to a device seen recently.
   */
  autoSelect() {
    if (this.fixed || this.online) return;
    const now = Date.now();
    const fresh = [...this.devices.values()]
      .filter((d) => !d.ip.startsWith('127.') && now - d.lastSeen < OFFLINE_AFTER_MS);
    if (this.ip && fresh.some((d) => d.ip === this.ip)) return; // the known IP still answers
    if (fresh.length && new Set(fresh.map((d) => d.name)).size === 1) this.select(fresh[0].ip);
  }

  keepAlive() {
    // Devices silent for 2 min leave the list (unplugged, access point closed); the selected one stays
    const before = this.devices.size;
    for (const [ip, d] of this.devices) if (ip !== this.ip && Date.now() - d.lastSeen > STALE_AFTER_MS) this.devices.delete(ip);
    if (this.devices.size !== before) this.emit('status', this.snapshot());
    if (this.online) {
      this.udpSend(PING, this.ip);
      this.onKeepAlive?.();
    } else {
      // As long as the device is not found (or no longer reachable), look for it actively:
      // wake the known IP in unicast AND sweep the whole subnet.
      if (this.ip) this.udpSend(PING, this.ip);
      this.sendDiscoveryPings();
      this.autoSelect();
    }
    this.emit('status', this.snapshot());
  }

  select(ip) {
    if (this.fixed && ip !== this.ip) return;
    this.ip = ip;
    this.state = {};
    this.stateVersion++;
    this.log('info', `Device selected: ${ip} (${this.transport.toUpperCase()})`);
    this.onSelect?.(ip);
    this.udpSend(PING, ip);
    setTimeout(() => this.requestSettings(), 300);
    this.emit('status', this.snapshot());
    this.emit('select', ip);
  }

  // --- Sending ------------------------------------------------------------------------------------

  /** Sends a payload (without prefix) to the selected device. */
  send(payload) {
    if (!this.ip) throw new Error('No device selected');
    const text = frame(payload);
    // The SSH password must appear neither in the console nor in the log
    this.log('tx', text.replace(/SSH_PASSWORD=(\{[^}]*\})+/, 'SSH_PASSWORD={••••••}'));
    if (this.transport === 'tcp') this.tcpWrite(text);
    else this.udpSend(text, this.ip);
    return text;
  }

  requestSettings() {
    if (this.ip) this.send(build.getAllSettings());
  }

  /**
   * Sends payloads and waits for the device's "Ok" (one per command, sent once the command is handled).
   * Resolves { sent, acked, expected }: acked < expected means some commands were not confirmed (UDP datagram
   * lost, device offline or busy). Every command of the remote goes through here: see CLAUDE.md, "Every send
   * is confirmed".
   */
  async sendConfirmed(payloads, timeoutMs = 2000) {
    const start = this.acks;
    const sent = payloads.map((p) => this.send(p));
    // Reads get their own answer instead of "Ok" (5: the state, 9: the result/photo, the ping): not counted.
    const expected = payloads.filter((p) => !/^(5|9)\s*$|^Ping/.test(String(p))).length;
    if (expected && this.acks - start < expected) {
      await new Promise((resolve) => {
        const w = () => { if (this.acks - start >= expected) done(); };
        const timer = setTimeout(() => done(), timeoutMs);
        const done = () => { clearTimeout(timer); this.ackWaiters.delete(w); resolve(); };
        this.ackWaiters.add(w);
      });
    }
    return { sent, acked: Math.min(expected, this.acks - start), expected };
  }

  /** Named commands of build.* (the /api/cmd route of the server and of the phone app). */
  async runCommands(list) {
    const payloads = list.map(({ name, args = [] }) => {
      const fn = build[name];
      if (typeof fn !== 'function') throw Object.assign(new Error(`Unknown command: ${name}`), { code: 400 });
      return fn(...args);
    });
    const r = await this.sendConfirmed(payloads);
    // State read back: the remote shows what the device kept, not what was sent
    if (!list.every((c) => c.name === 'getAllSettings')) this.scheduleRefresh();
    return r;
  }

  /** Reads the settings back several times: for a change the device makes in the background (SSH password). */
  refreshSeries(delays = [1000, 2500, 4500, 7000, 10000, 14000]) {
    for (const ms of delays) setTimeout(() => this.requestSettings(), ms);
  }

  /** Reads the settings back shortly after a burst of commands. */
  scheduleRefresh(ms = 900) {
    clearTimeout(this.refreshTimer);
    this.refreshTimer = setTimeout(() => this.requestSettings(), ms);
  }

  /**
   * Initial Wi-Fi setup: the phone/PC must be connected to the device's "ambivisionpro" access point.
   * Sent over UDP (TCP as well where the platform supports it: subclasses).
   */
  /**
   * Wi-Fi setup frame for the device's access point. The access point is open: the credentials are sealed
   * for the device key (WIFI_SEAL, asked for if not known yet) when the device and this platform support it;
   * otherwise (original firmware, old WebView) they go in clear, as the original app did.
   * Returns { text, sealed }.
   */
  async wifiFrame(ssid, password) {
    let key = this.sealKeys.get(this.wifiTarget) || (this.ip === this.wifiTarget && this.state.wifiSeal);
    if (!key) {
      this.udpSend(frame(build.getAllSettings()), this.wifiTarget);
      for (let i = 0; i < 25 && !key; i++) {
        await new Promise((r) => setTimeout(r, 100));
        key = this.sealKeys.get(this.wifiTarget);
      }
    }
    if (key && await canSeal()) {
      const text = frame(build.connectionSealed(await sealWifi(key, ssid, password)));
      this.log('tx', 'CONNECTION_SEALED (Wi-Fi credentials, encrypted)');
      return { text, sealed: true };
    }
    this.log('info', key ? 'This platform cannot encrypt: Wi-Fi credentials sent in clear'
      : 'Device without encryption support: Wi-Fi credentials sent in clear');
    const text = frame(build.connectionProp(ssid, password));
    this.log('tx', text.replace(/\}\{.*\}/, '}{••••••}'));
    return { text, sealed: false };
  }

  async sendWifi(ssid, password) {
    const { text, sealed } = await this.wifiFrame(ssid, password);
    this.udpSend(text, this.wifiTarget);
    return { ok: true, sealed, msg: sealed ? 'Sent encrypted (UDP)' : 'Sent (UDP)' };
  }

  // --- Reception ----------------------------------------------------------------------------------

  /**
   * Camera photo: the device sends "IMAGE" followed by the raw JPEG bytes (here as a latin-1 string). Over
   * TCP the picture may arrive in several chunks. Returns the text without the binary part.
   */
  extractImage(text) {
    if (this.imagePending) {
      this.imagePending.data += text;
      const end = this.imagePending.data.lastIndexOf('\xFF\xD9');
      if (end >= 0 || Date.now() - this.imagePending.t > 3000) {
        this.storeImage(this.imagePending.data.slice(0, end >= 0 ? end + 2 : undefined));
        const rest = end >= 0 ? this.imagePending.data.slice(end + 2) : '';
        this.imagePending = null;
        return rest;
      }
      return '';
    }
    const i = text.indexOf('IMAGE');
    if (i < 0 || /^IMAGE\s*=?\s*\{?\d/.test(text.slice(i))) return text;
    const soi = text.indexOf('\xFF\xD8', i);
    if (soi < 0 || soi > i + 16) return text;
    const end = text.lastIndexOf('\xFF\xD9');
    if (end > soi) {
      this.storeImage(text.slice(soi, end + 2));
      return text.slice(0, i) + text.slice(end + 2);
    }
    this.imagePending = { data: text.slice(soi), t: Date.now() };
    return text.slice(0, i);
  }

  storeImage(latin1) {
    const b = new Uint8Array(latin1.length);
    for (let k = 0; k < latin1.length; k++) b[k] = latin1.charCodeAt(k) & 255;
    this.image = b;
    this.imageVersion++;
    this.log('info', `Camera photo received (${Math.round(b.length / 1024)} KB)`);
    this.emit('image', { version: this.imageVersion });
  }

  /** A datagram or TCP chunk received from `from` (latin-1 string). */
  onMessage(raw, from, via) {
    this.blockedAt = 0;
    const text = from === this.ip ? this.extractImage(raw) : raw;
    if (!text.trim()) { this.lastSeen = Date.now(); return; }
    const parsed = parsePayload(text);
    if (parsed.state.wifiSeal) this.sealKeys.set(from, parsed.state.wifiSeal);
    if (parsed.type === 'PING') {
      const known = this.devices.get(from);
      // The same device at another address (it left its access point for the home Wi-Fi, or got a new
      // DHCP lease): the old entry is dropped, so the list does not show it twice
      for (const [ip, d] of this.devices) if (ip !== from && d.name === parsed.name) this.devices.delete(ip);
      this.devices.set(from, { ip: from, name: parsed.name, magicLink: parsed.magicLink, lastSeen: Date.now() });
      if (!known) {
        this.log('info', `Device found: ${parsed.name} @ ${from}`);
        this.autoSelect();
      }
    } else {
      this.log('rx', `${from} [${via}] ${text.trim().slice(0, 500)}`);
    }
    if (from !== this.ip) {
      this.emit('status', this.snapshot());
      return;
    }
    this.lastSeen = Date.now();
    if (parsed.type === 'PING' && parsed.name) this.state.deviceName = parsed.name;
    const acks = countAcks(text);
    if (acks) {
      this.acks += acks;
      for (const w of this.ackWaiters) w();
    }
    if (parsed.type === 'REQUESTED_DATA') {
      mergeState(this.state, parsed.state);
      this.stateVersion++;
      if (parsed.state.needSystemTime) {
        this.log('info', 'The device asks for the time: sending date and time');
        this.send(build.setDateAndClock(new Date()));
      }
      this.emit('state', this.state);
    }
    this.emit('status', this.snapshot());
  }
}
