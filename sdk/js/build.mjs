// Build the app bundles and the private Caliper JS package from the same sources.
import * as esbuild from 'esbuild';
import { execFileSync } from 'node:child_process';
import { readFileSync, rmSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const common = { absWorkingDir: here, bundle: true, format: 'esm', target: 'es2022' };
const dist = path.join(here, '../../build/js/dist');
const { name, exports: entries } = JSON.parse(readFileSync(path.join(here, 'package.json'), 'utf8'));
const banner = { js: `/* ${name}, Apache License 2.0 */` };
await esbuild.build({
  ...common,
  entryPoints: {
    'caliper-view': 'index.ts',
    'caliper-widget': 'widget.ts',
    'caliper-controls-widget': 'controls-widget.ts',
    'caliper-replay': 'docs-embed.ts',
  },
  outdir: dist,
  minify: true, legalComments: 'none', logLevel: 'warning', banner,
});

// The type check also writes to dist/, and the archive takes each module and declaration there.
rmSync(path.join(here, 'dist'), { recursive: true, force: true });

// Resolve the workspace compiler even when Node runs this script outside npm.
const typescript = new URL(import.meta.resolve('typescript/package.json'));
const { bin } = JSON.parse(readFileSync(typescript, 'utf8'));
const tsc = fileURLToPath(new URL(bin.tsc, typescript));
execFileSync(process.execPath, [tsc, '-p', 'tsconfig.package.json'], { cwd: here, stdio: 'inherit' });

const element = path.join(here, 'element.ts');
await esbuild.build({
  ...common,
  entryPoints: ['entry/index.ts'],
  inject: ['./node-dom.mjs'],
  outfile: 'dist/index.js',
  // Only the package has its own asset folder. Its adapter delegates to the
  // same resolver that the app, notebook and documentation bundles use.
  plugins: [{
    name: 'package-views',
    setup(build) {
      build.onResolve({ filter: /^\.\/wasm\.js$/ }, ({ importer }) => {
        if (importer === element) return { path: path.join(here, 'package-wasm.ts') };
      });
    },
  }],
});

// The other entry points need neither the DOM bindings nor the asset adapter.
await esbuild.build({
  ...common,
  entryPoints: Object.keys(entries).filter(key => key !== '.').map(key => `entry/${key.slice(2)}.ts`),
  outdir: 'dist',
});
