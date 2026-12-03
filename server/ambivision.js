// AmbiVision network client: discovery, presence, command sending, state reception.
// Follows the networking logic of the original mobile app.
import dgram from 'node:dgram';
import net from 'node:net';
import os from 'node:os';
import { EventEmitter } from 'node:events';
import { PORT, PING, AP_ADDRESS, frame, parsePayload, mergeState, build } from '../public/protocol.js';

const PING_INTERVAL_MS = 5000;
const OFFLINE_AFTER_MS = 16000;

/** IPv4 broadcast addresses of every local interface. */
export function broadcastAddresses() {
  const out = new Set(['255.255.255.255']);
  for (const list of Object.values(os.networkInterfaces())) {
    for (const i of list || []) {
      if (i.family !== 'IPv4' || i.internal || !i.netmask) continue;
      const ip = i.address.split('.').map(Number);
      const mask = i.netmask.split('.').map(Number);
      out.add(ip.map((o, k) => (o & mask[k]) | (~mask[k] & 255)).join('.'));
    }
  }
  return [...out];
}

const ipToInt = (s) => s.split('.').reduce((a, o) => ((a << 8) | (Number(o) & 255)) >>> 0, 0) >>> 0;
const intToIp = (n) => [(n >>> 24) & 255, (n >>> 16) & 255, (n >>> 8) & 255, n & 255].join('.');

/**
 * Every host address of the local IPv4 subnets (except network, broadcast and our own address). Used to
 * look for the device in UNICAST: a device in Wi-Fi power save ignores broadcasts, but the access point
 * queues (and wakes it up for) unicast packets addressed to it.
 * Subnets that are too large (more than maxHosts, e.g. a /16) are skipped so as not to flood.
 */
export function subnetHosts(maxHosts = 1024) {
  const hosts = [];
  for (const list of Object.values(os.networkInterfaces())) {
    for (const i of list || []) {
      if (i.family !== 'IPv4' || i.internal || !i.netmask) continue;
      const ip = ipToInt(i.address), mask = ipToInt(i.netmask);
      const netAddr = (ip & mask) >>> 0, bcast = (netAddr | (~mask >>> 0)) >>> 0;
      if (bcast - netAddr - 1 < 1 || bcast - netAddr - 1 > maxHosts) continue;
      for (let a = netAddr + 1; a < bcast; a++) if (a !== ip) hosts.push(intToIp(a));
    }
  }
  return hosts;
}

export class AmbiVisionClient extends EventEmitter {
  /**
   * @param {object} opts
   * @param {string} [opts.ip]          device IP (otherwise discovery)
   * @param {'udp'|'tcp'} [opts.transport]
   * @param {string[]} [opts.extraTargets] extra discovery targets (e.g. 127.0.0.1)
   * @param {number} [opts.port]
   */
  constructor(opts = {}) {
    super();
    this.port = opts.port || PORT;
    this.transport = opts.transport === 'tcp' ? 'tcp' : 'udp';
    this.extraTargets = opts.extraTargets || [];
    this.devices = new Map(); // ip -> { ip, name, lastSeen }
    this.ip = opts.ip || null;
    this.state = {};
    this.stateVersion = 0;
    this.lastSeen = 0;
    this.udp = null;
    this.tcp = null;
    this.tcpBuffer = '';
    this.image = null; // last photo from the device camera (JPEG Buffer)
    this.imageVersion = 0;
    this.imagePending = null; // JPEG being received (fragmented TCP)
    this.timer = null;
  }

  get online() {
    return !!this.ip && Date.now() - this.lastSeen < OFFLINE_AFTER_MS;
  }

  snapshot() {
    return {
      ip: this.ip,
      transport: this.transport,
      online: this.online,
      lastSeen: this.lastSeen || null,
      devices: [...this.devices.values()],
      state: this.state,
      stateVersion: this.stateVersion,
      imageVersion: this.imageVersion,
    };
  }

  async start() {
    await new Promise((resolve, reject) => {
      this.udp = dgram.createSocket({ type: 'udp4', reuseAddr: true });
      this.udp.on('error', (e) => this.log('error', `UDP: ${e.message}`));
      this.udp.on('message', (msg, rinfo) => this.onMessage(msg.toString('latin1'), rinfo.address, 'udp'));
      this.udp.once('error', reject);
      this.udp.bind(0, () => {
        this.udp.setBroadcast(true);
        this.udp.off('error', reject);
        this.log('info', `UDP listening on local port ${this.udp.address().port}`);
        resolve();
      });
    });
    this.timer = setInterval(() => this.keepAlive(), PING_INTERVAL_MS);
    if (this.ip) {
      this.select(this.ip);
    } else {
      this.discover();
    }
  }

  stop() {
    clearInterval(this.timer);
    this.udp?.close();
    this.tcp?.destroy();
  }

  log(level, msg) {
    this.emit('log', { t: Date.now(), level, msg });
  }

  // --- Discovery & presence ---------------------------------------------------------------------

  /** Targets of a search cycle: broadcast + access point + the whole subnet in unicast. */
  discoveryTargets() {
    return [...broadcastAddresses(), AP_ADDRESS, ...subnetHosts(), ...this.extraTargets];
  }

  /**
   * Sends "AmbiVisionPing" to every target, in small batches so as not to saturate the socket
   * (ENOBUFS) when the subnet has hundreds of hosts.
   */
  sendDiscoveryPings() {
    const targets = this.discoveryTargets();
    let i = 0;
    const burst = () => {
      for (let n = 0; n < 48 && i < targets.length; n++, i++) this.rawUdp(PING, targets[i]);
      if (i < targets.length) setTimeout(burst, 12);
    };
    burst();
  }

  /** Sends "AmbiVisionPing" in broadcast + unicast over the whole subnet; answers fill devices. */
  discover() {
    this.log('info', 'Searching for the device (broadcast + unicast subnet sweep)...');
    this.sendDiscoveryPings();
    // The real device may answer after several seconds (~4 s observed): automatic selection
    // is also attempted at each new answer (onMessage), not only at the end of this delay.
    return new Promise((resolve) => setTimeout(() => {
      this.autoSelect();
      resolve([...this.devices.values()]);
    }, 5000));
  }

  /**
   * Automatic selection if there is a single device (same name seen on several IPs = one). As long as the
   * selected device answers (online), nothing changes; if it no longer answers (IP changed, off), switch to
   * a device seen recently.
   */
  autoSelect() {
    if (this.online) return;
    const now = Date.now();
    const fresh = [...this.devices.values()]
      .filter((d) => !d.ip.startsWith('127.') && now - d.lastSeen < OFFLINE_AFTER_MS);
    if (this.ip && fresh.some((d) => d.ip === this.ip)) return; // the known IP still answers
    if (fresh.length && new Set(fresh.map((d) => d.name)).size === 1) this.select(fresh[0].ip);
  }

  keepAlive() {
    if (this.online) {
      this.rawUdp(PING, this.ip);
      if (this.transport === 'tcp') this.ensureTcp();
    } else {
      // As long as the device is not found (or no longer reachable), actively look for it:
      // wake the known IP in unicast AND sweep the whole subnet.
      if (this.ip) this.rawUdp(PING, this.ip);
      this.sendDiscoveryPings();
      this.autoSelect();
    }
    this.emit('status', this.snapshot());
  }

  select(ip) {
    this.ip = ip;
    this.state = {};
    this.stateVersion++;
    this.log('info', `Device selected: ${ip} (${this.transport.toUpperCase()})`);
    if (this.transport === 'tcp') {
      this.tcp?.destroy();
      this.tcp = null;
      this.ensureTcp();
    }
    this.rawUdp(PING, ip);
    setTimeout(() => this.requestSettings(), 300);
    this.emit('status', this.snapshot());
    this.emit('select', ip);
  }

  // --- Sending ------------------------------------------------------------------------------------

  rawUdp(text, host) {
    const buf = Buffer.from(text, 'latin1');
    this.udp.send(buf, 0, buf.length, this.port, host, (err) => {
      if (err) this.log('error', `Cannot send to ${host}: ${err.message}`);
    });
  }

  ensureTcp() {
    if (this.tcp && !this.tcp.destroyed) return this.tcp;
    const s = net.createConnection({ host: this.ip, port: this.port });
    s.setEncoding('latin1');
    s.setKeepAlive(true, 5000);
    s.on('connect', () => this.log('info', `TCP connected to ${this.ip}`));
    s.on('data', (d) => this.onMessage(d, this.ip, 'tcp'));
    s.on('error', (e) => this.log('error', `TCP: ${e.message}`));
    s.on('close', () => { if (this.tcp === s) this.tcp = null; });
    this.tcp = s;
    return s;
  }

  /** Sends a payload (without prefix) to the selected device. */
  send(payload) {
    if (!this.ip) throw new Error('No device selected');
    const text = frame(payload);
    // The SSH password must appear neither in the console nor in the log
    this.log('tx', text.replace(/SSH_PASSWORD=(\{[^}]*\})+/, 'SSH_PASSWORD={••••••}'));
    if (this.transport === 'tcp') this.ensureTcp().write(text, 'latin1');
    else this.rawUdp(text, this.ip);
    return text;
  }

  requestSettings() {
    if (this.ip) this.send(build.getAllSettings());
  }

  /** Reads the settings back shortly after a burst of commands. */
  scheduleRefresh(ms = 900) {
    clearTimeout(this.refreshTimer);
    this.refreshTimer = setTimeout(() => this.requestSettings(), ms);
  }

  /**
   * Initial Wi-Fi setup: the phone/PC must be connected to the device's "ambivisionpro" access point.
   * Sent over UDP AND TCP to 10.42.0.1.
   */
  sendWifi(ssid, password) {
    const text = frame(build.connectionProp(ssid, password));
    this.log('tx', text.replace(/\}\{.*\}/, '}{••••••}'));
    this.rawUdp(text, AP_ADDRESS);
    return new Promise((resolve) => {
      const s = net.createConnection({ host: AP_ADDRESS, port: this.port });
      const done = (ok, msg) => { s.destroy(); resolve({ ok, msg }); };
      s.setTimeout(4000, () => done(false, 'TCP timeout (UDP sent anyway)'));
      s.on('connect', () => { s.write(text, 'latin1'); setTimeout(() => done(true, 'Sent'), 300); });
      s.on('error', (e) => done(false, `TCP: ${e.message} (UDP sent anyway)`));
    });
  }

  // --- Reception ----------------------------------------------------------------------------------

  /**
   * Camera photo: the device sends "IMAGE" followed by the raw JPEG bytes. Over TCP the picture may
   * arrive in several chunks.
   * Returns the text without the binary part.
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
    this.image = Buffer.from(latin1, 'latin1');
    this.imageVersion++;
    this.log('info', `Camera photo received (${Math.round(this.image.length / 1024)} KB)`);
    this.emit('image', { version: this.imageVersion });
  }

  onMessage(raw, from, via) {
    const text = from === this.ip ? this.extractImage(raw) : raw;
    if (!text.trim()) { this.lastSeen = Date.now(); return; }
    const parsed = parsePayload(text);
    if (parsed.type === 'PING') {
      const known = this.devices.get(from);
      this.devices.set(from, { ip: from, name: parsed.name, lastSeen: Date.now() });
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
