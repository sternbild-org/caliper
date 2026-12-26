// Assemble the Caliper Web pages with the prebuilt Caliper JS bundles.
// The Python package ships these files. The app embeds blueprint.html.
// The fonts are WOFF 1.0 wrappers of the unmodified IBM Plex Sans Condensed
// and Source Code Pro files of site/assets/fonts (SIL OFL 1.1; the licences
// are in fonts/ beside them). Sternbild Display is not distributed with the
// repository, so the page sets the name "Caliper" in the text face.

import * as esbuild from 'esbuild';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import zlib from 'node:zlib';
import { execFileSync } from 'node:child_process';

const here = path.dirname(fileURLToPath(import.meta.url));
const at = (...p) => path.join(here, ...p);
const js = (...p) => at('..', 'build', 'js', 'dist', ...p);
const dist = at('dist');
fs.mkdirSync(dist, { recursive: true });
const docsEmbed = at('docs-embed');
fs.mkdirSync(docsEmbed, { recursive: true });

// Read the local Sternbild design token JSON when a checkout or cache at the
// pinned commit is present, so the build verifies shared_colors.json against
// the exact release pinned in cmake/SternbildTokens.cmake.
function localDesignTokens(commit) {
  const sources = [process.env.STERNBILD_TOKENS_SOURCE,
    at('..', 'cmake-build-release', '_deps', 'sternbild_tokens-src'),
    at('wasm', 'build', '_deps', 'sternbild_tokens-src')].filter(Boolean);
  for (const source of sources) {
    if (!fs.existsSync(source)) continue;
    try {
      return JSON.parse(execFileSync('git', ['-C', source, 'show', `${commit}:design/tokens.json`],
        { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] }));
    } catch { /* This checkout does not contain the pinned revision. */ }
  }
  const cache = at('..', 'node_modules', '.cache', 'sternbild-tokens', `${commit}.json`);
  if (fs.existsSync(cache)) return JSON.parse(fs.readFileSync(cache, 'utf8'));
  return null;
}

// Compare the source colors with the pinned design when available.
// Only tools/colors/shared_colors.py writes the generated TypeScript palette.
function checkDesignTokens() {
  const shared = JSON.parse(fs.readFileSync(at('..', 'tools', 'colors', 'shared_colors.json'), 'utf8'));
  const pin = fs.readFileSync(at('..', 'cmake', 'SternbildTokens.cmake'), 'utf8');
  const tag = /set\(STERNBILD_TOKENS_TAG ([^\s)]+)\)/.exec(pin)?.[1];
  const commit = /set\(STERNBILD_TOKENS_COMMIT ([0-9a-f]{40})\)/.exec(pin)?.[1];
  if (!tag || !commit) throw new Error('palette: design token pin is incomplete');
  if (shared.sternbild_tokens.tag !== tag || shared.sternbild_tokens.commit !== commit) {
    throw new Error('palette: tools/colors/shared_colors.json sternbild_tokens pin differs from cmake/SternbildTokens.cmake');
  }
  const design = localDesignTokens(commit);
  if (design) {
    const color = (name, active = new Set()) => {
      if (active.has(name)) throw new Error(`palette: cyclic design token ${name}`);
      active.add(name);
      const token = name.split('.').reduce((node, key) => node?.[key], design);
      const value = token?.$value;
      if (typeof value === 'string' && /^\{[^}]+\}$/.test(value)) return color(value.slice(1, -1), active);
      const hex = value?.hex;
      if (!/^#[0-9a-f]{6}$/i.test(hex ?? '')) throw new Error(`palette: invalid color token ${name}`);
      return [1, 3, 5].map((offset) => parseInt(hex.slice(offset, offset + 2), 16));
    };
    for (const t of shared.theme.tokens) {
      const want = color(`${t.group}.${t.token.replaceAll('_', '-')}`);
      if (want.join(',') !== t.rgb.join(',')) {
        throw new Error(`palette: shared_colors.json token ${t.name} is [${t.rgb}], Sternbild has [${want}]`);
      }
    }
  }
}
checkDesignTokens();

for (const file of ['caliper-view.js', 'caliper-widget.js', 'caliper-controls-widget.js']) {
  fs.copyFileSync(js(file), path.join(dist, file));
}
fs.copyFileSync(js('caliper-replay.js'), path.join(docsEmbed, 'caliper-replay.js'));

const common = { bundle: true, format: 'esm', target: 'es2022', minify: true, legalComments: 'none', logLevel: 'warning' };

const page = await esbuild.build({
  ...common, entryPoints: [at('src/page/main.ts')], write: false, external: ['./caliper-view.js'],
});
const script = page.outputFiles[0].text.replace(/<\/(script)/gi, '<\\/$1').trim();
const font = (family, file) => {
  const b64 = fs.readFileSync(at('fonts', file)).toString('base64');
  return `  @font-face { font-family: "${family}"; src: url("data:font/woff;base64,${b64}") format("woff"); font-display: swap; }`;
};
const fonts = [
  '  /* IBM Plex Sans Condensed and Source Code Pro: SIL Open Font License 1.1. */',
  font('Plex Condensed', 'IBMPlexSansCondensed-Regular.woff'),
  font('Source Code Pro', 'SourceCodePro-Regular.woff'),
].join('\n');
const template = fs.readFileSync(at('src/page/index.html'), 'utf8');
const html = template.replace('/*@FONTS@*/', () => fonts).replace('/*@SCRIPT@*/', () => script);
fs.writeFileSync(path.join(dist, 'index.html'), html);

// The blueprint page needs no element module: everything it runs is in the page.
const blueprintPage = await esbuild.build({ ...common, entryPoints: [at('src/blueprint/main.ts')], write: false });
const blueprintScript = blueprintPage.outputFiles[0].text.replace(/<\/(script)/gi, '<\\/$1').trim();
const blueprintTemplate = fs.readFileSync(at('src/blueprint/index.html'), 'utf8');
fs.writeFileSync(path.join(dist, 'blueprint.html'),
  blueprintTemplate.replace('/*@FONTS@*/', () => fonts).replace('/*@SCRIPT@*/', () => blueprintScript));

if (process.argv.includes('--test')) {
  await esbuild.build({
    bundle: true, format: 'esm', target: 'es2022', logLevel: 'warning', sourcemap: 'inline',
    entryPoints: [at('test/harness.ts')], outfile: at('test-dist/harness.js'),
  });
}

const sizes = [
  ...['caliper-view.js', 'caliper-widget.js', 'caliper-controls-widget.js', 'index.html', 'blueprint.html'].map((f) => [f, path.join(dist, f)]),
  ['docs-embed/caliper-replay.js', path.join(docsEmbed, 'caliper-replay.js')],
].map(([label, full]) => {
  const buf = fs.readFileSync(full);
  return `${label.padEnd(30)} ${String(buf.length).padStart(8)} bytes  ${String(zlib.gzipSync(buf, { level: 9 }).length).padStart(7)} gzipped`;
});
console.log(sizes.join('\n'));
