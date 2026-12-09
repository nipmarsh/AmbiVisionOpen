#!/usr/bin/env python3
"""Fake WLED controller for the firmware smoke test (tools/smoke-wled.sh), standard library only.

- HTTP on --http-port: GET /json/info -> {"ver": ..., "leds": {"count": N}, "name": ...}
- UDP 4048: DDP packets checked as WLED reads them (wled00/e131.cpp, handleDDPPacket): version 1 flag,
  data type RGB24, destination 1 (display), byte offset and length in big endian, push on the last packet.
- mDNS on 5353: answers "_wled._tcp.local" queries (PTR, SRV, TXT mac=, A 127.0.0.1) like an ESP32.
- Then drives the device over UDP 45457:
  basic:  enables the WLED output at 127.0.0.1, reads the state ("5"), checks that frames arrive with the LED
          count announced here (adopted by the device), then switches back to the MagicLink;
  follow: WLED_SCAN must list this fake WLED; then the output is set to a dead address with this MAC: the
          device must find it again by mDNS (DHCP moved it) and send frames to 127.0.0.1.
Exit code 0 when everything matched, 1 otherwise.
"""
import argparse
import json
import socket
import struct
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

ap = argparse.ArgumentParser()
ap.add_argument('--leds', type=int, default=300)
ap.add_argument('--http-port', type=int, default=80)
ap.add_argument('--device', default='127.0.0.1')
ap.add_argument('--seconds', type=float, default=20)
ap.add_argument('--scenario', choices=['basic', 'follow'], default='basic')
MAC = 'a1b2c3d4e5f6'
args = ap.parse_args()

stats = {'frames': 0, 'packets': 0, 'bad': [], 'sizes': set(), 'info': 0, 'seqs': set(), 'colour': None}
lock = threading.Lock()


class Info(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != '/json/info':
            self.send_error(404)
            return
        body = json.dumps({'ver': '0.15.3', 'leds': {'count': args.leds, 'maxpwr': 8000}, 'name': 'Fake WLED', 'mac': MAC}).encode()
        with lock:
            stats['info'] += 1
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


def ddp_receiver():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(('0.0.0.0', 4048))
    frame = bytearray()
    while True:
        p, _ = s.recvfrom(2048)
        with lock:
            stats['packets'] += 1
            if len(p) < 10:
                stats['bad'].append('short packet')
                continue
            flags, seq, dtype, dest = p[0], p[1], p[2], p[3]
            off, n = struct.unpack('>IH', p[4:10])
            if flags & 0xC0 != 0x40 or flags & ~0x41:
                stats['bad'].append(f'flags {flags:#x}')
            if dtype != 0x0B or dest != 1:
                stats['bad'].append(f'type {dtype:#x} dest {dest}')
            if not 1 <= seq <= 15:
                stats['bad'].append(f'sequence {seq}')
            if len(p) != 10 + n or n > 1440 or off != len(frame):
                stats['bad'].append(f'offset {off} length {n} packet {len(p)} (frame so far {len(frame)})')
            frame += p[10:]
            if flags & 0x01:  # push: frame complete
                stats['frames'] += 1
                stats['sizes'].add(len(frame))
                stats['seqs'].add(seq)
                stats['colour'] = tuple(frame[:3])
                frame = bytearray()


def dns_name(*labels):
    return b''.join(bytes([len(l)]) + l.encode() for l in labels) + b'\0'


def rr(name, rtype, rdata):
    return name + struct.pack('>HHIH', rtype, 0x8001, 120, len(rdata)) + rdata


def mdns_responder():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(('0.0.0.0', 5353))
    s.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, socket.inet_aton('224.0.0.251') + socket.inet_aton('0.0.0.0'))
    inst = dns_name('wled-d4e5f6', '_wled', '_tcp', 'local')
    host = dns_name('wled-d4e5f6', 'local')
    txt = bytes([4 + len(MAC)]) + b'mac=' + MAC.encode()
    answer = (struct.pack('>HHHHHH', 0, 0x8400, 0, 1, 0, 3)
              + rr(dns_name('_wled', '_tcp', 'local'), 12, inst)
              + rr(inst, 33, struct.pack('>HHH', 0, 0, 80) + host)
              + rr(inst, 16, txt)
              + rr(host, 1, socket.inet_aton('127.0.0.1')))
    while True:
        q, src = s.recvfrom(2048)
        if len(q) < 12 or q[2] & 0x80 or b'_wled' not in q:
            continue  # answers (ours included) and other queries
        with lock:
            stats['mdns'] = stats.get('mdns', 0) + 1
        # legacy unicast (source port != 5353): straight back to the sender; otherwise to the group
        s.sendto(answer, src if src[1] != 5353 else ('224.0.0.251', 5353))


threading.Thread(target=mdns_responder, daemon=True).start()
threading.Thread(target=HTTPServer(('0.0.0.0', args.http_port), Info).serve_forever, daemon=True).start()
threading.Thread(target=ddp_receiver, daemon=True).start()

ctl = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
ctl.settimeout(2)


def send(text):
    ctl.sendto(text.encode('latin-1'), (args.device, 45457))


def state():
    send('AmbiVision5')
    out = b''
    try:
        while True:
            d, _ = ctl.recvfrom(65536)
            out += d
            if b'WLED=' in out:
                break
    except socket.timeout:
        pass
    line = next((l for l in out.decode('latin-1').split('\n') if 'WLED=' in l), '')
    count = next((l for l in out.decode('latin-1').split('\n') if 'LEDS_COUNT=' in l), '')
    return line.strip(), count.strip()


for _ in range(30):  # the device starts
    send('AmbiVisionPing')
    try:
        ctl.recvfrom(2048)
        break
    except socket.timeout:
        pass
else:
    sys.exit('device not answering on 45457')

def full_state():
    send('AmbiVision5')
    out = b''
    try:
        while True:
            d, _ = ctl.recvfrom(65536)
            out += d
            if b'WLED=' in out:
                break
    except socket.timeout:
        pass
    return out.decode('latin-1')


if args.scenario == 'follow':
    send('AmbiVision4 WLED_SCAN={}\n')
    listed = False
    for _ in range(10):
        time.sleep(2)
        st = full_state()
        line = next((l.strip() for l in st.split('\n') if 'WLED_FOUND=' in l), '')
        print(line, '| mDNS queries answered:', stats.get('mdns', 0))
        if f'd{{127.0.0.1|Fake WLED|{args.leds}|{MAC}}}' in line and 's{0}' in line:
            listed = True
            break
    # the controller "moved": the device knows a dead address and the MAC
    send(f'AmbiVision4 WLED= e{{1}} a{{10.99.99.99}} m{{{MAC}}}\n')
    deadline = time.time() + args.seconds
    followed = False
    while time.time() < deadline:
        time.sleep(3)
        line, _ = state()
        with lock:
            print(line, '| frames', stats['frames'])
            if 'a{127.0.0.1}' in line and 'o{1}' in line and stats['frames'] >= 10:
                followed = True
                break
    with lock:
        bad = stats['bad']
    ok = listed and followed and not bad
    print('listed:', listed, 'followed:', followed, 'malformed:', bad[:3])
    print('OK' if ok else 'FAILED')
    sys.exit(0 if ok else 1)

send('AmbiVision4 WLED= e{1} a{127.0.0.1}\n')
deadline = time.time() + args.seconds
ok = False
while time.time() < deadline:
    time.sleep(2)
    line, count = state()
    with lock:
        sizes = sorted(stats['sizes'])
        print(f'{line} | {count} | frames {stats["frames"]} packets {stats["packets"]} sizes {sizes[-3:]} info {stats["info"]}')
        if f'n{{{args.leds}}}' in line and 'o{1}' in line and args.leds * 3 in stats['sizes'] and stats['frames'] >= 10:
            ok = True
            break

with lock:
    print('first colour', stats['colour'], 'sequences seen', sorted(stats['seqs']))
    if stats['bad']:
        print('MALFORMED:', stats['bad'][:5])
        ok = False
# Back to the MagicLink: the frames stop
send('AmbiVision4 WLED= e{0}\n')
time.sleep(2)
with lock:
    before = stats['frames']
time.sleep(3)
with lock:
    after = stats['frames']
line, _ = state()
print(line, '| frames after switching back:', after - before)
ok = ok and after == before and 'e{0} a{127.0.0.1}' in line
print('OK' if ok else 'FAILED')
sys.exit(0 if ok else 1)
