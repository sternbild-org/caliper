// The pen of the browser page. The pad of Stroke Evidence paints the input of the person at once and sends it with
// stroke.input. Then it shows the ink of the app window in its place.
import { expect, test, type Page } from '@playwright/test';
import fs from 'node:fs';
import path from 'node:path';
import {
  blueprintPanel, canvasPixels, f32, mockApp, openBlueprint, pageState, panelData, snapshot, type Json, type MockApp,
} from './blueprint-mock.js';
import { REPO, shotPath } from '../../tests/support/browser/util.js';

const instrument = 'stroke_evidence';
const pieces = path.join(REPO, 'examples', 'mnist', 'pieces', 'digit_draw_pad');
const [version] = fs.readdirSync(pieces);
const read = (file: string) => fs.readFileSync(path.join(pieces, version, file), 'utf8');
const pad = { name: 'digit_draw_pad', version: Number(version), manifest: read('piece.toml'), files: { 'ui.luau': read('ui.luau') } };
// The pad reads the result of the model from these sources. The model has no result here.
const results = { eval_input: 'live:eval.single.input', eval_probs: 'live:eval.single.probs', eval_result: 'live:eval.single.classification' };
const blueprint = {
  caliper_blueprint: 4,
  instrument: { title: 'Stroke Evidence' },
  source: Object.entries(results).map(([id, catalog]) => ({ id, catalog })),
  panel: [blueprintPanel('draw_pad', 'ui', 'Digit Canvas', { bind: Object.fromEntries(Object.keys(results).map((id) => [id, id])) })],
  program: [{ id: 'draw_pad_ui', panel: 'draw_pad', piece: {
    from: 'workspace', name: pad.name, version: pad.version, hash: /^hash = "(.*)"$/m.exec(pad.manifest)![1],
  } }],
};

interface Ink { cells: number[]; writable: boolean; taken: Json }

// The app window of the mock paints nothing itself. Each test says which ink it has and what it took from the page.
function penApp() {
  const ink: Ink = { cells: Array(784).fill(0), writable: true, taken: {} };
  let inkVersion = 1;
  let completed = 0;
  let refuse = false;
  let cards = 0, card = false;
  const sent: Json[] = [];
  const mock: MockApp = { session: true, requests: [], snapshots: { '': (args) => {
    const known = args.known_ink === `i${inkVersion}`;
    const answer = snapshot(instrument, blueprint, {
      blueprint: { text: JSON.stringify(blueprint), pieces: [pad] },
      tabs_version: `t${cards}`, workspace: 'digits', tabs: [{ id: instrument, name: 'Stroke Evidence' }], decided: [],
      approvals: card ? [{ id: 'ap-1', command: 'run.start', who: 'Caliper Web', what: 'run.start · mnist.py',
        detail: 'Python: /opt/python3', body_lines: ['Python: /opt/python3', 'Start mnist.py --steps 400.'] }] : [],
      ink_version: `i${inkVersion}`,
      ...(!known && { ink: { panel: 'draw_pad', pixels: f32(ink.cells, [28, 28]), writable: ink.writable, updating: false,
        missing: false, connected: true, taken: ink.taken } }),
      frame: { panels: [panelData('draw_pad', 'ui', [], { sources: Object.entries(results).map(([slot, source]) =>
        ({ source, slot, state: 'unavailable', on_demand: true })) })], app_evaluates: true, workspace_generation: 'a' },
    });
    answer.result.completed = completed;
    return answer;
  } }, command: async (name, args) => {
    if (name === 'stroke.input') sent.push(args);
    const body = refuse
      ? { id: 'api-2', ok: false, error: { code: 'stroke.no_pad', message: 'The app window does not show the pad.', where: 'panel' } }
      : { id: 'api-2', ok: true, result: {} };
    return { body, headers: { 'X-Caliper-Completed': String(++completed) } };
  } };
  return { mock, sent, version: () => `i${inkVersion}`, refuse: (on: boolean) => { refuse = on; },
    review: (on: boolean) => { card = on; ++cards; },
    show: (change: Partial<Ink>) => { Object.assign(ink, change); ++inkVersion; } };
}

async function openPad(page: Page) {
  await openBlueprint(page, instrument);
  const shown = await page.waitForFunction(() => {
    const state = (window as any).caliperBlueprint?.debugState().page;
    const ui = state?.uiPieces?.draw_pad;
    if (ui?.errorCard) throw new Error(ui.message);
    const at = (label: string) => ui?.widgets.find((widget: Json) => widget.label === label)?.rect;
    return !state?.covered && ui?.published && at('Clear') && { panel: state.panels.draw_pad.contentRect, clear: at('Clear'), three: at('3') };
  });
  const { panel, clear, three } = await shown.jsonValue() as { panel: Json; clear: number[]; three: number[] };
  // The pad is between the prediction and the buttons, in the middle of the panel.
  const middle = { x: panel.x + panel.w / 2, y: (panel.y + 46 + clear[1]) / 2 };
  const press = ([x, y, w, h]: number[]) => page.mouse.click(x + w / 2, y + h / 2);
  return { middle, clear: () => press(clear), three: () => press(three) };
}

const points = (sent: Json[], gesture: number) =>
  sent.filter((input) => input.gesture === gesture && input.action === 'ink').flatMap((input) => input.points as number[][]);

test.describe('Page Pen', () => {
  test.beforeEach(({}, info) => test.skip(info.project.name !== 'swiftshader', 'requires the WebGPU module'));

  test('the pad paints a stroke before the app window has it, and then shows the ink of the app window', async ({ page }, info) => {
    const app = penApp();
    await mockApp(page, app.mock);
    const { middle, clear, three } = await openPad(page);
    // Two places beside the grid lines and away from the ring of the brush: one on the stroke, one that only the app window inks.
    const color = async ({ x, y }: { x: number; y: number }) =>
      (await canvasPixels(page)).at(Math.round(x), Math.round(y)).slice(0, 3).join();
    const [onStroke, other] = [{ x: middle.x + 5, y: middle.y + 5 }, { x: middle.x - 125, y: middle.y - 95 }];
    const paper = await color(onStroke);
    const stroke = async () => {
      await page.mouse.move(middle.x - 60, middle.y + 5);
      await page.mouse.down();
      await page.mouse.move(middle.x + 80, middle.y + 5, { steps: 8 });
    };
    const inked = (place: { x: number; y: number }, yes: boolean) =>
      expect.poll(async () => await color(place) !== paper).toBe(yes);

    // The ink of the app window stays empty, thus the page shows its own input.
    await stroke();
    await inked(onStroke, true);
    await page.mouse.up();
    await expect.poll(() => app.sent.at(-1)?.action).toBe('release');
    const first = points(app.sent, 1);
    expect(first.length).toBeGreaterThan(1);
    expect(new Set(app.sent.map((input) => [input.window, input.panel, input.gesture].join())).size).toBe(1);
    expect(first.every(([x, y]) => x > 0 && x < 28 && y > 13 && y < 16)).toBe(true);
    expect(first.at(-1)![0]).toBeGreaterThan(first[0][0] + 5);
    await inked(onStroke, true);
    await page.screenshot({ path: shotPath(info, 'pen-own-input') });

    // The app window took the stroke, and another window drew the upper part. The page shows exactly that ink.
    const window = app.sent[0].window;
    const taken = { [window]: { gesture: 1, points: first.length, open: false } };
    app.show({ cells: Array.from({ length: 784 }, (_, i) => (i < 28 * 8 ? 1 : 0)), taken });
    await inked(other, true);
    await inked(onStroke, false);

    // Escape removes the stroke of the page and keeps the ink of the app window.
    await stroke();
    await inked(onStroke, true);
    await page.keyboard.press('Escape');
    await inked(onStroke, false);
    await page.mouse.up();
    await inked(other, true);
    await expect.poll(() => app.sent.at(-1)).toMatchObject({ gesture: 2, action: 'cancel' });
    app.show({ taken: { [window]: { gesture: 2, points: 0, open: false } } });

    // A stamp and Clear show at once also.
    await three();
    await inked(other, false);
    await expect.poll(() => app.sent.at(-1)).toMatchObject({ gesture: 3, action: 'stamp', digit: 3 });
    await clear();
    await expect.poll(() => app.sent.at(-1)).toMatchObject({ gesture: 4, action: 'clear' });
    app.show({ cells: Array(784).fill(0), taken: { [window]: { gesture: 4, points: 0, open: false } } });
    await inked(onStroke, false);

    // The app refuses the input, thus the page does not keep it.
    app.refuse(true);
    await stroke();
    await page.mouse.up();
    await expect.poll(() => points(app.sent, 5).length).toBeGreaterThan(0);
    await inked(onStroke, false);
    app.refuse(false);

    // The pad of the app window takes no ink, thus the pad of the page takes none.
    const before = app.sent.length;
    app.show({ writable: false });
    await expect.poll(() => app.mock.requests.at(-1)?.args.known_ink).toBe(app.version());
    await stroke();
    await page.mouse.up();
    await three();
    expect(app.sent.length).toBe(before);
  });

  test('a review card opens and closes during a stroke, and the stroke has only the points of the pointer', async ({ page }) => {
    const app = penApp();
    await mockApp(page, app.mock);
    await page.setViewportSize({ width: 900, height: 700 });
    const { middle } = await openPad(page);
    const height = async () => (await pageState(page)).page.panels.draw_pad.contentRect.h as number;
    const full = await height();
    const drawn = () => points(app.sent, 1);
    // Each move goes 40 pixels to the right on one line of the screen. The pad gets the pointer in whole
    // units of the page, thus a point can be a small part of a cell beside the even steps.
    const move = async (steps: number) => {
      await page.mouse.move(middle.x - 60 + 40 * steps, middle.y);
      if (steps < 2) return;
      await expect.poll(() => drawn().length).toBeGreaterThan(steps);
      expect(drawn().at(-1)![0]).toBeCloseTo(drawn()[0][0] + steps * step(), 0);
    };
    const step = () => drawn()[1][0] - drawn()[0][0];
    await move(0);
    await page.mouse.down();
    await expect.poll(() => drawn().length).toBe(1);
    await move(1);
    await expect.poll(() => drawn().length).toBe(2);
    app.review(true);
    await expect.poll(height).toBeLessThan(full);
    await move(2);
    app.review(false);
    await expect.poll(height).toBe(full);
    await move(3);
    await page.mouse.up();
    await expect.poll(() => app.sent.at(-1)?.action).toBe('release');
    expect(drawn().length).toBe(4);
    expect(new Set(drawn().map(([, y]) => y)).size).toBe(1);
  });
});
