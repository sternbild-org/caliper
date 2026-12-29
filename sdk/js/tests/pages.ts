// The pages of the Caliper JS specs, on this package's own bundles: the
// controls panel and the views of a producer's stream, a second such page in
// its own browser context, and the harness page of the hand-driven source;
// and the views' and the panel's debug state.

import { test as base, expect, type Browser, type Page } from '@playwright/test';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
import type { Producer } from '../../../tests/support/browser/producer.js';
import { JS_DIST, serve, VIEW_FILE } from '../../../tests/support/browser/util.js';
import { LOADER_FILE } from '../wasm.js';

type Dbg = Record<string, unknown> & {
  status: string; area: { x: number; y: number; w: number; h: number }; window: { x0: number; x1: number; y0: number; y1: number };
  linked: { space: string; axis: string; items: number[] } | null; details: string | null; run: string | null; selected?: number;
};
export const state = (page: Page, view: string) => page.evaluate((v) =>
  (document.querySelector(`caliper-view[view="${v}"]`) as HTMLElement & { debugState(): unknown }).debugState(), view) as Promise<Dbg>;
export const panel = (page: Page) => page.locator('caliper-controls');
export const panelState = (page: Page) => page.evaluate(() =>
  (document.querySelector('caliper-controls') as HTMLElement & { debugState(): unknown }).debugState()) as Promise<{
  access: { shown: boolean; allowed: boolean; reason: string } | null;
  controls: { run: { state: string; step?: number }; params: { name: string; value: unknown; pending?: unknown }[]; actions: { name: string; running: boolean; queued: boolean }[] } | null;
}>;
export const param = async (page: Page, name: string) => (await panelState(page)).controls?.params.find((p) => p.name === name);

/** The streams of mock_server.py, and those of mock_server.py --fixed. */
export const STREAMS = ['loss', 'weights', 'attention', 'embedding', 'weight_hist', 'input'];
export const FIXED_STREAMS = ['h', 'ha', 'p', 's', 'hist'];

/** Opens the blank page at url, defines the elements in it and adds this HTML to its body. */
async function openWith(page: Page, url: string, html: string): Promise<void> {
  await page.goto(url);
  await page.addScriptTag({ type: 'module', url: `${new URL(url).origin}/${VIEW_FILE}` });
  await page.evaluate((html) => document.body.insertAdjacentHTML('beforeend', html), html);
}

/** A <caliper-controls> panel and the named views, linked, on the stream ws. */
const plates = (ws: string, views: string[], renderer: string) => `
  <caliper-controls src="${ws}"></caliper-controls>
  <div style="display:grid;grid-template-columns:repeat(auto-fill,minmax(440px,1fr));gap:16px">
    ${views.map((v) => `<caliper-view view="${v}" src="${ws}" renderer="${renderer}" link details height="340"></caliper-view>`).join('')}
  </div>`;

/** The page of the producer with the panel and the named views. session names one session of a hub. */
export async function open(page: Page, prod: Producer, views: string[], session?: string) {
  await page.setViewportSize({ width: 1280, height: 1400 });
  await openWith(page, prod.url, plates(session ? `${prod.ws}&session=${session}` : prod.ws, views, 'auto'));
  await connected(page, views.length);
}

async function connected(page: Page, views: number) {
  await page.waitForFunction((n) => {
    const els = [...document.querySelectorAll('caliper-view')] as (HTMLElement & { debugState(): Record<string, unknown> })[];
    return els.length === n && els.every((e) => e.debugState().status === 'connected');
  }, views);
}

/** A page with one element of the view for each renderer, which is its id. */
export async function openRenderers(page: Page, prod: Producer, view: string, renderers: string[]) {
  await page.setViewportSize({ width: 1200, height: 960 });
  await openWith(page, prod.url, renderers.map((r) => `<caliper-view id="${r}" src="${prod.ws}" view="${view}" renderer="${r}"
    style="display:block;width:560px;height:440px;margin:8px"></caliper-view>`).join(''));
}

/**
 * A second page in its own browser context, whose views are the element's own
 * (renderer="ts"), on the same stream. (SwiftShader in headless Chromium hands
 * a second context no WebGPU devices for six more WebAssembly views.)
 */
export async function second(browser: Browser, prod: Producer, views: string[]) {
  const ctx = await browser.newContext({ viewport: { width: 1000, height: 900 } });
  const page = await ctx.newPage();
  await page.setContent(`<!doctype html><body>${plates(prod.ws, views, 'ts')}<script type="module">import '${prod.origin}/${VIEW_FILE}';</script></body>`);
  await connected(page, views.length);
  return { page, close: () => ctx.close() };
}

const STUB_LOADER = fileURLToPath(new URL('./fixtures/stub-loader.js', import.meta.url));

/**
 * The harness page: the element, an empty #root, and window.harness with the
 * StaticSource of static-source.ts. Its server answers for the WebAssembly
 * views' loader with a stub. An error of the page fails the test.
 */
export const test = base.extend<{ harness: Page }, { server: string }>({
  server: [async ({}, use) => {
    const site = await serve(JS_DIST, (name) => (name === `/${LOADER_FILE}` ? STUB_LOADER : null));
    await use(site.origin);
    site.close();
  }, { scope: 'worker' }],
  harness: async ({ page, server }, use) => {
    const errors: string[] = [];
    page.on('pageerror', (e) => errors.push(e.message));
    page.on('console', (m) => {
      // Elements pointed at a server that is not a stream log failed sockets.
      if (m.type() === 'error' && !/WebSocket connection|Failed to load resource/.test(m.text())) errors.push(m.text());
    });
    const source = await build({
      entryPoints: [fileURLToPath(new URL('./static-source.ts', import.meta.url))],
      bundle: true, format: 'iife', globalName: 'harness', write: false,
    });
    await openWith(page, server, '');
    await page.addScriptTag({ content: source.outputFiles[0].text });
    await use(page);
    expect(errors, 'page errors').toEqual([]);
  },
});
