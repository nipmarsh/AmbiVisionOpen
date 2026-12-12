// AmbiVision network client for Node: the platform-neutral logic of public/net-client.js on dgram + net
// (UDP by default, TCP transport, Wi-Fi setup over UDP and TCP).
import dgram from 'node:dgram';
import net from 'node:net';
import os from 'node:os';
import { AP_ADDRESS, frame, build } from '../public/protocol.js';
import { NetClient, broadcastAddresses as bcast, subnetHosts as hosts } from '../public/net-client.js';

/** IPv4 interfaces of this machine (non-internal). */
function localInterfaces() {
  return Object.values(os.networkInterfaces()).flat()
    .filter((i) => i && i.family === 'IPv4' && !i.internal && i.netmask)
    .map((i) => ({ address: i.address, netmask: i.netmask }));
}
export const broadcastAddresses = () => bcast(localInterfaces());
export const subnetHosts = (maxHosts) => hosts(localInterfaces(), maxHosts);

export class AmbiVisionClient extends NetClient {
  constructor(opts = {}) {
    super(opts);
    this.udp = null;
    this.tcp = null;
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
    this.startTimers();
  }

  stop() {
    super.stop();
    this.udp?.close();
    this.tcp?.destroy();
  }

  interfaces() { return localInterfaces(); }

  udpSend(text, host) {
    const buf = Buffer.from(text, 'latin1');
    this.udp.send(buf, 0, buf.length, this.port, host, (err) => {
      if (err) { this.log('error', `Cannot send to ${host}: ${err.message}`); this.noteSendError(host, err); }
    });
  }

  // --- TCP transport -----------------------------------------------------------------------------
  onSelect() {
    if (this.transport !== 'tcp') return;
    this.tcp?.destroy();
    this.tcp = null;
    this.ensureTcp();
  }

  onKeepAlive() { if (this.transport === 'tcp') this.ensureTcp(); }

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

  tcpWrite(text) { this.ensureTcp().write(text, 'latin1'); }

  /** Wi-Fi setup: sent over UDP AND TCP to 10.42.0.1 (the device's access point). */
  async sendWifi(ssid, password) {
    const { text, sealed } = await this.wifiFrame(ssid, password);
    this.udpSend(text, AP_ADDRESS);
    const how = sealed ? 'Sent encrypted' : 'Sent';
    return new Promise((resolve) => {
      const s = net.createConnection({ host: AP_ADDRESS, port: this.port });
      const done = (ok, msg) => { s.destroy(); resolve({ ok, sealed, msg }); };
      s.setTimeout(4000, () => done(false, `${how} over UDP (TCP timeout)`));
      s.on('connect', () => { s.write(text, 'latin1'); setTimeout(() => done(true, how), 300); });
      s.on('error', (e) => done(false, `${how} over UDP (TCP: ${e.message})`));
    });
  }
}
