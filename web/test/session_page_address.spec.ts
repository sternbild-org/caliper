// The address of a page. A session page follows the app window, and a viewer link shows the instrument of its address.
import { expect, test, type Page } from '@playwright/test';
import {
  ORIGIN, TOKEN, blueprintPanel, mockApp, openBlueprint, pageState, panelData, snapshot, type Json, type MockApp,
} from './blueprint-mock.js';

const first = 'class_separation', second = 'digit_occlusion';
const project = { workspace: 'digits', tabs_version: 't1',
  tabs: [{ id: first, name: 'Class Separation' }, { id: second, name: 'Digit Occlusion' }] };
const shown = (instrument: string, fields: Json = {}) => snapshot(instrument, { caliper_blueprint: 4, instrument: { title: instrument },
  panel: [blueprintPanel('note', 'text', 'Note', { options: { text: instrument } })] },
{ frame_version: instrument, frame: { panels: [panelData('note', 'text')] }, ...fields });

/** An app with a browser session. `open` is the instrument of its window. */
function sessionApp(open: string): { app: MockApp; open: (id: string) => void; commands: () => string[] } {
  const app: MockApp = { session: true, requests: [], snapshots: { '': () => shown(open, project) },
    command: async (_name, args) => {
      open = args.id;
      return { body: { id: 'api-2', ok: true, result: {} } };
    } };
  return { app, open: (id) => { open = id; },
    commands: () => app.requests.map((r) => r.name).filter((name) => !name.startsWith('GET ') && name !== 'page.snapshot') };
}

test.describe('Page Address', () => {
  test.beforeEach(({}, info) => test.skip(info.project.name !== 'swiftshader', 'requires the WebGPU module'));

  const draws = (page: Page, instrument: string) => expect.poll(async () => {
    const state = await pageState(page);
    return { instrument: state.instrument, drawn: state.page.frameVersion, covered: state.page.covered };
  }).toEqual({ instrument, drawn: instrument, covered: false });

  test('the address of a session page names no instrument, at the open and after each change', async ({ page }) => {
    const { app, open, commands } = sessionApp(first);
    await mockApp(page, app);
    await openBlueprint(page, first);
    await draws(page, first);
    const addresses = [page.url()];
    const tab = (await pageState(page)).page.bars[`tab:${second}`];
    await page.mouse.click(tab.x + tab.w / 2, tab.y + tab.h / 2);
    await draws(page, second);
    addresses.push(page.url());
    open(first);
    await draws(page, first);
    addresses.push(page.url());
    expect(addresses).toEqual(Array(3).fill(`${ORIGIN}/v0/blueprint`));
    expect(commands()).toEqual(['app.open_tab']);
  });

  test('a new link with an old instrument shows the instrument of the app window and changes nothing', async ({ page }) => {
    const { app, commands } = sessionApp(second);
    await mockApp(page, app);
    await openBlueprint(page, first);
    await draws(page, second);
    expect(app.requests.filter((r) => r.name === 'page.snapshot').every((r) => !('instrument' in r.args))).toBe(true);
    expect(commands()).toEqual([]);
  });

  test('a viewer link keeps its address and its instrument', async ({ page }) => {
    const app: MockApp = { requests: [], snapshots: { [first]: shown(first), [second]: shown(second) } };
    await mockApp(page, app);
    await openBlueprint(page, first);
    await draws(page, first);
    expect(page.url()).toBe(`${ORIGIN}/v0/blueprint?token=${TOKEN}&instrument=${first}`);
    await page.reload();
    await draws(page, first);
  });
});

test('the notice Offline names the instrument of a viewer link, and no instrument on a session page', async ({ page }, info) => {
  test.skip(info.project.name !== 'canvas2d', 'HTML notices work with WebGPU disabled');
  const { app } = sessionApp(second);
  app.beforeSnapshot = () => 'abort';
  await mockApp(page, app);
  const details: (string | null)[] = [];
  for (const session of [false, true]) {
    app.session = session;
    await openBlueprint(page, first);
    await expect(page.getByRole('heading', { name: 'Offline' })).toBeVisible();
    // The page writes the heading and the detail in one step.
    details.push(await page.locator('#detail').textContent());
  }
  expect(details).toEqual([first, '']);
});
