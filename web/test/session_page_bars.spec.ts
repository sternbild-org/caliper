// The bars of the page, against the facts of the app window that the snapshot gives.
import { expect, test, type Page } from '@playwright/test';
import {
  ORIGIN, TOKEN, f64, mockApp, openBlueprint, pageState, panelData, snapshot, tensorSlot, type Json, type MockApp,
} from './blueprint-mock.js';
import { shotPath } from '../../tests/support/browser/util.js';

const instrument = 'class_separation';
const blueprint = {
  caliper_blueprint: 4,
  instrument: { title: 'Class Separation' },
  source: [{ id: 'loss', catalog: 'live:loss' }],
  panel: [
    { id: 'first', primitive: 'series', title: 'First', bind: { y: 'loss' } },
    { id: 'second', primitive: 'text', title: 'Second', options: { text: 'Two' } },
  ],
};
const loss = [{ source: 'live:loss', slot: 'y', state: 'ready', on_demand: false }];
const runState = { state: 'running', attached: true, control: false, params: [], actions: [] };
const running = { panels: [panelData('first', 'series', [], { sources: loss }), panelData('second', 'text')],
  run: 'run-1', workspace_generation: 'a', run_state: runState, load: { state: 'running', reason: '', shaders: null },
  readout: { state: 'running', step: 12, rate: 41.72 } };
const project = {
  tabs_version: 't1', workspace: 'digits',
  tabs: [{ id: instrument, name: 'Class Separation', data_version: 1, unsaved: true }],
};

async function drawn(page: Page, version: string) {
  await page.waitForFunction((wanted) => {
    const state = (window as any).caliperBlueprint?.debugState();
    return state?.page.frameVersion === wanted && !state.page.covered;
  }, version);
  return pageState(page);
}

test.describe('Page Bars', () => {
  test.beforeEach(({}, info) => test.skip(info.project.name !== 'swiftshader', 'requires the WebGPU module'));

  test('the status bar has the items of the app window, and a viewer link has no fact of the project', async ({ page, context }, info) => {
    const answer = snapshot(instrument, blueprint, { ...project, allow_all: 'allow all for MCP clients', device: 'Apple M4 Max',
      link: { text: 'Mac · Metal · local', note: 'Apple M4 Max · Metal · local process', tone: 'ready' },
      agent: { text: 'Agent idle', tone: 'idle' }, frame: running });
    const mock: MockApp = { session: true, snapshots: { [instrument]: answer }, requests: [] };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    const person = await drawn(page, 'f1');
    expect(person.page.status).toEqual(['WEBGPU', 'Apple M4 Max', 'allow all for MCP clients', 'running · step 12 · 41.7 steps/s',
      'Mac · Metal · local', 'connected', 'Agent idle', 'workspace digits', '2 panels', '1 source', 'unsaved']);
    // The link and the agent have the frame of the app window, and each item has its place in the bar.
    const [link, agent] = ['alive:connection-pill', 'alive:agent-presence'].map((name) => person.page.bars[name]);
    expect(link.x + link.w).toBeLessThan(agent.x);
    // The tab names the instrument, thus the page bar has no item and the tab row starts at the top.
    const { bars } = person.page;
    expect(bars['page:title']).toBeUndefined();
    expect(bars['tab:' + instrument].y).toBeLessThan(bars['tab:' + instrument].h);
    await page.screenshot({ path: shotPath(info, 'bars-person') });

    const pinned = await context.newPage();
    await mockApp(pinned, { snapshots: { [instrument]: snapshot(instrument, blueprint, { frame: running }) }, requests: [] });
    await openBlueprint(pinned, instrument);
    const viewer = await drawn(pinned, 'f1');
    expect(viewer.page.status).toEqual(['WEBGPU', 'running · step 12 · 41.7 steps/s', 'connected', '2 panels', '1 source']);
    expect(viewer.page.bars['page:title']).toBeDefined();
    await pinned.screenshot({ path: shotPath(info, 'bars-viewer') });
  });

  test('a lock in the app window and a new project change the status bar', async ({ page }) => {
    let answer: Json = snapshot(instrument, blueprint, { ...project, frame: running });
    await mockApp(page, { session: true, snapshots: { [instrument]: () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    await drawn(page, 'f1');
    // The layout belongs to the instrument, thus the page says that it is locked and has no control for it.
    const locked = { ...blueprint, instrument: { ...blueprint.instrument, layout_locked: true } };
    answer = snapshot(instrument, locked, { ...project, blueprint_version: 'b2', frame: running });
    await expect.poll(async () => (await pageState(page)).page.status).toEqual(['WEBGPU',
      'running · step 12 · 41.7 steps/s', 'connected', 'workspace digits', '2 panels', '1 source', 'layout locked', 'unsaved']);
    // The project alone changes: the person saves, and "Allow all" goes on.
    answer = snapshot(instrument, locked, { ...project, blueprint_version: 'b2', tabs_version: 't2', allow_all: 'allow all for MCP clients',
      tabs: [{ id: instrument, name: 'Class Separation', data_version: 1 }], frame: running });
    await expect.poll(async () => (await pageState(page)).page.status).toEqual(['WEBGPU', 'allow all for MCP clients',
      'running · step 12 · 41.7 steps/s', 'connected', 'workspace digits', '2 panels', '1 source', 'layout locked']);
  });

  test('the title of a late panel has the age of its data', async ({ page }) => {
    const sources = [{ ...loss[0], step: 12 }];
    const at = (version: string, late: Json | null) => snapshot(instrument, blueprint, { ...project, frame_version: version,
      frame: { ...running, panels: [panelData('first', 'series', [tensorSlot('y', 'loss', f64([0.5, 0.25]))], { sources }), running.panels[1]], ...(late ? { late } : {}) } });
    let answer = at('current', null);
    await mockApp(page, { session: true, snapshots: { [instrument]: () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    const title = async (version: string, late: Json | null) => {
      answer = at(version, late);
      const panel = (await drawn(page, version)).page.panels.first;
      const { x, y, w } = panel.rect;
      return page.screenshot({ clip: { x, y, width: w, height: panel.contentRect.y - y } });
    };
    const current = await title('current', null);
    expect((await title('late', { first: { step: 12, age_ms: 3_600_000 } })).equals(current)).toBe(false);
    // The panel shows newer data than the entry, thus its age is not the age of the shown data.
    expect((await title('passed', { first: { step: 11, age_ms: 3_600_000 } })).equals(current)).toBe(true);
  });

  test('a page without an instrument, and one whose instrument is gone, shows the one of the app window', async ({ page }) => {
    const other = 'digit_occlusion';
    const tab = (id: string, fields: Json = {}) => ({ id, name: id, data_version: 1, ...fields });
    const answer = (id: string, tabs: Json[]) => snapshot(id, blueprint, { ...project, tabs, frame: running });
    const nothing = (fields: Json) => ({ id: 'api-1', ok: true, result:
      { instrument: '', displayed: false, blueprint_version: '', frame_version: '', completed: 0, ...fields } });
    const open = async (id: string | null, app: Json, tabs: Json[]) => {
      const mock: MockApp = { session: true, requests: [],
        snapshots: { '': app, [instrument]: answer(instrument, tabs), [other]: answer(other, tabs) } };
      await page.unrouteAll();
      await mockApp(page, mock);
      await page.goto(`${ORIGIN}/v0/blueprint?token=${TOKEN}${id === null ? '' : `&instrument=${id}`}`);
      return mock;
    };
    const selected = async () => [(await drawn(page, 'f1')).instrument, new URL(page.url()).searchParams.get('instrument')];

    const both = [tab(instrument), tab(other)];
    const first = await open(null, answer(other, both), both);
    expect(await selected()).toEqual([other, other]);
    expect(first.requests.some((r) => r.name === 'instrument.list')).toBe(false);
    await open('gone', answer(other, both), both);
    expect(await selected()).toEqual([other, other]);

    // The app window shows an instrument without a tab, or none. The first tab that opens is next.
    const refused = [tab(instrument, { refusal: 'The blueprint has an error.' }), tab(other)];
    await open(null, answer('draft', refused), refused);
    expect(await selected()).toEqual([other, other]);
    await open(null, nothing({ ...project, tabs: refused }), refused);
    expect(await selected()).toEqual([other, other]);

    // No tab opens.
    const none = refused.slice(0, 1);
    await open('gone', nothing({ ...project, tabs: none }), none);
    await expect(page.getByRole('heading', { name: 'Missing instrument' })).toBeVisible();
    await expect(page.locator('#detail')).toHaveText('gone');
  });

  test('a project without instruments shows one notice, and its first instrument replaces it', async ({ page }, info) => {
    const nothing = (fields: Json) => ({ id: 'api-1', ok: true, result:
      { instrument: '', displayed: false, blueprint_version: '', frame_version: '', completed: 0, ...fields } });
    // The page can ask before the app gives its project.
    let app: Json = nothing({});
    const mock: MockApp = { session: true, requests: [], snapshots: { '': () => app } };
    await mockApp(page, mock);
    await page.goto(`${ORIGIN}/v0/blueprint?token=${TOKEN}`);
    await expect.poll(async () => (await pageState(page)).answer).toBe('pending');
    await expect(page.locator('#notice')).toBeHidden();
    app = nothing({ tabs_version: 'none', workspace: 'digits', tabs: [] });
    await expect(page.getByRole('heading', { name: 'No instruments' })).toBeVisible();
    await expect(page.locator('#detail')).toHaveText('Caliper App has no instruments to show.');
    await expect(page.locator('#status')).toHaveText('connected');
    await page.screenshot({ path: shotPath(info, 'no-instruments') });

    app = snapshot(instrument, blueprint, { ...project, frame: running });
    mock.snapshots[instrument] = app;
    expect((await drawn(page, 'f1')).instrument).toBe(instrument);
    await expect(page.locator('#notice')).toBeHidden();
  });

  test('a command of a control names the instrument of this window, and the cover takes the clicks', async ({ page }) => {
    const other = 'digit_occlusion';
    const gain = { ...blueprint, control: [{ id: 'gain', kind: 'slider', title: 'Gain', bind: 'value', options: { min: 0, max: 1 } }] };
    const tabs = [...project.tabs, { id: other, name: 'Digit Occlusion', data_version: 1 }];
    const answer = snapshot(instrument, gain, { ...project, tabs, frame: { ...running, controls: { gain: 0 } } });
    const mock: MockApp = { session: true, requests: [],
      snapshots: { [instrument]: answer, [other]: () => new Promise<Json>(() => {}) },
      command: async () => ({ body: { id: 'api-2', ok: true, result: {} } }) };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    const { bars, controls } = (await drawn(page, 'f1')).page;
    const click = (rect: Json, share = 0.5) => page.mouse.click(rect.x + rect.w * share, rect.y + rect.h / 2);
    const sent = page.waitForRequest((request) => request.url().endsWith('/control.set'));
    await click(controls.gain.rect);
    expect((await sent).postDataJSON()).toMatchObject({ id: 'gain', instrument });

    // The control stays below the cover until the other instrument is complete. The page handles the clicks in their order.
    await click(bars[`tab:${other}`]);
    await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.covered);
    await click(controls.gain.rect, 0.9);
    await click(bars[`tab:${instrument}`]);
    await drawn(page, 'f1');
    const values = mock.requests.filter((r) => r.name === 'control.set').map((r) => r.args.value);
    expect(Math.max(...values)).toBeLessThan(0.7);
  });
});
