// The bars of the page, against the facts of the app window that the snapshot gives.
import { expect, test, type Page } from '@playwright/test';
import { f64, mockApp, openBlueprint, pageState, panelData, snapshot, tensorSlot, type Json, type MockApp } from './blueprint-mock.js';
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
    const answer = snapshot(instrument, blueprint, { ...project, allow_all: 'all agents: allowed', frame: running });
    const mock: MockApp = { session: true, snapshots: { '': answer, [instrument]: answer }, requests: [] };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    const person = await drawn(page, 'f1');
    expect(person.page.status).toEqual(['WEBGPU', 'all agents: allowed', 'connected', 'running · step 12 · 41.7 steps/s',
      'workspace digits', '2 panels', '1 source', 'unsaved']);
    await page.screenshot({ path: shotPath(info, 'bars-person') });

    const link = await context.newPage();
    await mockApp(link, { snapshots: { [instrument]: snapshot(instrument, blueprint, { frame: running }) }, requests: [] });
    await openBlueprint(link, instrument);
    const viewer = await drawn(link, 'f1');
    expect(viewer.page.status).toEqual(['WEBGPU', 'connected', 'running · step 12 · 41.7 steps/s',
      `instrument ${instrument}`, '2 panels', '1 source']);
    await link.screenshot({ path: shotPath(info, 'bars-viewer') });
  });

  test('a lock and a new project change the status bar', async ({ page }) => {
    let answer: Json = snapshot(instrument, blueprint, { ...project, frame: running });
    await mockApp(page, { session: true, snapshots: { '': () => answer, [instrument]: () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    const lock = (await drawn(page, 'f1')).page.bars['bar:lock'];
    await page.mouse.click(lock.x + lock.w / 2, lock.y + lock.h / 2);
    await expect.poll(async () => (await pageState(page)).page.status).toEqual(['WEBGPU', 'connected',
      'running · step 12 · 41.7 steps/s', 'workspace digits', '2 panels', '1 source', 'layout locked', 'unsaved']);
    // The project alone changes: the person saves, and "Allow all" goes on.
    answer = snapshot(instrument, blueprint, { ...project, tabs_version: 't2', allow_all: 'all agents: allowed',
      tabs: [{ id: instrument, name: 'Class Separation', data_version: 1 }], frame: running });
    await expect.poll(async () => (await pageState(page)).page.status).toEqual(['WEBGPU', 'all agents: allowed', 'connected',
      'running · step 12 · 41.7 steps/s', 'workspace digits', '2 panels', '1 source', 'layout locked']);
  });

  test('the title of a late panel has the age of its data', async ({ page }) => {
    const sources = [{ ...loss[0], step: 12 }];
    const at = (version: string, late: Json | null) => snapshot(instrument, blueprint, { ...project, frame_version: version,
      frame: { ...running, panels: [panelData('first', 'series', [tensorSlot('y', 'loss', f64([0.5, 0.25]))], { sources }), running.panels[1]], ...(late ? { late } : {}) } });
    let answer = at('current', null);
    await mockApp(page, { session: true, snapshots: { '': () => answer, [instrument]: () => answer }, requests: [] });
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
});
