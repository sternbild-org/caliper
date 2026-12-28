// Load the installed ES module in the browser without a server or a workspace import.
import { readFileSync } from 'node:fs';
import { chromium, expect } from '@playwright/test';

export async function checkBrowser(entry) {
  const browser = await chromium.launch();
  try {
    const page = await browser.newPage();
    const bundle = readFileSync(entry, 'base64');
    // The browser permits construction only after it registers each of the two element classes.
    await page.addScriptTag({ type: 'module', content: `
      import { CaliperView, CaliperControls } from 'data:text/javascript;base64,${bundle}';
      document.body.append(new CaliperView(), new CaliperControls());
    ` });
    await expect(page.locator('body > :defined')).toHaveCount(2);
    console.log('Chromium registered both installed elements.');
  } finally {
    await browser.close();
  }
}
