// Checks parameter replies after consecutive edits and a disconnect.
import { expect, test } from '@playwright/test';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
import { FIXED } from '../names.gen.js';
import { panel, second } from './pages.js';
import { startProducer } from './producer.js';

for (const disconnect of [false, true]) {
  test(`Parameter Replies After ${disconnect ? 'Disconnect' : 'Consecutive Edits'}`, async ({ browser }) => {
    const bundle = await build({
      entryPoints: [fileURLToPath(new URL('../index.ts', import.meta.url))],
      bundle: true, format: 'iife', globalName: 'Caliper', write: false,
    });
    const producer = await startProducer(['--controls']);
    try {
      const client = await second(browser, producer.url, []);
      try {
        const { page } = client;
        await page.addScriptTag({ content: bundle.outputFiles[0].text });
        await page.addScriptTag({ content: `
          const controls = document.querySelector('${FIXED.element_controls}');
          controls.source = Caliper.connect(controls.getAttribute('src'));
        ` });
        await expect(panel(page).locator('input[type="number"][data-param="lr"]')).toBeVisible();
        let report!: (results: unknown[]) => void;
        const completed = new Promise<unknown[]>((resolve, reject) => {
          report = resolve;
          page.once('pageerror', reject);
        });
        await page.exposeFunction('reportEdits', report);
        await page.addScriptTag({ type: 'module', content: `
          // All three calls see one instant. Only the first can send immediately.
          const now = performance.now();
          performance.now = () => now;
          const results = [];
          const calls = [0.01, 0.02, 0.03].map((value, index) =>
            controls.setParam('lr', value).then(reply => {
              results[index] = reply?.error?.code ?? reply?.value;
            }));
          delete performance.now;
          if (${disconnect}) controls.source.close();
          // The sent call settles on close. The last call gets the combined reply.
          await calls[0];
          if (!${disconnect}) await calls.at(-1);
          await window.reportEdits(results);
        ` });
        const expected = disconnect ? ['not_attached', 'not_attached', 'not_attached'] : [0.01, 0.03, 0.03];
        await expect(completed).resolves.toEqual(expected);
      } finally {
        await client.close();
      }
    } finally {
      producer.stop();
    }
  });
}
