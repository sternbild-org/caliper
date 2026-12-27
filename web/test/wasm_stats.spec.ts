// A heatmap owns its graphics buffers until the last draw completes.
import { expect, serve, test } from '../../tests/support/browser/util.js';
import { mountHeatmap } from '../../tests/support/browser/wasm_stats.js';
import { WASM } from './session-page.js';

test('the module reports live heatmap buffers and spares under separate names', async ({ harness }, info) => {
  const site = await serve(WASM);
  try {
    const mount = await mountHeatmap(harness, site.origin);
    if (!mount) {
      // The loader cannot start the module when the browser has no WebGPU API.
      expect(info.project.name).toBe('canvas2d');
      return;
    }
    try {
      // The module publishes an error if the browser has the API but no adapter.
      await expect.poll(async () => {
        const { updates, error } = await mount.stats();
        return Boolean(updates || error);
      }).toBe(true);
      const live = await mount.stats();
      if (info.project.name === 'canvas2d') {
        expect(live).toMatchObject({ gfxReady: 0, gfxBuffers: 0, gfxSpare: 0 });
      } else {
        // The source, lookup table and thresholds belong to this heatmap alone.
        expect(live).toMatchObject({ updates: 1, gfxBuffers: 3, gfxSpare: 0 });
        await mount.removeView();
        await expect.poll(mount.stats).toMatchObject({ gfxBuffers: 0, gfxSpare: live.gfxBuffers });
      }
      expect(Object.keys(live)).not.toContain('allocations');
    } finally {
      await mount.destroy();
    }
  } finally {
    site.close();
  }
});
