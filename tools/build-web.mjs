// One-file bundle of the remote for the box (runtime/ambi-web_<build>.mjs, run by Debian's Node 20): server/ and
// the files of public/. Usage: sh tools/build-web.sh <output file>. esbuild comes from integrations/matter.
import { createRequire } from 'node:module';
import { readdirSync, readFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const { build } = createRequire(path.join(ROOT, 'integrations/matter/package.json'))('esbuild');
const PUBLIC = path.join(ROOT, 'public');

const assets = {
  name: 'assets',
  setup(b) {
    b.onResolve({ filter: /^ambi:assets$/ }, () => ({ path: 'assets', namespace: 'ambi' }));
    b.onLoad({ filter: /.*/, namespace: 'ambi' }, () => {
      const files = readdirSync(PUBLIC, { recursive: true, withFileTypes: true }).filter((e) => e.isFile() && !e.name.startsWith('.'))
        .map((e) => path.join(e.parentPath ?? e.path, e.name)).sort();
      const all = Object.fromEntries(files.map((f) => [path.relative(PUBLIC, f).split(path.sep).join('/'), readFileSync(f).toString('base64')]));
      return { contents: `const a = ${JSON.stringify(all)}; for (const k in a) a[k] = Buffer.from(a[k], 'base64'); globalThis.AMBI_ASSETS = a;` };
    });
  },
};

await build({
  // the assets first: server/index.js reads them when it loads
  stdin: { contents: "import 'ambi:assets'; import './server/index.js';", resolveDir: ROOT },
  bundle: true,
  platform: 'node',
  format: 'esm',
  target: 'node20',
  outfile: path.resolve(process.argv[2]),
  plugins: [assets],
  logLevel: 'warning',
});
