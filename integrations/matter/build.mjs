// One-file bundle of the bridge for the box (runtime/ambi-matter_<build>.mjs, run by Debian's Node 20).
// The SQLite storage drivers of matter.js (bun:sqlite, node:sqlite: Node 22+) are replaced by stubs: the bridge
// uses the default file storage, and a static import of a missing module would stop Node 20 at start-up.
import { build } from 'esbuild';

const stub = {
  name: 'stub-sqlite',
  setup(b) {
    b.onResolve({ filter: /^(bun|node):sqlite$/ }, (a) => ({ path: a.path, namespace: 'stub' }));
    b.onLoad({ filter: /.*/, namespace: 'stub' }, () => ({
      contents: 'const no = () => { throw new Error("SQLite storage is not available in this build"); };'
        + ' export const Database = no, DatabaseSync = no, constants = {};',
      loader: 'js',
    }));
  },
};

await build({
  entryPoints: ['bridge.js'],
  bundle: true,
  platform: 'node',
  format: 'esm',
  target: 'node20',
  legalComments: 'eof',
  outfile: process.argv[2] || 'dist/ambi-matter.mjs',
  banner: { js: "import { createRequire as __cr } from 'node:module'; const require = __cr(import.meta.url);" },
  plugins: [stub],
  logLevel: 'warning',
});
