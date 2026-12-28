import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';

const here = fileURLToPath(new URL('.', import.meta.url));
const element = fileURLToPath(new URL('element.ts', import.meta.url));

await build({
  absWorkingDir: here,
  entryPoints: ['index.ts'],
  bundle: true, format: 'esm', target: 'es2022',
  inject: ['./node-dom.mjs'],
  outfile: 'dist/index.js',
  // Only the package has its own asset folder. Its adapter delegates to the
  // same resolver that the app, notebook and documentation bundles use.
  plugins: [{
    name: 'package-views',
    setup(build) {
      build.onResolve({ filter: /^\.\/wasm\.js$/ }, ({ importer }) => {
        if (importer === element) return { path: fileURLToPath(new URL('package-wasm.ts', import.meta.url)) };
      });
    },
  }],
});
