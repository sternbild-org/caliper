// The page changes its instrument, its run and its project through complete replacement frames.
import { expect, test, type Page, type Request } from '@playwright/test';
import { mockApp, openBlueprint, pageState, panelData, snapshot, type Json, type MockApp } from './blueprint-mock.js';
import { attachUiPiece } from './ui-snapshot.js';
import { shotPath } from '../../tests/support/browser/util.js';

const instrument = 'class_separation';
const firstPanel = (primitive: string, fields: Json = {}) => ({ id: 'first', primitive, title: 'First', ...fields });
const blueprint = {
  caliper_blueprint: 4,
  instrument: { title: 'Class Separation' },
  panel: [
    firstPanel('text', { options: { text: 'One' } }),
    { id: 'second', primitive: 'text', title: 'Second', options: { text: 'Two' } },
  ],
};
const panels = [panelData('first', 'text'), panelData('second', 'text')];
const frame = (id: string, version: string, workspace: string, fields: Json = {}) =>
  snapshot(id, blueprint, {
    frame_version: version,
    frame: { panels, run: 'same-run', workspace_generation: workspace, ...fields },
  });

/** Without the tabs of a project, the page takes no input under a cover. */
async function waitForDraw(page: Page, version: string, covered: boolean, inert = covered) {
  await page.waitForFunction(([wanted, cover, blocked]) => {
    const state = (window as any).caliperBlueprint?.debugState();
    return state?.page.frameVersion === wanted && state.page.covered === cover &&
      (document.querySelector('#drawing') as HTMLElement).inert === blocked;
  }, [version, covered, inert]);
}

/** The bars above the panels, the first panel and the second panel, each as an image of the full width. */
async function rows(page: Page) {
  const { first, second } = (await pageState(page)).page.panels;
  const { width } = page.viewportSize()!;
  const row = (y: number, height: number) => page.screenshot({ clip: { x: 0, y, width, height }, timeout: 0 });
  return { bar: await row(0, first.rect.y), view: await row(first.rect.y, first.rect.h), other: await row(second.rect.y, second.rect.h) };
}

test.describe('Browser Display Transitions', () => {
  test.beforeEach(({}, info) => test.skip(info.project.name !== 'swiftshader', 'requires the WebGPU module'));

  test('a tab press covers the page until the instrument is complete, and a same-name workspace replaces it', async ({ page }, info) => {
    const other = 'digit_occlusion';
    const paused = { load: { state: 'paused', shaders: null } };
    const project = { workspace: 'digits', tabs_version: 't1',
      tabs: [{ id: instrument, name: 'Class Separation', data_version: 1 }, { id: other, name: 'Digit Occlusion', data_version: 1 }] };
    const shown = (id: string, version: string, workspace: string, fields: Json) => {
      const answer = frame(id, version, workspace, fields);
      Object.assign(answer.result, project);
      return answer;
    };
    const answers: Record<string, Json> = { [instrument]: shown(instrument, 'first', 'a', paused) };
    // The app holds a request until its page has another version.
    const waiting = new Set<() => void>();
    const reply = (id: string) => async (args: Json) => {
      while (answers[id].result.frame_version === args.known_frame) await new Promise<void>((next) => waiting.add(next));
      return answers[id];
    };
    const publish = (id: string, answer: Json) => {
      answers[id] = answer;
      waiting.forEach((next) => next());
      waiting.clear();
    };
    const mock: MockApp = { session: true, snapshots: { [instrument]: reply(instrument), [other]: reply(other) }, requests: [] };
    const reads = () => mock.requests.filter((r) => r.name === 'page.snapshot');
    await mockApp(page, mock);
    const isHeld = (r: Request) => r.url().endsWith('/page.snapshot') && r.postDataJSON().known_frame === 'first';
    const heldRequest = page.waitForEvent('request', isHeld);
    await openBlueprint(page, instrument);
    const ready = async (version: string, covered = false) => {
      await waitForDraw(page, version, covered, false);
      return pageState(page);
    };
    const press = async (id: string) => {
      const tab = (await pageState(page)).page.bars[`tab:${id}`];
      await page.mouse.click(tab.x + tab.w / 2, tab.y + tab.h / 2);
    };
    await ready('first');
    const canvas = await page.locator('#canvas').elementHandle();

    // The next request waits for the first instrument. The press ends it, and the new one states no version of a page.
    const held = await heldRequest;
    const ended = page.waitForEvent('requestfailed', (r) => r === held);
    answers[other] = shown(other, 'tab', 'a', { panels: panels.slice(0, 1), ...paused });
    await press(other);
    await ended;
    const covered = await ready('first', true);
    expect(covered.instrument).toBe(instrument);
    expect(new URL(page.url()).searchParams.get('instrument')).toBe(other);
    await page.screenshot({ path: shotPath(info, 'tab-replacement-cover') });
    const { window } = held.postDataJSON();
    expect(reads().at(-1)?.args).toEqual({ instrument: other, window, known_tabs: 't1' });
    publish(other, shown(other, 'tab', 'a', paused));
    const tab = await ready('tab');
    expect(tab.instrument).toBe(other);
    expect(tab.page.run).toBe('same-run');
    expect(tab.page.loadState).toBe('paused');

    // The last of two quick presses counts.
    await press(instrument);
    await ready('first');
    await press(other);
    await press(instrument);
    expect((await ready('first')).instrument).toBe(instrument);
    await press(other);
    await ready('tab');

    // A press waits in the module when the page takes the answer to the press before it.
    await press(instrument);
    await ready('first');
    const { x, y, w, h } = (await pageState(page)).page.bars[`tab:${instrument}`];
    await page.evaluate((point) => {
      const text = Response.prototype.text;
      Response.prototype.text = async function () {
        const body = await text.call(this);
        Response.prototype.text = text;
        const canvas = document.querySelector('#canvas')!;
        for (const type of ['pointermove', 'pointerdown', 'pointerup'])
          canvas.dispatchEvent(new PointerEvent(type, { ...point, button: 0, pointerType: 'mouse', bubbles: true }));
        return body;
      };
    }, { clientX: x + w / 2, clientY: y + h / 2 });
    const pressed = page.waitForEvent('request', (r) => r.url().endsWith('/page.snapshot') &&
      r.postDataJSON().instrument === instrument && !('known_frame' in r.postDataJSON()));
    await press(other);
    await pressed;
    expect((await ready('first')).instrument).toBe(instrument);
    await press(other);
    await ready('tab');

    // The app opens another project with an instrument of the same name.
    const pending = panelData('second', 'text', [], {
      sources: [{ source: 'live:probe', slot: 'text', state: 'pending', on_demand: false }],
    });
    // Its first instrument has new data, thus its tab gets a dot. The new page of the window keeps the dot.
    const width = async () => (await pageState(page)).page.bars[`tab:${instrument}`].w;
    const plain = await width();
    Object.assign(project, { tabs_version: 't2', tabs: [{ ...project.tabs[0], data_version: 2 }, project.tabs[1]] });
    publish(other, shown(other, 'workspace-wait', 'b', { panels: [panels[0], pending] }));
    const old = await ready('tab', true);
    await page.waitForFunction(([id, before]) => (window as any).caliperBlueprint.debugState().page.bars[id].w > before,
      [`tab:${instrument}`, plain] as const, { timeout: 0 });
    const marked = await width();
    expect(old.workspaceGeneration).toBe('a');
    await page.screenshot({ path: shotPath(info, 'workspace-replacement-cover') });
    publish(other, shown(other, 'workspace', 'b', {}));
    const replaced = await ready('workspace');
    expect(replaced.workspaceGeneration).toBe('b');
    expect(await width()).toBe(marked);
    expect(await canvas?.evaluate((element) => element === document.querySelector('#canvas'))).toBe(true);

    const calls = mock.requests.filter((r) => !r.name.startsWith('GET '));
    expect(calls.every((r) => r.headers['x-caliper-origin'] === 'ui')).toBe(true);
    // The page only reads. It opens no instrument in the app window and has no control of the link with the script.
    expect(calls.every((r) => r.name === 'page.snapshot' && r.args.window === window)).toBe(true);
    await page.screenshot({ path: shotPath(info, 'workspace-replacement-drawn') });
  });

  test('stale Run Again replies keep the cover, and a terminal outcome releases it', async ({ page }) => {
    const runFrame = (version: string, run: string, state: string, reason = '') =>
      frame(instrument, version, 'a', { run, load: { state, reason, shaders: null } });
    let answer = runFrame('original', 'old', 'finished');
    await mockApp(page, { session: true, snapshots: { [instrument]: () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    await waitForDraw(page, 'original', false);
    const element = await page.locator('#canvas').elementHandle();

    const begin = async () => {
      answer = runFrame('starting', 'old', 'starting');
      await waitForDraw(page, 'original', true);
      await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.loadState === 'starting',
        null);
      const observed = page.waitForResponse((reply) => reply.url().endsWith('/page.snapshot') && reply.ok() &&
        reply.json().then((env) => env.result?.frame_version === 'stale').catch(() => false));
      answer = runFrame('stale', 'old', 'failed');
      await observed;
      // The next request follows application of the stale reply.
      await page.waitForRequest((request) => request.url().endsWith('/page.snapshot'));
      expect((await pageState(page)).page.frameVersion).toBe('original');
      expect((await pageState(page)).page.covered).toBe(true);
      expect(await page.locator('#drawing').evaluate((drawing: HTMLElement) => drawing.inert)).toBe(true);
    };

    await begin();
    const reason = 'The script ended with exit code 1. The output is in runs/new/output.log.';
    answer = runFrame('failed', 'old', 'restart_failed', reason);
    await waitForDraw(page, 'failed', false);
    expect((await pageState(page)).page.loadState).toBe('failed');
    expect((await pageState(page)).page.loadReason).toBe(reason);

    answer = runFrame('independent', 'attached', 'finished');
    await waitForDraw(page, 'independent', false);
    expect((await pageState(page)).page.run).toBe('attached');
    expect((await pageState(page)).page.loadState).toBe('finished');

    answer = runFrame('original', 'old', 'finished');
    await waitForDraw(page, 'original', false);
    await begin();
    answer = runFrame('replacement', 'new', 'finished');
    await waitForDraw(page, 'replacement', false);
    expect((await pageState(page)).page.run).toBe('new');
    expect(await element?.evaluate((canvas) => canvas === document.querySelector('#canvas'))).toBe(true);
  });

  test('a run that failed before its attachment names its reason in the run bar and in the view without data', async ({ page }, info) => {
    const live = {
      ...blueprint,
      source: [{ id: 'loss', catalog: 'live:loss' }],
      panel: [firstPanel('series', { bind: { y: 'loss' } }), blueprint.panel[1]],
    };
    const waiting = panelData('first', 'series', [], {
      sources: [{ source: 'live:loss', slot: 'y', state: 'unavailable', on_demand: false }],
      error: { code: 'resolve.unavailable', message: 'No script is attached.', where: 'loss' },
    });
    const reply = (version: string, state: string, reason: string) => snapshot(instrument, live, {
      frame_version: version,
      frame: { panels: [waiting, panels[1]], run: '', workspace_generation: 'a', load: { state, reason, shaders: null } },
    });
    const code = (n: number) => `The script ended with exit code ${n}. The output is in runs/mnist-1/output.log.`;
    let answer = reply('code-1', 'failed', code(1));
    await mockApp(page, { session: true, snapshots: { [instrument]: () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    const draw = async (version: string) => {
      await waitForDraw(page, version, false);
      await page.screenshot({ path: shotPath(info, `failed-run-${version}`), timeout: 0 });
      return rows(page);
    };
    const first = await draw('code-1');
    answer = reply('code-2', 'failed', code(2));
    const second = await draw('code-2');
    expect((await pageState(page)).page.loadReason).toBe(code(2));
    expect(second.bar.equals(first.bar)).toBe(false);
    expect(second.view.equals(first.view)).toBe(false);
    expect(second.other.equals(first.other)).toBe(true);
  });

  test('the run bar shows the readings of the app window for a live, a finished and a new run', async ({ page }, info) => {
    const live = { ...blueprint, source: [{ id: 'loss', catalog: 'live:loss' }],
      panel: [firstPanel('series', { bind: { y: 'loss' } }), blueprint.panel[1]] };
    const data = panelData('first', 'series', [], { sources: [{ source: 'live:loss', slot: 'y', state: 'ready', on_demand: false }] });
    const reply = (version: string, state: string, readout: Json | null) => snapshot(instrument, live, {
      frame_version: version,
      frame: { panels: [data, panels[1]], run: 'run-1', workspace_generation: 'a', load: { state, reason: '', shaders: null },
        ...(readout ? { readout } : {}) },
    });
    const at = (step: number) => ({ step, accuracy: { value: 0.9375, step }, loss: { value: 0.25, step } });
    let answer = reply('live', 'running', { state: 'running', ...at(12) });
    await mockApp(page, { session: true, snapshots: { [instrument]: () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    const draw = async (version: string, covered = false) => {
      await waitForDraw(page, version, covered);
      await page.screenshot({ path: shotPath(info, `run-bar-${version}`), timeout: 0 });
      return rows(page);
    };
    const shown = async () => (await pageState(page)).page.readout;

    const first = await draw('live');
    expect(await shown()).toEqual({ state: 'running', step: 12, accuracy: 0.9375, loss: 0.25 });
    // The loss alone changes.
    answer = reply('loss', 'running', { state: 'running', ...at(12), loss: { value: 0.125, step: 12 } });
    const loss = await draw('loss');
    expect(loss.bar.equals(first.bar)).toBe(false);
    expect(loss.other.equals(first.other)).toBe(true);

    answer = reply('finished', 'finished', { state: 'finished', ...at(400) });
    const finished = await draw('finished');
    expect(await shown()).toEqual({ state: 'finished', step: 400, accuracy: 0.9375, loss: 0.25 });
    // An app of an earlier version sends no readout, and the bar has the state only.
    answer = reply('earlier', 'finished', null);
    const earlier = await draw('earlier');
    expect(await shown()).toBeNull();
    expect(earlier.bar.equals(finished.bar)).toBe(false);

    // The kept frame shows the finished run. The run bar and the cover show the start of the new one.
    answer = reply('restored', 'finished', { state: 'finished', ...at(400) });
    await draw('restored');
    answer = reply('starting', 'starting', { state: 'starting' });
    await waitForDraw(page, 'restored', true);
    await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.readout?.state === 'starting',
      null, { timeout: 0 });
    await page.screenshot({ path: shotPath(info, 'run-bar-starting'), timeout: 0 });
    expect((await rows(page)).bar.equals(finished.bar)).toBe(false);
  });

  test('Run Again keeps input disabled until the first complete UI draw', async ({ page }) => {
    const view = { ...blueprint, panel: [firstPanel('ui'), blueprint.panel[1]] };
    // A loop forces Luau to suspend before publication, independent of the browser's speed.
    attachUiPiece(view, 'first', `--!strict
return { draw = function(ctx: UiContext): ()
    if ctx.run_state == "running" then while true do end end
    ui.text("Ready")
end }`);
    const reply = (version: string, run: string, state: string) => snapshot(instrument, view, {
      frame_version: version,
      frame: { run, workspace_generation: 'a', load: { state, shaders: null },
        run_state: { state, attached: true, control: false, params: [], actions: [] },
        panels: [panelData('first', 'ui'), panels[1]] },
    });
    let answer = reply('original', 'old', 'finished');
    await mockApp(page, { session: true, snapshots: { [instrument]: () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    await waitForDraw(page, 'original', false);
    answer = reply('starting', 'old', 'starting');
    await waitForDraw(page, 'original', true);

    // Sample input with the UI event. Waiting for the cover to change could miss an early release.
    const observe = async (phase: 'running' | 'published') => (await page.waitForFunction((phase) => {
      const state = (window as any).caliperBlueprint.debugState().page;
      if (state.run !== 'new') return false;
      const piece = state.uiPieces.first;
      if (piece?.errorCard) throw new Error(piece.message);
      if (!piece?.published && !(phase === 'running' && piece?.running)) return false;
      return { covered: state.covered, inert: document.querySelector<HTMLElement>('#drawing')!.inert,
        published: piece.published };
    }, phase)).jsonValue();
    const suspended = observe('running');
    answer = reply('replacement', 'new', 'running');
    expect(await suspended).toEqual({ covered: true, inert: true, published: false });

    // A fresh pin retires the suspended draw. Check input on the first publication.
    attachUiPiece(view, 'first', `--!strict
return { draw = function(_ctx: UiContext): () ui.text("Ready") end }`);
    const published = observe('published');
    answer = reply('complete', 'new', 'running');
    answer.result.blueprint_version = 'updated';
    expect(await published).toEqual({ covered: false, inert: false, published: true });
  });

  test('a pinned viewer stays dim without input until a valid draw, then ends on refusal', async ({ page }, info) => {
    let failure: number | 'abort' | undefined;
    const view = { ...blueprint, panel: [firstPanel('ui'), blueprint.panel[1]],
      state: [{ id: 'pressed', title: 'Pressed', type: 'boolean', default: false }] };
    attachUiPiece(view, 'first', `--!strict
return { draw = function(_ctx: UiContext): ()
    if ui.button("Press") then state.set("pressed", true) end
end }`);
    const shown = (version: string) => snapshot(instrument, view, { frame_version: version,
      frame: { panels: [panelData('first', 'ui'), panels[1]], run: 'same-run', workspace_generation: 'a' } });
    let answer = shown('first');
    const mock: MockApp = {
      snapshots: { [instrument]: () => answer }, requests: [], beforeSnapshot: () => failure,
    };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    await waitForDraw(page, 'first', false);
    const canvas = page.locator('#canvas');
    const button = await (await page.waitForFunction(() => {
      const piece = (window as any).caliperBlueprint.debugState().page.uiPieces.first;
      return piece?.widgets.find((widget: Json) => widget.kind === 'button' && widget.label === 'Press')?.rect;
    })).jsonValue();
    const pressed = async () => (await pageState(page)).page.states.pressed;
    // Begin a real captured gesture. The loss must cancel it before the release.
    const box = (await canvas.boundingBox())!;
    await page.mouse.move(box.x + button[0] + button[2] / 2, box.y + button[1] + button[3] / 2);
    await page.mouse.down();
    failure = 'abort';
    await page.getByText('Disconnected from Caliper server', { exact: true }).waitFor();
    await page.mouse.up();
    expect(await page.locator('#drawing').evaluate((element: HTMLElement) => element.inert)).toBe(true);
    expect(await pressed()).toBe(false);
    await page.screenshot({ path: shotPath(info, 'disconnected-viewer') });

    const expired = page.waitForResponse((response) => response.url().endsWith('/page.snapshot') && response.status() === 408);
    failure = 408;
    await expired;
    await page.waitForRequest((request) => request.url().endsWith('/page.snapshot'));
    expect((await pageState(page)).disconnected).toBe(true);
    answer = { ok: false, error: { code: 'command.shutdown' } };
    failure = undefined;
    await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().answer === 'command.shutdown', null);
    expect((await pageState(page)).disconnected).toBe(true);

    await page.evaluate(() => {
      const acquire = GPUCanvasContext.prototype.getCurrentTexture;
      const fixture = { hold: true, skipped: false };
      Object.assign(window, { fixtureSurface: fixture });
      GPUCanvasContext.prototype.getCurrentTexture = function () {
        if (fixture.hold) {
          fixture.skipped = true;
          // Emdawn converts acquisition exceptions to a failed surface status.
          throw new DOMException('Surface is temporarily unavailable', 'InvalidStateError');
        }
        return acquire.call(this);
      };
    });
    answer = shown('recovered');
    await page.waitForFunction(() => {
      const app = window as any;
      return app.fixtureSurface.skipped && app.caliperBlueprint.debugState().page.frameVersion === 'recovered';
    }, null);
    // The recovery body was applied, but its draw has not reached the queue.
    expect((await pageState(page)).disconnected).toBe(true);
    expect(await page.locator('#drawing').evaluate((drawing: HTMLElement) => drawing.inert)).toBe(true);
    await page.evaluate(() => { (window as any).fixtureSurface.hold = false; });
    await waitForDraw(page, 'recovered', false);
    expect((await pageState(page)).disconnected).toBe(false);
    expect(await pressed()).toBe(false);
    await page.screenshot({ path: shotPath(info, 'reconnected-viewer') });
    // A complete press after the return of the input counts.
    await page.mouse.click(box.x + button[0] + button[2] / 2, box.y + button[1] + button[3] / 2, { delay: 40 });
    await expect.poll(pressed).toBe(true);

    failure = 401;
    await page.getByRole('heading', { name: 'Access refused' }).waitFor();
    expect(await canvas.count()).toBe(0);
    expect(mock.requests.filter((r) => !r.name.startsWith('GET ')).every((r) =>
      r.name === 'page.snapshot' && r.args.instrument === instrument)).toBe(true);
  });
});
