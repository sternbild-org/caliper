// Wire protocol 3.1 in the browser, against mock_server.py --controls: the run
// controls in the element header and the <caliper-controls> panel, live
// parameters and actions, who may control, and a 3.0 producer. On every
// project: with WebGPU the views are Caliper's WebAssembly views, in Canvas 2D
// the element's own; the controls must look and behave the same. In CI it is
// a protocol spec and runs on canvas2d only (playwright.config.ts); linked
// selection, which the views draw, is in linked.spec.ts.

import { expect, test } from '@playwright/test';
import { MSG, type ControlsMsg } from '../protocol/messages.js';
import { open, panel, panelState, param, second, state, STREAMS } from './pages.js';
import { HAVE_PYTHON, startProducer, type Producer } from '../../../tests/support/browser/producer.js';
import { drawn, JS_DIST, serve, shotPath, snapshotsPass } from '../../../tests/support/browser/util.js';

test.skip(!HAVE_PYTHON, 'needs a Python with numpy and websockets (CALIPER_PYTHON)');

test.describe('run controls and the controls panel', () => {
  let prod: Producer;
  test.afterEach(() => prod?.stop());

  test('pause, step and resume from the panel reach every page, and every header shows the run state', async ({ page, browser }, info) => {
    prod = await startProducer(['--controls']);
    await open(page, prod, STREAMS);
    const other = await second(browser, prod, ['embedding']);
    try {
      await expect(panel(page).locator('.run')).toBeVisible();
      await expect.poll(async () => (await state(page, 'loss')).run).toBe('running');
      const run = panel(page).locator('.run');
      await expect(run.locator('.badge')).toHaveText('running');
      await run.locator('.run-toggle').click();
      await expect.poll(async () => (await panelState(page)).controls?.run.state).toBe('paused');
      const at = (await panelState(page)).controls!.run.step!;
      await expect(run.locator('.badge')).toHaveText(`paused at ${at}`);
      await expect(run.locator('.run-toggle')).toHaveText('Resume');
      // The other page and every header agree.
      await expect.poll(async () => (await state(other.page, 'embedding')).run).toBe(`paused at ${at}`);
      await expect.poll(async () => (await state(page, 'attention')).run).toBe(`paused at ${at}`);
      // Held: the step stays while the other page receives five more snapshots,
      // one each 50 ms, the time of a training step.
      await snapshotsPass(other.page, 'caliper-view[view="embedding"]', 5);
      expect((await panelState(page)).controls!.run.step).toBe(at);
      await drawn(page);
      await page.screenshot({ path: shotPath(info, 'controls-paused'), fullPage: false });
      await run.locator('.run-step').click();
      await expect.poll(async () => (await panelState(page)).controls?.run.step).toBe(at + 1);
      expect((await panelState(page)).controls!.run.state).toBe('paused');
      // The element's methods do the same, and resolve with the reply.
      const reply = await page.evaluate(() => (document.querySelector('caliper-view[view="loss"]') as HTMLElement & { step(n: number): Promise<unknown> }).step(3));
      expect(reply).toMatchObject({ type: 'control_reply', op: 'step', status: 'ok' });
      await expect.poll(async () => (await panelState(page)).controls?.run.step).toBe(at + 4);
      await other.page.locator('caliper-controls .run-toggle').click();
      await expect.poll(async () => (await panelState(page)).controls?.run.state).toBe('running');
      await expect.poll(async () => (await state(page, 'loss')).run).toBe('running');
      expect(prod.controls.map((c) => c.op)).toEqual(['pause', 'step', 'step', 'resume']);
    } finally {
      await other.close();
    }
  });

  test('the controls panel dispatches caliper-controls-change when controls arrive', async ({ page }) => {
    prod = await startProducer(['--controls']);
    await page.addInitScript(() => {
      const seen: { type: string; detail: unknown }[] = [];
      (window as unknown as { __controlsChangeEvents: typeof seen }).__controlsChangeEvents = seen;
      for (const name of ['caliper-controls-change', 'caliper-controls']) {
        document.addEventListener(name, (e) => seen.push({ type: e.type, detail: (e as CustomEvent).detail }));
      }
    });
    await open(page, prod, STREAMS);
    await expect(panel(page).locator('.run')).toBeVisible();
    await expect.poll(async () => page.evaluate(() =>
      (window as unknown as { __controlsChangeEvents: { type: string; detail: unknown }[] }).__controlsChangeEvents.length,
    )).toBeGreaterThan(0);
    const events = await page.evaluate(() =>
      (window as unknown as {
        __controlsChangeEvents: {
          type: string;
          detail: { type?: string; run?: { state?: string }; params?: unknown[]; actions?: unknown[] } | null;
        }[];
      }).__controlsChangeEvents,
    );
    expect(events.some((e) => e.type === 'caliper-controls')).toBe(false);
    const latest = events.filter((e) => e.type === 'caliper-controls-change').at(-1)?.detail;
    expect(latest).toMatchObject({ type: 'controls', run: { state: 'running' } });
    expect(Array.isArray(latest?.params) && latest.params.length > 0).toBe(true);
    expect(Array.isArray(latest?.actions) && latest.actions.length > 0).toBe(true);
  });

  test('a header with run-controls pauses and resumes too', async ({ page }) => {
    prod = await startProducer(['--controls']);
    await open(page, prod, STREAMS);
    const loss = page.locator('caliper-view[view="loss"]');
    await expect(loss.locator('.run-toggle')).toBeHidden();
    await loss.evaluate((el) => el.setAttribute('run-controls', ''));
    await expect(loss.locator('.run-toggle')).toHaveText('Pause');
    await loss.locator('.run-toggle').click();
    await expect.poll(async () => (await state(page, 'loss')).run ?? '').toMatch(/^paused at \d+$/);
    await expect(loss.locator('.run-toggle')).toHaveText('Resume');
    await loss.locator('.run-toggle').click();
    await expect.poll(async () => (await state(page, 'loss')).run).toBe('running');
  });

  test('parameters show as a slider, a field, a toggle and a menu; a change shows pending, then applied, on every page', async ({ page, browser }, info) => {
    prod = await startProducer(['--controls']);
    await open(page, prod, STREAMS);
    const other = await second(browser, prod, ['embedding']);
    try {
      const p = panel(page);
      await expect(p.locator('input[type="range"][data-param="lr"]')).toBeVisible();
      await expect(p.locator('input[type="number"][data-param="lr"]')).toHaveValue('0.001');
      await expect(p.locator('input[type="range"][data-param="batch"]')).toBeVisible();
      await expect(p.locator('button[data-param="augment"]')).toHaveText('on');
      await expect(p.locator('select[data-param="optimizer"]')).toHaveValue('adam');
      await expect.poll(async () => (await panelState(page)).controls?.run.state).toBe('running');
      // The next checkpoint can apply the edit before the driver reads either page.
      // Each panel reports the change just after it updates its fields.
      const pages = [page, other.page];
      const edits = await Promise.all(pages.map((view) => panel(view).evaluateHandle((element) => {
        const seen: { pending?: unknown; field?: string; note?: string | null } = {};
        const capture = (event: Event) => {
          const lr = (event as CustomEvent<ControlsMsg>).detail.params.find((p) => p.name === 'lr');
          if (lr?.pending === undefined) return;
          element.removeEventListener('caliper-controls-change', capture);
          seen.pending = lr.pending;
          seen.field = element.shadowRoot!.querySelector<HTMLInputElement>('input[type="number"][data-param="lr"]')!.value;
          seen.note = element.shadowRoot!.querySelector('.note')!.textContent;
        };
        element.addEventListener('caliper-controls-change', capture);
        return seen;
      })));
      await p.locator('input[type="number"][data-param="lr"]').fill('0.02');
      await p.locator('input[type="number"][data-param="lr"]').press('Enter');
      for (const [index, view] of pages.entries()) {
        await expect.poll(async () => (await param(view, 'lr'))?.value).toBe(0.02);
        const pending = await edits[index].jsonValue();
        await edits[index].dispose();
        expect(pending).toEqual({ pending: 0.02, field: '0.02', note: 'at the next step' });
        expect((await param(view, 'lr'))?.pending).toBeUndefined();
        await expect(panel(view).locator('.note').first()).toHaveText('');
      }
      // Paused, a change applies in the checkpoint the run waits in. The other
      // controls, from the other page; a value out of range is clamped.
      await p.locator('.run-toggle').click();
      await expect.poll(async () => (await panelState(page)).controls?.run.state).toBe('paused');
      const op = panel(other.page);
      const reply = await other.page.evaluate(() => (document.querySelector('caliper-controls') as HTMLElement & { setParam(n: string, v: unknown): Promise<unknown> }).setParam('batch', 1000));
      expect(reply).toMatchObject({ status: 'ok', name: 'batch', value: 512 });
      await op.locator('button[data-param="augment"]').click();
      await op.locator('select[data-param="optimizer"]').selectOption('sgd');
      await expect.poll(async () => [(await param(page, 'batch'))?.value, (await param(page, 'augment'))?.value, (await param(page, 'optimizer'))?.value])
        .toEqual([512, false, 'sgd']);
      await expect(p.locator('button[data-param="augment"]')).toHaveText('off');
      await expect(p.locator('select[data-param="optimizer"]')).toHaveValue('sgd');
      await expect(p.locator('input[type="number"][data-param="batch"]')).toHaveValue('512');
      // Dragging the slider sends at most 30 sets a second and ends with the value where it stops.
      const slider = p.locator('input[type="range"][data-param="lr"]');
      const box = (await slider.boundingBox())!;
      const sent = prod.controls.length;
      await page.mouse.move(box.x + 4, box.y + box.height / 2);
      await page.mouse.down();
      for (let k = 1; k <= 20; k++) await page.mouse.move(box.x + 4 + (box.width - 8) * k / 20, box.y + box.height / 2);
      await page.mouse.up();
      // At the right end of the range input, fromPos(SLIDER) rounds via toPrecision(6) to exact 0.1.
      await expect.poll(async () => (await param(page, 'lr'))?.value).toBe(0.1);
      const sets = prod.controls.slice(sent).filter((c) => c.op === 'set' && c.name === 'lr');
      expect(sets.at(-1)?.value).toBe(0.1);
      await page.screenshot({ path: shotPath(info, 'controls-applied') });
    } finally {
      await other.close();
    }
  });

  test('an action shows queued and running, then its result to the page that ran it', async ({ page }) => {
    prod = await startProducer(['--controls']);
    await open(page, prod, STREAMS);
    const btn = panel(page).locator('button[data-action="save checkpoint"]');
    await expect(btn).toBeVisible();
    const replies = await page.evaluateHandle(() => {
      const r: unknown[] = [];
      document.querySelector('caliper-controls')!.addEventListener('caliper-reply', (e) => r.push((e as CustomEvent).detail));
      return r;
    });
    // The page records each state of the button and its note as it changes.
    const seen = await page.evaluateHandle(() => {
      const root = document.querySelector('caliper-controls')!.shadowRoot!;
      const now = () => {
        const b = root.querySelector('button[data-action="save checkpoint"]')!;
        return `${b.getAttribute('aria-busy')} ${b.parentElement!.querySelector('.note')!.textContent}`;
      };
      const r = [now()];
      new MutationObserver(() => { if (r.at(-1) !== now()) r.push(now()); })
        .observe(root, { subtree: true, childList: true, characterData: true, attributes: true });
      return r;
    });
    await btn.click();
    await expect(panel(page).locator('.action .note')).toHaveText(/^saved step \d+$/);
    await expect(btn).toHaveAttribute('aria-busy', 'false');
    const got = await replies.evaluate((r) => r.map((x) => (x as { status: string }).status));
    expect(got).toEqual(['queued', 'ok']);
    // The drawn states come in this order. A transient one may be missed on a
    // busy machine (the run can start at the checkpoint right after it was
    // queued, before CONTROLS says queued), but one out of order is a failure.
    const order = ['false ', 'true queued', 'true running', 'false saved step N'];
    const drew = await seen.evaluate((r) => r.map((s) => s.replace(/\d+$/, 'N')));
    const at = drew.map((d) => order.indexOf(d));
    expect(at.every((k, i) => k >= 0 && (i === 0 || k > at[i - 1])), drew.join(', ')).toBe(true);
    expect(drew.at(-1)).toBe('false saved step N');
  });

  test('the notebook panel controls the run with the token of a custom message, and the page cannot read that token', async ({ page }) => {
    const token = 'control-token-of-this-test';
    prod = await startProducer(['--controls', '--control-token', token]);
    // A blank page on another loopback origin, as a notebook front end is.
    const front = await serve(JS_DIST);
    await page.goto(front.origin);
    // The model of anywidget: two traits, and the custom messages of the kernel.
    const kernel = await page.evaluateHandle(async ({ origin, src }) => {
      const mod = await import(`${origin}/caliper-controls-widget.js`);
      const traits: Record<string, unknown> = { src, height: 200 };
      const handlers = new Map<string, Set<(content?: unknown) => void>>();
      const model = {
        get: (k: string) => traits[k],
        on: (e: string, h: () => void) => handlers.set(e, (handlers.get(e) ?? new Set()).add(h)),
        off: (e: string, h: () => void) => handlers.get(e)?.delete(h),
      };
      const remove = mod.default.render({ model, el: document.getElementById('root') });
      return { traits, handlers, remove, send: (content: unknown) => { for (const h of handlers.get('msg:custom') ?? []) h(content); } };
    }, { origin: prod.origin, src: prod.ws });
    await expect.poll(async () => (await panelState(page)).access).toEqual({ shown: true, allowed: false, reason: 'This viewer may not control the run' });
    await kernel.evaluate((k, token) => k.send({ control_token: token }), token);
    await expect.poll(async () => (await panelState(page)).access?.allowed).toBe(true);
    await panel(page).locator('.run-toggle').click();
    await expect.poll(async () => (await panelState(page)).controls?.run.state).toBe('paused');
    // Every string that another script of the page can reach: the document, the
    // storage, the traits, and the fields of the element and of its client.
    const found = await kernel.evaluate((k, token) => {
      const element = document.querySelector('caliper-controls')!;
      const texts = [document.documentElement.outerHTML, element.shadowRoot!.innerHTML, JSON.stringify(k.traits),
                     JSON.stringify({ ...localStorage }), JSON.stringify({ ...sessionStorage })];
      const seen = new Set<unknown>();
      const next: unknown[] = [element, ...Object.values(window)];
      while (next.length) {
        const value = next.pop();
        if (typeof value === 'string') texts.push(value);
        if (value === null || (typeof value !== 'object' && typeof value !== 'function') || seen.has(value)) continue;
        seen.add(value);
        if (value instanceof WebSocket) texts.push(value.url);
        if (value instanceof Map) next.push(...value.keys(), ...value.values());
        else if (value instanceof Set) next.push(...value);
        for (const d of Object.values(Object.getOwnPropertyDescriptors(value))) if ('value' in d) next.push(d.value);
      }
      return { client: seen.has((element as HTMLElement & { source: unknown }).source), token: texts.some((t) => t.includes(token)) };
    }, token);
    expect(found).toEqual({ client: true, token: false });
    // The removal of the output removes the panel and its handlers.
    await kernel.evaluate((k) => k.remove());
    await expect(panel(page)).toHaveCount(0);
    expect(await kernel.evaluate((k) => [...k.handlers.values()].every((h) => h.size === 0))).toBe(true);
    front.close();
  });

  test('a viewer the producer refuses shows the controls but cannot use them', async ({ page }, info) => {
    prod = await startProducer(['--controls', '--read-only']);
    await open(page, prod, STREAMS);
    await expect(panel(page).locator('.run')).toBeVisible();
    const s = await panelState(page);
    expect(s.access).toEqual({ shown: true, allowed: false, reason: 'This viewer may not control the run' });
    for (const sel of ['.run-toggle', '.run-step', 'input[data-param="lr"]', 'button[data-param="augment"]', 'select[data-param="optimizer"]', 'button[data-action="save checkpoint"]']) {
      await expect(panel(page).locator(sel).first(), sel).toBeDisabled();
    }
    await expect(panel(page).locator('.run-toggle')).toHaveAttribute('title', 'This viewer may not control the run');
    // The calls are refused in the page: they resolve with null and no CONTROL
    // frame leaves it (a frame's type is its bytes 8 and 9), so none reaches
    // the producer either.
    const sent = await page.evaluateHandle(() => {
      const types: number[] = [];
      const send = WebSocket.prototype.send;
      WebSocket.prototype.send = function (d) {
        if (ArrayBuffer.isView(d)) types.push(new DataView(d.buffer, d.byteOffset, d.byteLength).getUint16(8, true));
        else if (d instanceof ArrayBuffer) types.push(new DataView(d).getUint16(8, true));
        return send.call(this, d);
      };
      return types;
    });
    const r = await page.evaluate(() => Promise.all([
      (document.querySelector('caliper-controls') as HTMLElement & { setParam(n: string, v: unknown): Promise<unknown> }).setParam('lr', 0.01),
      (document.querySelector('caliper-view') as HTMLElement & { pause(): Promise<unknown> }).pause(),
    ]));
    expect(r).toEqual([null, null]);
    expect(await sent.evaluate((t, control) => t.filter((x) => x === control).length, MSG.control)).toBe(0);
    expect(prod.controls).toEqual([]);
    await drawn(page);
    await page.screenshot({ path: shotPath(info, 'controls-read-only') });
  });

  test('behind a hub the controls are off for the session that refuses control and on for the other one', async ({ page }, info) => {
    prod = await startProducer(['--controls', '--hub']);
    const controls = ['.run-toggle', 'input[data-param="lr"]', 'button[data-param="augment"]', 'select[data-param="optimizer"]', 'button[data-action="save checkpoint"]'];
    await open(page, prod, STREAMS, 'refuses');
    await expect.poll(async () => (await panelState(page)).access).toEqual({ shown: true, allowed: false, reason: 'The script does not let viewers control the run' });
    for (const sel of controls) await expect(panel(page).locator(sel).first(), sel).toBeDisabled();
    await expect(panel(page).locator('.run .badge')).toHaveText('running');
    await drawn(page);
    await page.screenshot({ path: shotPath(info, 'controls-session-refuses') });
    await open(page, prod, STREAMS, 'allows');
    await expect.poll(async () => (await panelState(page)).access).toEqual({ shown: true, allowed: true, reason: '' });
    for (const sel of controls) await expect(panel(page).locator(sel).first(), sel).toBeEnabled();
    expect(prod.controls).toEqual([]);
  });

  test('without a checkpoint the run controls wait for one, and parameters apply at once', async ({ page }) => {
    prod = await startProducer(['--controls', '--no-checkpoint']);
    await open(page, prod, STREAMS);
    const p = panel(page);
    await expect(p.locator('.run-toggle')).toBeDisabled();
    await expect(p.locator('.run-toggle')).toHaveAttribute('title', 'The script has no checkpoint');
    expect((await state(page, 'loss')).run).toBeNull();   // no badge for the state none
    await p.locator('select[data-param="optimizer"]').selectOption('lion');
    await expect.poll(async () => (await param(page, 'optimizer'))?.value).toBe('lion');
    await p.locator('button[data-action="save checkpoint"]').click();
    await expect(p.locator('.action .note')).toHaveText('waits for a checkpoint');
  });

  test('a 3.0 producer still works and shows no controls', async ({ page }) => {
    prod = await startProducer(['--v30']);
    await open(page, prod, STREAMS);
    await expect(panel(page).locator('.msg')).toHaveText('The script has no controls');
    await expect(panel(page).locator('.run')).toBeHidden();
    const loss = page.locator('caliper-view[view="loss"]');
    await loss.evaluate((el) => el.setAttribute('run-controls', ''));
    // The stream goes on (two more snapshots) and still no run bar shows.
    await snapshotsPass(page, 'caliper-view[view="embedding"]', 2);
    await expect(loss.locator('.run')).toBeHidden();
    expect((await state(page, 'loss')).run).toBeNull();
    expect((await state(page, 'embedding')).status).toBe('connected');
  });
});
