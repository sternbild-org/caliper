// Feed one heatmap through the real module. The caller owns the mount and its page.
import type { Page } from '@playwright/test';
import { KIND_IDS, PROTOCOL_MINOR } from '../../../sdk/js/protocol/messages.js';
import { LOADER_FILE } from '../../../sdk/js/wasm.js';

export async function mountHeatmap(page: Page, origin: string) {
  const handle = await page.evaluateHandle(async ({ loader, kind, minor }) => {
    const { mountCaliperViews } = await import(loader);
    const { encode, decode } = (window as unknown as { harness: typeof import('../../../sdk/js/protocol/codec.js') }).harness;
    const view = 'heatmap';
    const mount = await mountCaliperViews(document.getElementById('root'), {
      feed: 'frames', view, kind: 'heatmap',
      onFrame(bytes: Uint8Array, target: { feedFrame(data: Uint8Array): void }) {
        const msg = decode(bytes);
        if (msg.type === 'hello') {
          target.feedFrame(encode({ type: 'welcome', role: 'producer', capabilities: [], minor }));
          target.feedFrame(encode({ type: 'views', views: [{ id: 1, name: view, kind, sources: [] }] }));
        } else if (msg.type === 'subscribe') {
          target.feedFrame(encode({ type: 'snapshot', view, sub: msg.sub, kind, seq: 1, stamp_ns: 0,
            shape: [1, 1], data: new Float32Array([1]), data_view: {}, stats: [], axes: [],
            colormap: 0, flags: 0, vmin: 0, vmax: 1 }));
        }
      },
    }).catch((error: Error) => {
      if (error.name === 'CaliperViewsUnavailable') return null;
      throw error;
    });
    if (!mount) return null;
    return {
      stats: () => mount.stats as { updates?: number; error?: string; gfxBuffers?: number; gfxSpare?: number },
      removeView: () => mount.feedFrame(encode({ type: 'views', views: [] })),
      destroy: () => mount.destroy(),
    };
  }, { loader: new URL(LOADER_FILE, origin).href, kind: KIND_IDS.heatmap, minor: PROTOCOL_MINOR });
  if (!(await handle.evaluate((mount) => !!mount))) return null;
  return {
    stats: () => handle.evaluate((mount) => mount!.stats()),
    removeView: () => handle.evaluate((mount) => mount!.removeView()),
    destroy: () => handle.evaluate((mount) => mount!.destroy()),
  };
}
