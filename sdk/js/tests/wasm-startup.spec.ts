// Checks the Canvas 2D fallback when WebGPU fails to start.
import { expect, test } from '@playwright/test';
import { LOADER_FILE } from '../wasm.js';
import { second } from './pages.js';
import { startProducer } from './producer.js';

test('Canvas 2D After WebGPU Startup Fails', async ({ browser }) => {
  const producer = await startProducer();
  try {
    const client = await second(browser, producer.url, ['loss']);
    try {
      const { page } = client;
      const loss = '[view="loss"]';
      const view = page.locator(loss);
      await page.route(`**/${LOADER_FILE}`, route => route.fulfill({
        contentType: 'text/javascript',
        headers: { 'Access-Control-Allow-Origin': '*' },
        body: `
          export function mountCaliperViews(container) {
            const ready = new Promise((_, reject) => {
              window.addEventListener('fail-device', () => reject(new Error('Device startup failed')), { once: true });
            });
            return { ready, destroy() { container.dataset.destroyed = 'yes'; } };
          }
        `,
      }));
      await page.addScriptTag({ content: `document.querySelector('${loss}').setAttribute('renderer', 'wasm')` });
      await expect(view).toHaveJSProperty('renderer', 'wasm');
      await expect(view.locator('.dot')).toHaveAttribute('data-state', 'waiting');

      const outcome = Promise.race([
        page.waitForEvent('pageerror').then(error => error.message),
        view.locator('.wasm[data-destroyed]').waitFor({ state: 'attached' }).then(() => 'destroyed'),
      ]);
      await page.addScriptTag({ content: "window.dispatchEvent(new Event('fail-device'))" });
      await expect(outcome).resolves.toBe('destroyed');
      await expect(view.locator('.wasm.is-pending')).toHaveCount(0);
      await expect(view).toHaveJSProperty('renderer', 'canvas2d');
      await expect(view.locator('.dot')).toHaveAttribute('data-state', 'connected');
    } finally {
      await client.close();
    }
  } finally {
    producer.stop();
  }
});
