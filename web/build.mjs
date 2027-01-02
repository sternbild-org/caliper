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
import { appOutDir, browserOptions, sdk } from '../tools/package/browser.mjs';
import web from './package.json' with { type: 'json' };

const here = path.dirname(fileURLToPath(import.meta.url));
const at = (...p) => path.join(here, ...p);
const { outDir, pages, replay } = web.browserBuild;
const dist = at(outDir);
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

const outputs = [];
if (!Object.hasOwn(sdk.appEntryPoints, replay)) {
  throw new Error('web/package.json replay must name a bundle in sdk/js/package.json appEntryPoints');
}
for (const stem of Object.keys(sdk.appEntryPoints)) {
  const file = stem + '.js';
  const full = path.join(stem === replay ? docsEmbed : dist, file);
  fs.copyFileSync(path.join(appOutDir, file), full);
  outputs.push(full);
}
const font = (family, file) => {
  const b64 = fs.readFileSync(at('fonts', file)).toString('base64');
  return `  @font-face { font-family: "${family}"; src: url("data:font/woff;base64,${b64}") format("woff"); font-display: swap; }`;
};
const fonts = [
  '  /* IBM Plex Sans Condensed and Source Code Pro: SIL Open Font License 1.1. */',
  font('Plex Condensed', 'IBMPlexSansCondensed-Regular.woff'),
  font('Source Code Pro', 'SourceCodePro-Regular.woff'),
].join('\n');

for (const { entry, file, external } of Object.values(pages)) {
  const page = await esbuild.build(browserOptions({ entryPoints: [at(entry)], write: false, external }));
  const script = page.outputFiles[0].text.replace(/<\/(script)/gi, '<\\/$1').trim();
  const template = at(path.dirname(entry), 'index.html');
  let html = fs.readFileSync(template, 'utf8');
  // Each page embeds its fonts and its module exactly once.
  for (const [token, value] of Object.entries({ '/*@FONTS@*/': fonts, '/*@SCRIPT@*/': script })) {
    const parts = html.split(token);
    if (parts.length !== 2) throw new Error(`${template}: expected one ${token} from web/build.mjs`);
    html = parts.join(value);
  }
  const full = path.join(dist, file);
  fs.writeFileSync(full, html);
  outputs.push(full);
}

const sizes = outputs.map(full => {
  const label = path.relative(path.dirname(full) === dist ? dist : here, full);
  const buf = fs.readFileSync(full);
  return `${label.padEnd(30)} ${String(buf.length).padStart(8)} bytes  ${String(zlib.gzipSync(buf, { level: 9 }).length).padStart(7)} gzipped`;
});
console.log(sizes.join('\n'));
