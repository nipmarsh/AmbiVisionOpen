// Builds mobile/www/ (the web content of the Android / iOS app) from the web remote:
// public/ + bridge.js (network client in the app instead of the Node server) + Capacitor's runtime.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const www = path.join(here, 'www');
fs.rmSync(www, { recursive: true, force: true });
fs.cpSync(path.join(here, '..', 'public'), www, { recursive: true });
fs.copyFileSync(path.join(here, 'bridge.js'), path.join(www, 'bridge.js'));
fs.copyFileSync(path.join(here, 'node_modules', '@capacitor', 'core', 'dist', 'index.js'), path.join(www, 'capacitor-core.js'));
const index = path.join(www, 'index.html');
const html = fs.readFileSync(index, 'utf8');
const tag = html.match(/<script[^>]*src="\/?app\.js"[^>]*><\/script>/);
if (!tag) throw new Error('app.js script tag not found in index.html');
fs.writeFileSync(index, html.replace(tag[0], `<script type="module" src="bridge.js"></script>\n  ${tag[0]}`));
// No service worker inside the app (the files are local)
fs.rmSync(path.join(www, 'sw.js'), { force: true });
console.log('www/ ready');
