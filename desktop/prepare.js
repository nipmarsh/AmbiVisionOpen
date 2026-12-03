// Copies the web remote (public/) and the bridge server (server/) into desktop/app/, so the packaged app
// carries the exact same code as the repository. Run by "npm start" and "npm run dist".
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const repo = path.resolve(here, '..');
const app = path.join(here, 'app');
fs.rmSync(app, { recursive: true, force: true });
for (const dir of ['public', 'server']) fs.cpSync(path.join(repo, dir), path.join(app, dir), { recursive: true });
fs.copyFileSync(path.join(repo, 'LICENSE'), path.join(app, 'LICENSE'));
console.log('app/ ready (public + server)');
