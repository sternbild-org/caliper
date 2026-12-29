// Checks that live views and blueprints use the same colormap names and bytes.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';

import { COLORMAPS } from '../protocol/messages.js';
import { colormapLut } from '../colors/colormap.js';
import { BLUEPRINT_COLORMAP_NAMES, isBlueprintColormapName, blueprintColormapLut } from '../colors/colormaps.gen.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(here, '..', '..', '..');
const shared = JSON.parse(fs.readFileSync(path.join(repoRoot, 'tools', 'colors', 'shared_colors.json'), 'utf8')) as {
  colormaps: { entries: { id: number; name: string; kind: string; rgba8?: string[] }[] };
};

test('live wire COLORMAPS, colormapLut, and blueprintColormapLut expose all 16 colormaps matching shared_colors.json', () => {
  const wantNames = shared.colormaps.entries.map((e) => e.name);
  assert.deepEqual([...BLUEPRINT_COLORMAP_NAMES], wantNames);
  assert.deepEqual([...COLORMAPS], wantNames);
  assert.equal(isBlueprintColormapName('cividis'), true);
  assert.equal(isBlueprintColormapName('berlin'), true);
  assert.equal(isBlueprintColormapName('jet'), false);

  for (const entry of shared.colormaps.entries) {
    const name = entry.name as (typeof BLUEPRINT_COLORMAP_NAMES)[number];
    const a = blueprintColormapLut(name);
    const c = colormapLut(name);
    assert.equal(a.length, 1024, entry.name);
    assert.deepEqual(c, a, `live ${entry.name}`);
    if (entry.kind === 'lut256' && entry.rgba8) {
      for (let i = 0; i < 256; i++) {
        const packed: number = Number.parseInt(entry.rgba8[i], 16) >>> 0;
        assert.equal(a[i * 4 + 0], packed & 0xff, `${entry.name}[${i}].r`);
        assert.equal(a[i * 4 + 1], (packed >>> 8) & 0xff, `${entry.name}[${i}].g`);
        assert.equal(a[i * 4 + 2], (packed >>> 16) & 0xff, `${entry.name}[${i}].b`);
        assert.equal(a[i * 4 + 3], 255, `${entry.name}[${i}].a`);
      }
    }
  }
});
