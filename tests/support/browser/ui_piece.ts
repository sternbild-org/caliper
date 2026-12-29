// Mount pieces with a supplied clock and wait for their complete frame reports.
import type { Page } from '@playwright/test';
import { LOADER_FILE } from '../../../sdk/js/wasm.js';

export interface UiPieceFrame {
  state: string;
  code: string;
  frames: number;
  frameMs: number;
  slowFrame: boolean;
  errorCard: boolean;
  widgetsDrawn: number;
  canvasPrimitivesDrawn: number;
  partialFrame: boolean;
}

type UiPieceInput = { panel: string } & (
  { feed: 'ui'; piece: Record<string, unknown> } |
  { feed: 'session'; instrument: string; snapshot: Record<string, unknown> }
);

/** Advance only the supplied clock at each read, independent of the computer's speed. */
export async function installUiClock(page: Page, stepMs: number): Promise<void> {
  await page.addInitScript((step) => {
    let now = 0;
    Object.defineProperty(performance, 'now', { configurable: true, value: () => now += step });
  }, stepMs);
}

/** Run the real module until it publishes a complete UI frame or an error. */
export async function drawUiPiece(page: Page, origin: string, input: UiPieceInput): Promise<UiPieceFrame> {
  await page.goto(origin);
  const mounted = await page.evaluateHandle(async ({ loader, input }) => {
    const { mountCaliperViews } = await import(loader);
    const mount = await mountCaliperViews(document.getElementById('root'), {
      feed: input.feed,
      ...(input.feed === 'ui' ? { kind: 'ui', view: input.panel } : { instrument: input.instrument }),
      height: 320, header: false,
    });
    await mount.ready;
    const accepted = input.feed === 'ui' ? mount.feedUiPiece(input.piece) :
      mount.applySnapshot(JSON.stringify(input.snapshot));
    if (!accepted) {
      mount.destroy();
      throw new Error('The module refused the UI fixture');
    }
    return {
      read(): UiPieceFrame | null {
        const stats = mount.stats;
        if (stats.error) throw new Error(stats.error);
        const frame: UiPieceFrame | undefined = input.feed === 'ui' ?
          (stats.ui ? JSON.parse(stats.ui) : undefined) : mount.pageStats()?.uiPieces?.[input.panel];
        return frame && (frame.errorCard || (frame.frames > 0 && frame.state === 'ready')) ? frame : null;
      },
      destroy() { mount.destroy(); },
    };
  }, { loader: new URL(LOADER_FILE, origin).href, input });
  try {
    const frame = await page.waitForFunction((mount) => mount.read(), mounted, { polling: 'raf' });
    try {
      const value = await frame.jsonValue();
      if (!value) throw new Error('The complete frame has no report');
      return value;
    } finally {
      await frame.dispose();
    }
  } finally {
    await mounted.evaluate((mount) => mount.destroy());
    await mounted.dispose();
  }
}
