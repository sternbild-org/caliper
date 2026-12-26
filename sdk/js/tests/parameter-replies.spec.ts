import { expect, test } from '@playwright/test';
import { panel, second } from './pages.js';
import { startProducer } from './producer.js';

for (const disconnect of [false, true]) {
  test(`Parameter Replies After ${disconnect ? 'Disconnect' : 'Consecutive Edits'}`, async ({ browser }) => {
    const producer = await startProducer(['--controls']);
    try {
      const client = await second(browser, producer.url, []);
      try {
        const { page } = client;
        await expect(panel(page).locator('input[type="number"][data-param="lr"]')).toBeVisible();
        let report!: (results: unknown[]) => void;
        const completed = new Promise<unknown[]>((resolve, reject) => {
          report = resolve;
          page.once('pageerror', reject);
        });
        await page.exposeFunction('reportEdits', report);
        const module = new URL('/caliper-view.js', producer.url);
        await page.addScriptTag({ type: 'module', content: `
          import { connect } from ${JSON.stringify(module.href)};
          const controls = document.querySelector('caliper-controls');
          const source = connect(controls.getAttribute('src'));
          // All three calls see one instant. Only the first can send immediately.
          const now = performance.now();
          performance.now = () => now;
          const results = [];
          const calls = [0.01, 0.02, 0.03].map((value, index) =>
            controls.setParam('lr', value).then(reply => {
              results[index] = reply?.error?.code ?? reply?.value;
            }));
          delete performance.now;
          if (${disconnect}) source.close();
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
