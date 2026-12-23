// Builds the standalone demo (no server, no device) into dist-demo/:
//   npm run build:demo     then open dist-demo/index.html through a small static server
// The demo = the UI of public/ + demo/shim.template.js (fake server + fake device + simulated camera).
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const OUT = path.join(ROOT, 'dist-demo');
fs.rmSync(OUT, { recursive: true, force: true });
fs.mkdirSync(OUT, { recursive: true });

for (const f of ['app.js', 'protocol.js', 'i18n.js', 'lens.js', 'qr.js', 'style.css', 'icon.svg', 'mire.html']) {
  fs.copyFileSync(path.join(ROOT, 'public', f), path.join(OUT, f));
}

// core of the fake device: from "const NAME" up to the socket creation
const mock = fs.readFileSync(path.join(ROOT, 'tools/mock-device.js'), 'utf8');
const core = mock.slice(mock.indexOf('const NAME'), mock.indexOf('const udp =')).replace('process.env.MOCK_NAME || ', '')
  .replace(/process\.env\.\w+/g, 'undefined'); // no environment in a browser
const shim = fs.readFileSync(path.join(ROOT, 'demo/shim.template.js'), 'utf8').replace('/*@@MOCK_CORE@@*/', core);
fs.writeFileSync(path.join(OUT, 'shim.js'), shim);

let html = fs.readFileSync(path.join(ROOT, 'public/index.html'), 'utf8')
  .replaceAll('href="/', 'href="').replaceAll('src="/', 'src="')
  .replace('<link rel="manifest" href="manifest.webmanifest">\n', '')
  .replace('<script type="module" src="app.js"></script>', '<script type="module" src="shim.js"></script>\n  <script type="module" src="app.js"></script>');
fs.writeFileSync(path.join(OUT, 'index.html'), html);
console.log(`Demo built in ${path.relative(process.cwd(), OUT) || OUT}`);
