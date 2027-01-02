// Read the first complete draw from the live panel or the session page.
import type { Page } from '@playwright/test';
import { LOADER_FILE } from '../../../sdk/js/wasm.js';

type UiPieceInput = { panel: string } & (
  { feed: 'ui'; piece: Record<string, unknown> } |
  { feed: 'session'; instrument: string; snapshot: Record<string, unknown> }
);

export async function drawUiPiece(page: Page, origin: string, input: UiPieceInput) {
  const { frame } = await readUiFrame(page, origin, input);
  return { frameBudgetMs: frame.frameBudgetMs as number };
}

export async function readUiFrame(page: Page, origin: string, input: UiPieceInput) {
  await page.goto(origin);
  const mounted = await page.evaluateHandle(async ({ loader, input }) => {
    const { mountCaliperViews } = await import(loader);
    const mount = await mountCaliperViews(document.getElementById('root'), {
      feed: input.feed,
      ...(input.feed === 'ui' ? { kind: 'ui', view: input.panel } : { instrument: input.instrument }),
      height: window.innerHeight, header: false,
    });
    await mount.ready;
    const accepted = input.feed === 'ui' ? mount.feedUiPiece(input.piece) :
      mount.applySnapshot(JSON.stringify(input.snapshot));
    if (!accepted) {
      mount.destroy();
      throw new Error('The module refused the UI fixture');
    }
    return {
      read() {
        const stats = mount.stats;
        if (stats.error) throw new Error(stats.error);
        const session = input.feed === 'session' ? mount.pageStats() : null;
        const frame = input.feed === 'ui' ? stats.ui && JSON.parse(stats.ui) : session?.uiPieces?.[input.panel];
        if (frame?.errorCard) throw new Error(frame.message);
        if (frame?.state === 'ready' && frame.frames > 0 && !frame.partialFrame) {
          return { frame, unit: session ? session.unit : 1 };
        }
      },
      destroy() { mount.destroy(); },
    };
  }, { loader: new URL(LOADER_FILE, origin).href, input });
  try {
    const frame = await page.waitForFunction((mount) => mount.read(), mounted);
    try {
      // waitForFunction resolves only when read returns a complete frame.
      return (await frame.jsonValue())!;
    } finally {
      await frame.dispose();
    }
  } finally {
    await mounted.evaluate((mount) => mount.destroy());
    await mounted.dispose();
  }
}
