// Use the browser bundles and intercept the example addresses before a page opens a stream.
import { expect, test } from '@playwright/test';
import fs from 'node:fs';
import path from 'node:path';
import { REPO, WEB } from '../../../tests/support/browser/util.js';

const folder = path.join(REPO, 'examples/documentation/browser');
const example = (file: string) => fs.readFileSync(path.join(folder, file), 'utf8');

for (const file of fs.readdirSync(folder)) {
  if (!file.endsWith('.html') && !file.endsWith('.mjs')) continue;
  test(`browser example ${file} requests its data`, async ({ page }) => {
    const source = example(file);
    const replay = source.includes('<caliper-replay');
    // Only Playwright answers these URLs. No producer or recording is required.
    const origin = 'http://127.0.0.1';
    const html = file.endsWith('.mjs') ? `<body><script type="module">${source}</script></body>` : source;
    const streams: string[] = [];
    await page.routeWebSocket('**/*', socket => {
      streams.push(new URL(socket.url()).pathname);
    });
    await page.route('**/*', route => {
      const url = new URL(route.request().url());
      if (url.pathname === '/') {
        return route.fulfill({ contentType: 'text/html', body: html
          .replaceAll(/127\.0\.0\.1:(<port>|\d+)/g, '127.0.0.1').replaceAll('<token>', 'fixture') });
      }
      if (url.pathname === '/caliper-view.js') {
        return route.fulfill({ path: path.join(WEB, 'dist/caliper-view.js') });
      }
      if (url.pathname === '/caliper-replay.js') {
        return route.fulfill({ path: path.join(WEB, 'docs-embed/caliper-replay.js') });
      }
      if (url.pathname === '/mnist/fallback.png') {
        return route.fulfill({ contentType: 'image/svg+xml', body: '<svg xmlns="http://www.w3.org/2000/svg"/>' });
      }
      return route.abort();
    });
    await page.goto(origin);
    if (replay) {
      // The unavailable recording and WASM assets must select the supplied fallback.
      await expect(page.locator('caliper-replay img')).toHaveAttribute('src', /mnist\/fallback\.png$/);
    } else {
      await expect.poll(() => streams).toContain('/v3/stream');
      await expect(page.locator('caliper-view:defined').first()).toBeAttached();
    }
  });
}
