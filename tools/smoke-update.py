#!/usr/bin/env python3
"""Firmware update end to end (tools/smoke-update.sh), standard library + openssl. Serves a signed release of fake files to
the firmware running in the same container, asks for the update over UDP 45457 and checks what is installed.

  full:    binary + Matter bridge + web remote -> all three, and only the two newest web remotes kept
  plain:   release without any extra file      -> the binary
  missing: the web remote is announced but 404 -> the binary and the bridge (desktop apps up to 1.1.2)
  badsig:  the web remote has a wrong signature -> nothing at all
"""
import hashlib
import json
import os
import socket
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

scenario, rt = sys.argv[1], sys.argv[2]
N = 99999
binary, matter, web = f'ambivision_{N}', f'ambi-matter_{N}.mjs', f'ambi-web_{N}.mjs'
files = {}


def sh(*a):
    return subprocess.run(a, check=True, capture_output=True).stdout


sh('openssl', 'genrsa', '-out', '/tmp/key.pem', '2048')
sh('openssl', 'rsa', '-in', '/tmp/key.pem', '-pubout', '-out', f'{rt}/update_pub.pem')
for n in (binary, matter, web):
    files[n] = f'fake {n}\n'.encode() * 2000
    with open('/tmp/f', 'wb') as f:
        f.write(files[n])
    files[n + '.sig'] = sh('openssl', 'dgst', '-sha256', '-sign', '/tmp/key.pem', '/tmp/f')


def entry(n):
    return {'file': n, 'sha256': hashlib.sha256(files[n]).hexdigest()}


latest = {'build': N, 'version': 'test', **entry(binary)}
if scenario != 'plain':
    latest.update(matter=entry(matter), web=entry(web))
if scenario == 'missing':
    del files[web], files[web + '.sig']
if scenario == 'badsig':
    files[web + '.sig'] = files[matter + '.sig']
files['latest.json'] = json.dumps(latest).encode()
for old in (1, 2):
    with open(f'{rt}/ambi-web_{old}.mjs', 'w') as f:
        f.write('old')


class Release(BaseHTTPRequestHandler):
    def do_GET(self):
        body = files.get(self.path.lstrip('/'))
        self.send_response(200 if body else 404)
        self.send_header('Content-Length', str(len(body or b'')))
        self.end_headers()
        self.wfile.write(body or b'')

    def log_message(self, *a):
        pass


srv = HTTPServer(('127.0.0.1', 8099), Release)
threading.Thread(target=srv.serve_forever, daemon=True).start()
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(1)


def ask(text):
    s.sendto(('AmbiVision' + text).encode(), ('127.0.0.1', 45457))
    try:
        return s.recv(65535).decode('latin1')
    except OSError:
        return ''


end = time.time() + 90
while 'AmbiVision' not in ask('Ping'):
    if time.time() > end:
        sys.exit('the firmware does not answer')
ask('4 UPDATE_URL={http://127.0.0.1:8099}\n')
ask('4 UPDATE_FIRMWARE\n')
state = ''
while time.time() < end:
    r = ask('5')
    if 'UPDATE_STATE=' in r:
        state = r.split('UPDATE_STATE=', 1)[1].split('}', 1)[0].strip(' {')
    if 'error' in state or os.path.exists(f'{rt}/{binary}'):
        break
    time.sleep(0.1)

have = sorted(f for f in os.listdir(rt) if f.endswith('.mjs') or f == binary or f.startswith('.incoming'))
old1, old2 = 'ambi-web_1.mjs', 'ambi-web_2.mjs'
want = sorted({'full': [binary, matter, web, old2], 'plain': [binary, old1, old2], 'missing': [binary, matter, old1, old2],
               'badsig': [old1, old2]}[scenario])
ok = have == want and (scenario != 'badsig' or 'signature refused' in state)
print(f'{"OK  " if ok else "FAIL"} {scenario}: {have} state={state!r}' + ('' if ok else f' expected {want}'))
sys.exit(0 if ok else 1)
