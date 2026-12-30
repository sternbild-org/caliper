import { expect, test } from '@playwright/test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { decode, encode } from '../../sdk/js/protocol/codec.js';
import { PROTOCOL_MINOR_3_2 } from '../../sdk/js/protocol/messages.js';
import { state } from '../../sdk/js/tests/pages.js';
import { drawn, goldenFrames, serve } from '../support/browser/util.js';

test('The installed element draws a scene without an asset base', async ({ page }) => {
  const fixture = (name: string) => readFileSync(join(goldenFrames(), 'v3_2', name));
  const views = fixture('views_scene.bin');
  const mesh = decode(new Uint8Array(fixture('scene_update_mesh.bin')));
  if (mesh.type !== 'scene_update') throw new Error('Expected the mesh fixture');

  // ReplaySource replays snapshots and series. Supply the scene on the same frame
  // interface, with the subscription number that the real viewer requests.
  await page.exposeFunction('sceneUpdate', (bytes: number[]) => {
    const request = decode(new Uint8Array(bytes));
    if (request.type !== 'subscribe') return null;
    return [...encode({ ...mesh, sub: request.sub }, PROTOCOL_MINOR_3_2)];
  });

  // The checker starts Playwright in the empty consumer project. Only that folder is served.
  const server = await serve(process.cwd());
  const drawScene = async () => {
    await page.goto(server.origin + '/index.html');
    await page.addScriptTag({ type: 'module', content: `
      import { CaliperView, ReplaySource } from '@caliper/view';
      class Scene extends ReplaySource {
        attachFramePeer(send) {
          const peer = super.attachFramePeer(send);
          return {
            detach: peer.detach,
            async receive(frame) {
              peer.receive(frame);
              const update = await sceneUpdate([...frame]);
              if (update) send(new Uint8Array(update));
            },
          };
        }
      }
      const view = new CaliperView();
      view.setAttribute('view', '${mesh.view}');
      view.source = new Scene('', { bytes: Uint8Array.fromBase64('${views.toString('base64')}') });
      view.addEventListener('caliper-wasm-ready', () => view.dataset.ready = 'yes');
      document.body.append(view);
    ` });
    await page.locator('[data-ready]').waitFor();
    await drawn(page);
    await expect(page.locator('.wasm canvas')).toBeVisible();
    const scene = await state(page, mesh.view);
    expect(scene).toMatchObject({
      kind: 'scene', renderer: 'wasm', wasmReady: true,
      wasmStats: { updates: 1, applyErrors: 0, gfxErrors: '' },
    });
    console.log('SwiftShader drew', mesh.view, 'with', scene.updates, 'mesh update.');
  };
  try {
    // A failed module import can report only an HTTP error. Keep all failure
    // signals active through the draw, even after the element reports ready.
    const error = await Promise.race([
      page.waitForEvent('pageerror'),
      page.waitForEvent('response', r => !r.ok()).then(r => new Error(`HTTP ${r.status()} for ${r.url()}`)),
      page.waitForEvent('requestfailed').then(r => new Error(`${r.failure()?.errorText} for ${r.url()}`)),
      page.waitForEvent('console', m => m.type() === 'error').then(m => new Error(m.text())),
      page.getByText(/A scene needs WebGPU/).or(page.locator('.msg.error')).innerText().then(text => new Error(text)),
      drawScene(),
    ]);
    if (error) throw error;
  } finally {
    server.close();
  }
});
