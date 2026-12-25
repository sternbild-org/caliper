// The bars of the page, against the facts of the app window that the snapshot gives.
import { expect, test, type Page } from '@playwright/test';
import {
  ORIGIN, TOKEN, blueprintPanel, f64, mockApp, openBlueprint, pageState, panelData, saveQuestion, snapshot, tensorSlot,
  type Json, type MockApp,
} from './blueprint-mock.js';
import { shotPath } from '../../tests/support/browser/util.js';

const instrument = 'class_separation';
const blueprint = {
  caliper_blueprint: 4,
  instrument: { title: 'Class Separation' },
  source: [{ id: 'loss', catalog: 'live:loss' }],
  panel: [
    blueprintPanel('first', 'series', 'First', { bind: { y: 'loss' } }),
    blueprintPanel('second', 'text', 'Second', { options: { text: 'Two' } }),
  ],
};
const loss = [{ source: 'live:loss', slot: 'y', state: 'ready', on_demand: false }];
const runState = { state: 'running', attached: true, control: false, params: [], actions: [] };
const running = { panels: [panelData('first', 'series', [], { sources: loss }), panelData('second', 'text')],
  run: 'run-1', workspace_generation: 'a', run_state: runState, load: { state: 'running', reason: '', shaders: null },
  readout: { state: 'running', step: 12, rate: 41.72 } };
const project = {
  tabs_version: 't1', workspace: 'digits',
  tabs: [{ id: instrument, name: 'Class Separation', unsaved: true }],
};

async function drawn(page: Page, version: string) {
  await page.waitForFunction((wanted) => {
    const state = (window as any).caliperBlueprint?.debugState();
    return state?.page.frameVersion === wanted && !state.page.covered;
  }, version);
  return pageState(page);
}

/** Stops the draws of the page. Returns the function that starts them again. */
async function holdDraws(page: Page) {
  await page.evaluate(() => {
    const draw = window.requestAnimationFrame;
    const held: FrameRequestCallback[] = [];
    window.requestAnimationFrame = (next) => held.push(next);
    Object.assign(window, { heldDraws: () => held.length, drawAgain: () => {
      window.requestAnimationFrame = draw;
      for (const next of held) draw(next);
    } });
  });
  // The draw that the browser already had runs first, and it asks for the next one.
  await expect.poll(() => page.evaluate(() => (window as any).heldDraws())).toBe(1);
  return () => page.evaluate(() => (window as any).drawAgain());
}

/** The state of the page after the snapshot of the read on its way arrived, while the draws are stopped. */
async function undrawnState(page: Page, answer: () => void) {
  const { snapshots } = await pageState(page);
  answer();
  await expect.poll(async () => (await pageState(page)).snapshots).toBe(snapshots! + 1);
  return pageState(page);
}

test.describe('Page Bars', () => {
  test.beforeEach(({}, info) => test.skip(info.project.name !== 'swiftshader', 'requires the WebGPU module'));

  test('the status bar has the items of the app window, and a viewer link has no fact of the project', async ({ page, context }, info) => {
    const answer = snapshot(instrument, blueprint, { ...project, allow_all: 'allow all for MCP clients', device: 'Apple M4 Max',
      link: { text: 'Mac · Metal · local', note: 'Apple M4 Max · Metal · local process', tone: 'ready' },
      agent: { text: 'Agent idle', tone: 'idle' }, frame: running });
    const mock: MockApp = { session: true, snapshots: { '': answer }, requests: [] };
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

    // The software renderer can leave a second page without an adapter while the first page draws, thus one page is open.
    await page.close();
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
    await mockApp(page, { session: true, snapshots: { '': () => answer }, requests: [] });
    await openBlueprint(page, instrument);
    await drawn(page, 'f1');
    // The layout belongs to the instrument, thus the page says that it is locked and has no control for it.
    const locked = { ...blueprint, instrument: { ...blueprint.instrument, layout_locked: true } };
    answer = snapshot(instrument, locked, { ...project, blueprint_version: 'b2', frame: running });
    await expect.poll(async () => (await pageState(page)).page.status).toEqual(['WEBGPU',
      'running · step 12 · 41.7 steps/s', 'connected', 'workspace digits', '2 panels', '1 source', 'layout locked', 'unsaved']);
    // The project alone changes: the person saves, and "Allow all" goes on.
    answer = snapshot(instrument, locked, { ...project, blueprint_version: 'b2', tabs_version: 't2', allow_all: 'allow all for MCP clients',
      tabs: [{ id: instrument, name: 'Class Separation' }], frame: running });
    await expect.poll(async () => (await pageState(page)).page.status).toEqual(['WEBGPU', 'allow all for MCP clients',
      'running · step 12 · 41.7 steps/s', 'connected', 'workspace digits', '2 panels', '1 source', 'layout locked']);
  });

  test('the title of a late panel has the age of its data', async ({ page }) => {
    const sources = [{ ...loss[0], step: 12 }];
    const at = (version: string, late: Json | null) => snapshot(instrument, blueprint, { ...project, frame_version: version,
      frame: { ...running, panels: [panelData('first', 'series', [tensorSlot('y', 'loss', f64([0.5, 0.25]))], { sources }), running.panels[1]], ...(late ? { late } : {}) } });
    let answer = at('current', null);
    await mockApp(page, { session: true, snapshots: { '': () => answer }, requests: [] });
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

  test('the page has the instrument of the app window, and the address names no other one', async ({ page }) => {
    const nothing = (fields: Json) => ({ id: 'api-1', ok: true, result:
      { instrument: '', displayed: false, blueprint_version: '', frame_version: '', completed: 0, ...fields } });
    const tab = (id: string, fields: Json = {}) => ({ id, name: id, ...fields });
    const tabs = [tab('digit_occlusion'), tab(instrument)];
    // The page can ask before the app gives its project, and while the app opens it.
    let app: Json = nothing({});
    const mock: MockApp = { session: true, requests: [], snapshots: { '': () => app } };
    await mockApp(page, mock);
    await page.goto(`${ORIGIN}/v0/blueprint?token=${TOKEN}&instrument=digit_occlusion`);
    await expect.poll(async () => (await pageState(page)).answer).toBe('pending');
    app = nothing({ ...project, tabs });
    await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.bars['tab:digit_occlusion']);
    expect((await pageState(page)).answer).toBe('pending');
    await expect(page.locator('#notice')).toBeHidden();
    app = snapshot(instrument, blueprint, { ...project, tabs, frame: running });
    expect((await drawn(page, 'f1')).instrument).toBe(instrument);
    expect(mock.requests.some((r) => r.name === 'instrument.list')).toBe(false);

    // No instrument of the project opens.
    app = nothing({ ...project, tabs_version: 't2', tabs: [tab(instrument, { refusal: 'The blueprint has an error.' })] });
    await expect(page.getByRole('heading', { name: 'No blueprint' })).toBeVisible();
  });

  test('a project without instruments shows one notice, and its first instrument replaces it', async ({ page }, info) => {
    let app: Json = { id: 'api-1', ok: true, result: { instrument: '', displayed: false, blueprint_version: '', frame_version: '',
      completed: 0, tabs_version: 'none', workspace: 'digits', tabs: [] } };
    await mockApp(page, { session: true, requests: [], snapshots: { '': () => app } });
    await page.goto(`${ORIGIN}/v0/blueprint?token=${TOKEN}`);
    await expect(page.getByRole('heading', { name: 'No instruments' })).toBeVisible();
    await expect(page.locator('#detail')).toHaveText('Caliper App has no instruments to show.');
    await expect(page.locator('#status')).toHaveText('connected');
    await page.screenshot({ path: shotPath(info, 'no-instruments') });

    app = snapshot(instrument, blueprint, { ...project, frame: running });
    expect((await drawn(page, 'f1')).instrument).toBe(instrument);
    await expect(page.locator('#notice')).toBeHidden();
  });

  test('Stop ends the run of the app, and the instrument keeps its place', async ({ page }, info) => {
    const at = (version: string, stop?: Json) => snapshot(instrument, blueprint,
      { ...project, tabs_version: version, ...(stop ? { stop } : {}), frame: running });
    let app = at('t1');
    const mock: MockApp = { session: true, requests: [], snapshots: { '': () => app },
      command: async () => ({ body: { id: 'api-2', ok: true, result: {} } }) };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    const top = async () => (await pageState(page)).page.panels.first.rect.y;
    const control = async () => (await pageState(page)).page.bars['page:stop'];
    await drawn(page, 'f1');
    expect(await control()).toBeUndefined();
    const without = await top();

    app = at('t2', { run: 'mnist-2', stopping: false });
    await expect.poll(control).toBeDefined();
    await expect.poll(top).toBeGreaterThan(without);
    const during = await top();
    await page.screenshot({ path: shotPath(info, 'bars-stop') });
    const click = async (rect: Json) => page.mouse.click(rect.x + rect.w / 2, rect.y + rect.h / 2);
    const sent = page.waitForRequest((request) => request.url().endsWith('/run.stop'));
    await click(await control());
    expect((await sent).postDataJSON()).toEqual({ run: 'mnist-2' });

    // The app asked the run to end, thus another press sends nothing.
    app = at('t3', { run: 'mnist-2', stopping: true });
    const wide = (await control()).w;
    await expect.poll(async () => (await control()).w).toBeGreaterThan(wide);
    await page.screenshot({ path: shotPath(info, 'bars-stopping') });
    await click(await control());
    app = at('t4');
    await expect.poll(control).toBeUndefined();
    expect(mock.requests.filter((r) => r.name === 'run.stop')).toHaveLength(1);
    expect(await top()).toBe(during);
  });

  test('Run Again asks the person with a card in the page', async ({ page }, info) => {
    const run = { script: 'mnist.py', args: ['--steps', '400'], again: true };
    const refusal = { code: 'history.conflict', message: 'The Python file changed after the review. Start the run again.' };
    let completed = 0, version = 0, cards = 0;
    let approvals: Json[] = [];
    let refused: Json | undefined;   // the answer to a start before it has a card
    const decided: Json[] = [];
    const outcomes: Json[] = [{ ok: true }, { ok: false, ...refusal },
      { ok: false, code: 'command.denied', message: 'The person denied the command.' }];
    const app = () => {
      const answer = snapshot(instrument, blueprint, { ...project, tabs_version: `t${version}`, run, approvals, decided, frame: running });
      answer.result.completed = completed;
      return answer;
    };
    const mock: MockApp = { session: true, requests: [], snapshots: { '': app }, command: async (name, args) => {
      const headers = { 'X-Caliper-Completed': String(++completed) };
      ++version;
      if (name === 'approval.decide') {
        approvals = [];
        decided.push({ id: args.approval, ...outcomes[decided.length] });
        return { body: { id: 'api-2', ok: true, result: args }, headers };
      }
      if (refused) return { body: { id: 'api-2', ok: false, error: refused }, headers };
      const id = `ap-${++cards}`;
      approvals = [{ id, command: name, who: 'Caliper Web', what: 'run.start · mnist.py', detail: 'Python: /opt/python3',
        body_lines: ['Python: /opt/python3', 'The app manages this Python.', 'Start mnist.py --steps 400.'] }];
      return { body: { id: 'api-2', ok: false, error: { code: 'command.needs_approval', message: 'It waits.', where: '', approval: id } }, headers };
    } };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    await drawn(page, 'f1');
    const sent = () => mock.requests.filter((r) => ['run.start', 'approval.decide'].includes(r.name)).map((r) => [r.name, r.args]);
    const state = async () => (await pageState(page)).page;
    const card = async () => (await state()).approvals.map((c: Json) => [c.id, c.state, c.message]);
    const click = async (name: string) => {
      await expect.poll(async () => (await state()).bars[name]).toBeDefined();
      const { x, y, w, h } = (await state()).bars[name];
      await page.mouse.click(x + w / 2, y + h / 2);
    };
    const start = ['run.start', { script: run.script, args: run.args }];
    const decide = (approval: string, decision: string) => ['approval.decide', { approval, decision }];

    await click('page:run');
    await expect.poll(card).toEqual([['ap-1', 'WAITING', '']]);
    await expect.poll(async () => (await state()).bars['approval:ap-1:approve']).toBeDefined();
    await page.screenshot({ path: shotPath(info, 'run-card') });
    // The start waits already, thus the control takes no press.
    await click('page:run');
    await click('approval:ap-1:approve');
    await expect.poll(card).toEqual([['ap-1', 'APPROVED', '']]);
    expect(sent()).toEqual([start, decide('ap-1', 'approve')]);
    await expect.poll(card).toEqual([]);

    // The reason of a refusal stays until the next press of the person.
    await click('page:run');
    await click('approval:ap-2:approve');
    await expect.poll(card).toEqual([['ap-2', 'CONFLICT', refusal.message]]);
    await expect.poll(async () => (await state()).bars['approval:ap-2']).toBeDefined();
    await page.screenshot({ path: shotPath(info, 'run-card-conflict') });
    await click('page:run');
    await expect.poll(card).toEqual([['ap-3', 'WAITING', '']]);
    await click('approval:ap-3:deny');
    await expect.poll(card).toEqual([['ap-3', 'DENIED', '']]);
    expect(sent().slice(2)).toEqual([start, decide('ap-2', 'approve'), start, decide('ap-3', 'deny')]);
    await expect.poll(card).toEqual([]);

    // A start that the app refuses at once has no card in the session. The page says why in the same place.
    refused = { code: 'run.script_refused', message: 'There is no script mnist.py.', where: 'args.script' };
    await click('page:run');
    await expect.poll(card).toEqual([['run.start', 'FAILED', refused.message]]);
  });

  test('a command of a control names its instrument, and the cover takes the clicks', async ({ page }) => {
    const other = 'digit_occlusion';
    const gain = { ...blueprint, control: [{ id: 'gain', kind: 'slider', title: 'Gain', bind: 'value', options: { min: 0, max: 1 } }] };
    const tabs = [...project.tabs, { id: other, name: 'Digit Occlusion' }];
    const answer = snapshot(instrument, gain, { ...project, tabs, frame: { ...running, controls: { gain: 0 } } });
    const loading = snapshot(other, blueprint, { ...project, tabs, frame_version: 'f2',
      frame: { ...running, panels: running.panels.slice(1) } });
    let app: Json = answer;
    const mock: MockApp = { session: true, requests: [], snapshots: { '': () => app },
      command: async (name, args) => {
        if (name === 'app.open_tab') app = args.id === other ? loading : answer;
        return { body: { id: 'api-2', ok: true, result: {} } };
      } };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    const { bars, controls } = (await drawn(page, 'f1')).page;
    const click = (rect: Json, share = 0.5) => page.mouse.click(rect.x + rect.w * share, rect.y + rect.h / 2);
    const sent = page.waitForRequest((request) => request.url().endsWith('/control.set'));
    await click(controls.gain.rect);
    expect((await sent).postDataJSON()).toMatchObject({ id: 'gain', instrument });

    // The control stays below the cover until the other instrument is complete.
    await click(bars[`tab:${other}`]);
    await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.covered);
    await click(controls.gain.rect, 0.9);
    await click(bars[`tab:${instrument}`]);
    await drawn(page, 'f1');
    const values = mock.requests.filter((r) => r.name === 'control.set').map((r) => r.args.value);
    expect(Math.max(...values)).toBeLessThan(0.7);
  });

  test('the question about unsaved changes takes one answer, and the tabs wait for it', async ({ page }, info) => {
    const other = 'digit_occlusion';
    const tabs = [...project.tabs, { id: other, name: 'Digit Occlusion' }];
    let completed = 0;
    let version = 0;
    let save: Json | undefined;
    const app = () => {
      const answer = snapshot(instrument, blueprint, { ...project, tabs, tabs_version: `t${version}`, frame: running,
        ...(save && { save, tabs_busy: true }) });
      answer.result.completed = completed;
      return answer;
    };
    const ask = (question?: Json) => {
      save = question;
      ++version;
    };
    const asking = { id: '7', name: 'Class Separation', state: 'asking' };
    let hold: Promise<void> | undefined;
    const mock: MockApp = { session: true, requests: [], snapshots: { '': app }, command: async (name, args) => {
      if (name === 'app.open_tab') ask(asking);
      if (name === 'app.decide_save') await hold;
      if (args.decision === 'save') ask({ ...asking, state: 'naming' });
      if (args.decision === 'cancel') ask();
      return { body: { id: 'api-2', ok: true, result: {} }, headers: { 'X-Caliper-Completed': String(++completed) } };
    } };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    await drawn(page, 'f1');
    const presses = () => mock.requests.filter((r) => r.name.startsWith('app.')).map((r) => [r.name, r.args]);
    const bars = async () => (await pageState(page)).page.bars;
    const click = async (name: string) => {
      const { x, y, w, h } = (await bars())[name];
      await page.mouse.click(x + w / 2, y + h / 2);
    };
    const open = ['app.open_tab', { id: other }];
    const decide = (decision: string) => ['app.decide_save', { question: '7', decision }];

    await click(`tab:${other}`);
    await saveQuestion(page, 'asking');
    await page.screenshot({ path: shotPath(info, 'save-question') });

    // The buttons are dim while the answer is on its way, thus a second press sends nothing.
    let release = () => {};
    hold = new Promise((next) => { release = next; });
    await click('save:cancel');
    await expect.poll(presses).toEqual([open, decide('cancel')]);
    await click('save:dont-save');
    await page.keyboard.press('Enter');
    release();
    await saveQuestion(page);
    expect(presses()).toEqual([open, decide('cancel')]);

    // Escape cancels and Enter saves, as in the app window.
    await click(`tab:${other}`);
    await saveQuestion(page, 'asking');
    await page.keyboard.press('Escape');
    await saveQuestion(page);
    await click(`tab:${other}`);
    await saveQuestion(page, 'asking');
    await page.keyboard.press('Enter');
    await expect.poll(presses).toEqual([open, decide('cancel'), open, decide('cancel'), open, decide('save')]);

    // The app window asks for the name, thus the page has no button until the question ends.
    await saveQuestion(page, 'naming');
    expect((await bars())['save:save']).toBeUndefined();
    await page.screenshot({ path: shotPath(info, 'save-question-name') });
    await click(`tab:${other}`);
    ask();
    await saveQuestion(page);
    expect(presses().length).toBe(6);
    await click(`tab:${other}`);
    await expect.poll(() => presses().length).toBe(7);
  });

  test('the question takes an answer when its snapshot comes before the answer of the tab press', async ({ page }) => {
    const other = 'digit_occlusion';
    const tabs = [...project.tabs, { id: other, name: 'Digit Occlusion' }];
    let completed = 0;
    let release = () => {};
    const hold = new Promise<void>((next) => { release = next; });
    // The app publishes nothing after the question, thus the page gets no other snapshot.
    const quiet = new Promise<void>(() => {});
    const mock: MockApp = { session: true, requests: [], snapshots: { '': async (args) => {
      if (args.known_completed === 1) await quiet;
      const answer = snapshot(instrument, blueprint, { ...project, tabs, tabs_version: `t${completed}`, frame: running,
        ...(completed && { save: { id: '7', name: 'Class Separation', state: 'asking' }, tabs_busy: true }) });
      answer.result.completed = completed;
      return answer;
    } }, command: async (name) => {
      if (name === 'app.open_tab') {
        ++completed;
        await hold;
      }
      return { body: { id: 'api-2', ok: true, result: {} }, headers: { 'X-Caliper-Completed': String(completed) } };
    } };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    const click = async (name: string) => {
      const { x, y, w, h } = (await pageState(page)).page.bars[name];
      await page.mouse.click(x + w / 2, y + h / 2);
    };

    await drawn(page, 'f1');
    await click(`tab:${other}`);
    await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.saveQuestion);
    expect((await pageState(page)).page.saveQuestion.asking).toBe(false);
    release();
    await saveQuestion(page, 'asking');
    const decided = page.waitForRequest((request) => request.url().endsWith('/app.decide_save'));
    await click('save:cancel');
    expect((await decided).postDataJSON()).toEqual({ question: '7', decision: 'cancel' });
  });

  test('the page state has the question and the buttons of the same draw', async ({ page }) => {
    const other = 'digit_occlusion';
    const tabs = [...project.tabs, { id: other, name: 'Digit Occlusion' }];
    let completed = 0;
    let state = 'asking';
    let answer = () => {};
    const named = new Promise<void>((next) => { answer = next; });
    const quiet = new Promise<void>(() => {});
    const mock: MockApp = { session: true, requests: [], snapshots: { '': async (args) => {
      if (args.known_completed === 1) await named;
      if (args.known_completed === 2) await quiet;
      const shown = snapshot(instrument, blueprint, { ...project, tabs, tabs_version: `t${completed}`, frame: running,
        ...(completed && { save: { id: '7', name: 'Class Separation', state }, tabs_busy: true }) });
      shown.result.completed = completed;
      return shown;
    } }, command: async () => ({ body: { id: 'api-2', ok: true, result: {} }, headers: { 'X-Caliper-Completed': String(++completed) } }) };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    const tab = (await drawn(page, 'f1')).page.bars[`tab:${other}`];
    await page.mouse.click(tab.x + tab.w / 2, tab.y + tab.h / 2);
    await saveQuestion(page, 'asking');

    await expect.poll(() => mock.requests.some((r) => r.name === 'page.snapshot' && r.args.known_completed === 1)).toBe(true);
    const draw = await holdDraws(page);
    [completed, state] = [2, 'naming'];
    const before = await undrawnState(page, answer);
    expect(before.page.saveQuestion).toMatchObject({ asking: true, naming: false });
    expect(before.page.bars['save:save']).toBeDefined();

    await draw();
    await saveQuestion(page, 'naming');
    expect((await pageState(page)).page.bars['save:save']).toBeUndefined();
  });

  test('the page state has the instrument of the last draw until the next draw', async ({ page }) => {
    const other = 'digit_occlusion';
    const tabs = [...project.tabs, { id: other, name: 'Digit Occlusion' }];
    let shown = instrument;
    let answer = () => {};
    const opened = new Promise<void>((next) => { answer = next; });
    const mock: MockApp = { session: true, requests: [], snapshots: { '': async (args) => {
      if (args.known_frame) await opened;
      return snapshot(shown, blueprint, { ...project, tabs, frame: running });
    } } };
    await mockApp(page, mock);
    await openBlueprint(page, instrument);
    await drawn(page, 'f1');
    await expect.poll(() => mock.requests.some((r) => r.name === 'page.snapshot' && r.args.known_frame)).toBe(true);

    const draw = await holdDraws(page);
    shown = other;
    const before = await undrawnState(page, answer);
    expect(before.instrument).toBe(other);
    expect(before.page).toMatchObject({ instrument, covered: false });

    await draw();
    await expect.poll(async () => (await pageState(page)).page).toMatchObject({ instrument: other, covered: false });
  });
});
