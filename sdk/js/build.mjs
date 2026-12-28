// Caliper JS owns the element, notebook and replay bundles. The browser
// pages consume the same files as the Python package and documentation.
import * as esbuild from 'esbuild';
import { readFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const dist = path.join(here, '../../build/js/dist');
const { name } = JSON.parse(readFileSync(path.join(here, 'package.json'), 'utf8'));
const banner = { js: `/* ${name}, Apache License 2.0 */` };
await esbuild.build({
  absWorkingDir: here,
  entryPoints: {
    'caliper-view': 'index.ts',
    'caliper-widget': 'widget.ts',
    'caliper-controls-widget': 'controls-widget.ts',
    'caliper-replay': 'docs-embed.ts',
  },
  outdir: dist,
  bundle: true, format: 'esm', target: 'es2022', minify: true, legalComments: 'none', logLevel: 'warning', banner,
});
