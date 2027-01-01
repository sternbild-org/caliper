// The real socket path end to end: mock_server.py (the protocol's Python
// codec over websockets) serves dist/ and a synthetic stream on 127.0.0.1
// with a session token; the viewer page and the anywidget module connect to
// it in headless Chromium.

import { test as base, type Page, type WebSocketRoute } from '@playwright/test';
import path from 'node:path';
import { CLOSE, STREAM_PATH } from '../../sdk/js/protocol/messages.js';
import { HAVE_PYTHON, startProducer, type Producer } from '../../tests/support/browser/producer.js';
import { drawn, expect, serve, shotPath, WEB } from '../../tests/support/browser/util.js';

/** Starts mock_server.py with the viewer page and these options, without the WebAssembly views. */
const viewerPage = (args: string[] = []) => startProducer(args, { dist: path.join(WEB, 'dist'), wasm: null });

const test = base.extend<{ producer: Producer }>({
  producer: async ({}, use) => {
    const p = await viewerPage();
    await use(p);
    p.stop();
  },
});

test.skip(!HAVE_PYTHON, 'needs a Python with numpy and websockets (CALIPER_PYTHON)');

async function plates(page: Page, n: number) {
  await page.waitForFunction((n) => {
    const els = [...document.querySelectorAll('caliper-view')] as (HTMLElement & { debugState(): Record<string, unknown> })[];
    return els.length === n && els.every((e) => e.debugState().status === 'connected' && e.debugState().renderer);
  }, n);
}

const state = (page: Page, view: string) => page.evaluate((v) =>
  (document.querySelector(`caliper-view[view="${v}"]`) as HTMLElement & { debugState(): Record<string, unknown> }).debugState(), view);

test('the viewer page shows every view of the stream', async ({ page, producer }, info) => {
  const errors: string[] = [];
  page.on('pageerror', (e) => errors.push(e.message));
  await page.setViewportSize({ width: 1440, height: 1000 });
  await page.goto(producer.url);
  await plates(page, 6);
  await expect(page.locator('.wordmark')).toHaveText('Caliper');
  await expect(page.locator('#script')).toHaveText('train_mock.py');
  await expect(page.locator('#state .text')).toHaveText('connected');
  // No WebAssembly views are served here, so the element's own views draw every view, with Canvas 2D.
  const got = await page.evaluate(() => [...document.querySelectorAll('caliper-view')].map((e) => {
    const s = (e as HTMLElement & { debugState(): Record<string, unknown> }).debugState();
    return [s.view, s.kind, s.renderer];
  }));
  expect(got).toEqual([
    ['loss', 'series', 'canvas2d'], ['weights', 'heatmap', 'canvas2d'], ['attention', 'heatmap', 'canvas2d'],
    ['embedding', 'points', 'canvas2d'], ['weight_hist', 'histogram', 'canvas2d'], ['input', 'image', 'canvas2d'],
  ]);
  // A connected view can precede its first snapshot. Wait for a numeric sequence before checking that it advances.
  await expect.poll(async () => (await state(page, 'weights')).seq).toEqual(expect.any(Number));
  const seq0 = (await state(page, 'weights')).seq as number;
  await expect.poll(async () => (await state(page, 'weights')).seq as number).toBeGreaterThan(seq0);
  await drawn(page);
  await page.screenshot({ path: shotPath(info, 'page'), fullPage: true });
  expect(errors).toEqual([]);
});

test('the viewer page links its views and shows the controls panel only for a stream with controls', async ({ page }) => {
  // The page names the session of its own address to the hub.
  const hub = await viewerPage(['--controls', '--hub']);
  const old = await viewerPage(['--v30']);
  try {
    await page.goto(`${hub.url}&session=refuses`);
    await plates(page, 6);
    await expect(page.locator('caliper-view[link][details]')).toHaveCount(6);
    await expect(page.locator('#controls .run-toggle')).toBeVisible();
    await expect(page.locator('#controls .run-toggle')).toHaveAttribute('title', 'The script does not let viewers control the run');
    await page.goto(old.url);
    await plates(page, 6);
    await expect(page.locator('#controls')).toBeHidden();
  } finally {
    hub.stop();
    old.stop();
  }
});

test('the viewer page shows a lost connection, and its Retry button connects again', async ({ page, producer }) => {
  const sockets: WebSocketRoute[] = [];
  await page.routeWebSocket((url) => url.pathname === STREAM_PATH, (ws) => {
    sockets.push(ws);
    ws.connectToServer();
  });
  // Fix the date first. A clock that runs between these calls can pass the pause target.
  // With timers paused before navigation, only the button can open a second socket.
  await page.clock.setFixedTime(0);
  await page.clock.pauseAt(0);
  await page.goto(producer.url);
  const text = page.locator('#state .text'), retry = page.locator('#retry');
  await expect(text).toHaveText('connected');
  await expect(retry).toBeHidden();
  await sockets[0].close({ code: CLOSE.goingAway });
  await expect(text).toHaveText('reconnecting');
  await expect(page.locator('#state')).toHaveAttribute('data-state', 'reconnecting');
  await expect(page.locator('#empty')).toHaveText('Reconnecting to the stream.');
  await retry.click();
  await expect(text).toHaveText('connected');
  await expect(retry).toBeHidden();
  expect(sockets).toHaveLength(2);
});

test('a data view picked in the page travels over the socket and comes back resolved', async ({ page, producer }) => {
  await page.goto(producer.url);
  await plates(page, 6);
  const pick = (dim: string, value: string) => page.evaluate(({ dim, value }) => {
    const el = document.querySelector('caliper-view[view="attention"]')!;
    const sel = el.shadowRoot!.querySelector(`select[data-dim="${dim}"]`) as HTMLSelectElement;
    sel.value = value;
    sel.dispatchEvent(new Event('change'));
  }, { dim, value });
  await pick('head', 'i:3');
  await expect.poll(async () => JSON.stringify((await state(page, 'attention')).dataView)).toContain('"head":3');
  // All heads of a layer: the picker asks for a mosaic, and the producer sends 3 x 3 tiles of 32 x 32.
  // The reply comes first; snapshots made under the old data view may still follow it.
  await pick('head', 'all');
  await expect.poll(async () => {
    const s = await state(page, 'attention');
    return [s.rows, s.cols, (s.dataView as { tile?: string }).tile];
  }).toEqual([96, 96, 'head']);
  // A request the producer refuses (four kept dims) is shown and leaves the data view as it was.
  await pick('layer', 'all');
  await expect(page.locator('caliper-view[view="attention"] .msg.error')).toContainText('kept dims');
  expect(((await state(page, 'attention')).dataView as { tile?: string }).tile).toBe('head');
});

test('a selection in the page reaches the producer as an event', async ({ page, producer }) => {
  await page.goto(producer.url);
  await plates(page, 6);
  const el = page.locator('caliper-view[view="weights"]');
  const selects = () => producer.events.filter((e) => e.type === 'select');
  // The view reports its cell bounds after layout. Measure once after the draw.
  await drawn(page, 'caliper-view[view="weights"]');
  const s = await state(page, 'weights');
  const area = s.area as { x: number; y: number; w: number; h: number };
  const box = (await el.locator('.body').boundingBox())!;
  // Cells are area.w / 64 wide and area.h / 48 high; drag from cell (2, 4) to cell (5, 9).
  const at = (r: number, c: number) => [box.x + area.x + (c + 0.5) * (area.w / 64), box.y + area.y + (r + 0.5) * (area.h / 48)];
  const [x0, y0] = at(2, 4), [x1, y1] = at(5, 9);
  await page.keyboard.down('Shift');
  await page.mouse.move(x0, y0);
  await page.mouse.down();
  await page.mouse.move(x1, y1, { steps: 4 });
  await page.mouse.up();
  await page.keyboard.up('Shift');
  await expect.poll(() => selects().length).toBeGreaterThan(0);
  expect(selects()).toEqual([
    expect.objectContaining({ view: 'weights', type: 'select', detail: { rows: [2, 6], cols: [4, 10] } }),
  ]);
  const ev = producer.events.find((e) => e.type === 'select')!;
  expect(typeof ev.sub).toBe('number');
  expect(typeof ev.seq).toBe('number');
});

test('the anywidget module draws a view from the stream and writes its traits back', async ({ page, producer }) => {
  // A blank page on another loopback origin, as a notebook front end is.
  const front = await serve(WEB);
  test.info().attach('front end', { body: front.origin });
  await page.goto(`http://localhost:${new URL(front.origin).port}/`);
  await page.evaluate(async ({ origin, ws }) => {
    const mod = await import(`${origin}/caliper-widget.js`);
    const traits: Record<string, unknown> = { src: ws, view: 'weights', kind: 'heatmap', height: 300, data_view: {}, selection: {} };
    const handlers = new Map<string, Set<() => void>>();
    const model = {
      saved: 0,
      get: (k: string) => traits[k],
      set: (k: string, v: unknown) => {
        traits[k] = v;
        for (const h of handlers.get(`change:${k}`) ?? []) h();
      },
      save_changes() {
        this.saved++;
      },
      on: (e: string, h: () => void) => handlers.set(e, (handlers.get(e) ?? new Set()).add(h)),
      off: (e: string, h: () => void) => handlers.get(e)?.delete(h),
    };
    Object.assign(window, { model, traits });
    mod.default.render({ model, el: document.getElementById('root') });
  }, { origin: producer.origin, ws: producer.ws });
  await plates(page, 1);
  expect(await page.evaluate(() => {
    const el = document.querySelector('caliper-view')!;
    return [el.getAttribute('view'), el.getAttribute('kind'), el.getAttribute('height')];
  })).toEqual(['weights', 'heatmap', '300']);
  // Python sets data_view: the element asks the producer for it.
  await page.evaluate(() => (window as unknown as { model: { set(k: string, v: unknown): void } }).model.set('data_view', { index: { out: [0, 24] } }));
  await expect.poll(async () => (await state(page, 'weights')).rows).toBe(24);
  // A selection in the element is written to the selection trait and saved.
  const s = await state(page, 'weights');
  const area = s.area as { x: number; y: number; w: number; h: number };
  const box = (await page.locator('caliper-view .body').boundingBox())!;
  await page.keyboard.down('Shift');
  await page.mouse.move(box.x + area.x + 2, box.y + area.y + 2);
  await page.mouse.down();
  await page.mouse.move(box.x + area.x + area.w / 2, box.y + area.y + area.h / 2, { steps: 3 });
  await page.mouse.up();
  await page.keyboard.up('Shift');
  const t = await page.evaluate(() => ({
    selection: (window as unknown as { traits: Record<string, unknown> }).traits.selection,
    saved: (window as unknown as { model: { saved: number } }).model.saved,
  }));
  expect(t.selection).toMatchObject({ view: 'weights', type: 'select', detail: { rows: [0, 12], cols: [0, 32] } });
  expect(t.saved).toBeGreaterThan(0);
  await expect.poll(() => producer.events.some((e) => e.type === 'select')).toBe(true);
  front.close();
});
