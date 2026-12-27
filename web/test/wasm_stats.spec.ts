// A heatmap owns its graphics buffers until the last draw completes.
import { expect, serve, test } from '../../tests/support/browser/util.js';
import { mountHeatmap } from '../../tests/support/browser/wasm_stats.js';
import { WASM } from './session-page.js';

test('the module reports live heatmap buffers and spares under separate names', async ({ harness }, info) => {
  test.skip(info.project.name === 'canvas2d', 'the WebAssembly views need a WebGPU adapter');
  const site = await serve(WASM);
  try {
    const mount = await mountHeatmap(harness, site.origin);
    try {
      // A device error ends the wait and fails the buffer check.
      await expect.poll(async () => {
        const { updates, error } = await mount.stats();
        return Boolean(updates || error);
      }).toBe(true);
      const live = await mount.stats();
      // The source, lookup table and thresholds belong to this heatmap alone.
      expect(live).toMatchObject({ updates: 1, gfxBuffers: 3, gfxSpare: 0 });
      expect(Object.keys(live)).not.toContain('allocations');
      await mount.removeView();
      await expect.poll(mount.stats).toMatchObject({ gfxBuffers: 0, gfxSpare: live.gfxBuffers });
    } finally {
      await mount.destroy();
    }
  } finally {
    site.close();
  }
});
