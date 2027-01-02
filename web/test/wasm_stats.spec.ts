// A heatmap owns its graphics buffers until the last draw completes.
import { WASM } from '../../tests/support/browser/producer.js';
import { expect, serve, test } from '../../tests/support/browser/util.js';
import { readUiFrame } from '../../tests/support/browser/ui_piece.js';
import { blueprintPanel, panelData, snapshot, type Json } from './blueprint-mock.js';
import { attachUiPiece } from './ui-snapshot.js';
import { mountHeatmap } from '../../tests/support/browser/wasm_stats.js';

test('the module reports live heatmap buffers and spares under separate names', async ({ page }, info) => {
  test.skip(info.project.name === 'canvas2d', 'the WebAssembly views need a WebGPU adapter');
  const site = await serve(WASM);
  try {
    await page.goto(site.origin);
    const mount = await mountHeatmap(page, site.origin);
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

test('the session reports the standalone widget size in CSS pixels', async ({ page }, info) => {
  test.skip(info.project.name === 'canvas2d', 'the WebAssembly views need a WebGPU adapter');
  const panel = 'input';
  const instrument = 'buttons';
  const source = 'return { draw = function(_ctx: UiContext): () ui.button("Apply", 160, 36) end }';
  const blueprint: Json = { caliper_blueprint: 4, instrument: { title: 'Buttons' }, layout: panel,
    panel: [blueprintPanel(panel, 'ui', 'Input')] };
  attachUiPiece(blueprint, panel, source);
  const program = blueprint.program[0];
  const site = await serve(WASM);
  try {
    const { frame: standalone } = await readUiFrame(page, site.origin, {
      feed: 'ui', panel, piece: { id: program.id, panel_id: panel, piece: program.piece, source },
    });
    const { frame: session, unit } = await readUiFrame(page, site.origin, {
      feed: 'session', panel, instrument,
      snapshot: snapshot(instrument, blueprint, { frame: { panels: [panelData(panel, 'ui')] } }),
    });
    expect(standalone.widgets).toHaveLength(1);
    expect(session.widgets).toHaveLength(1);
    const [widget] = standalone.widgets;
    expect(widget).toMatchObject({ kind: 'button', label: 'Apply' });
    expect(session.widgets[0]).toMatchObject({ kind: widget.kind, label: widget.label });
    for (const axis of [2, 3]) {
      expect(session.widgets[0].rect[axis]).toBeCloseTo(widget.rect[axis] * unit);
    }
    for (const key of ['state', 'code', 'errorCard', 'partialFrame', 'widgetsDrawn', 'commandsQueued',
      'sourcesBound', 'sourcesReady', 'heldMark', 'keptLastGoodFrame']) {
      expect(standalone).toHaveProperty(key);
      expect(session).toHaveProperty(key, standalone[key]);
    }
    expect(session).toHaveProperty('guardUsage');
    expect(standalone).toHaveProperty('canEvaluate');
  } finally {
    site.close();
  }
});
