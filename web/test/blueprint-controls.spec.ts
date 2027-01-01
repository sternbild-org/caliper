// Checks blueprint control state and local values in the browser.
import { test, expect } from '@playwright/test';
import {
  PAGE_CANVAS, blueprintPanel, clickCanvas, columnSlot, mockApp, openBlueprint, pageState, panelData, settled, snapshot,
  type Json, type MockApp,
} from './blueprint-mock.js';

test.beforeEach(({}, info) => test.skip(info.project.name !== 'swiftshader', 'the production page uses the software WebGPU adapter here'));

test('disabled controls send no writes during a run or a pause', async ({ page }) => {
  const controls = [
    { id: 'clamp', kind: 'button', title: 'Apply Clamp', bind: 'action:apply_clamp' },
    { id: 'reset', kind: 'button', title: 'Feature Reset', bind: 'action:reset' },
    { id: 'generate', kind: 'button', title: 'Token Generation', bind: 'action:generate' },
    { id: 'pause', kind: 'button', title: 'Pause', bind: 'run:pause' },
  ];
  const blueprint = {
    caliper_blueprint: 4, instrument: { title: 'Button Controls' },
    control: controls, layout: { split: 'vertical', children: controls.map((c) => c.id) },
  };
  let runState = 'running';
  let version = 'f1';
  const app: MockApp = { snapshots: { buttons: (args) => snapshot('buttons', blueprint, {
    ...(args.known_blueprint === 'b1' ? { blueprint: undefined } : {}),
    frame_version: version,
    frame: args.known_frame === version ? undefined : { run_state: {
      attached: true, script: 'fixture.py', control: true, why_not: '', state: runState, step: 10, params: [],
      actions: controls.slice(0, 3).map((c) => ({ name: c.bind.slice(7), help: '', running: false, queued: false })),
    } },
  }) }, requests: [] };
  await mockApp(page, app);
  await openBlueprint(page, 'buttons');
  const facts = () => pageState(page).then((s) => s.page.controls);
  for (const state of ['running', 'paused']) {
    runState = state;
    version = state === 'running' ? 'f1' : 'f2';
    await expect.poll(async () => (await facts())?.pause?.text).toBe(state === 'running' ? 'Pause' : 'Resume');
    for (const { id } of controls) {
      const control = (await facts())[id];
      expect(control.enabled).toBe(false);
      await clickCanvas(page, control.rect);
    }
  }
  await page.waitForRequest(request => request.url().endsWith('/page.snapshot'));
  expect(app.requests.every((r) => r.name === 'page.snapshot' || r.name.startsWith('GET '))).toBe(true);
});

test('a series reads table:signal and bound text reflects local state', async ({ page }) => {
  const blueprint = {
    caliper_blueprint: 4,
    instrument: { title: 'Signal Gain Explorer' },
    source: [{ id: 'signal', catalog: 'table:signal' }],
    state: [
      { id: 'gain', title: 'Gain', type: 'number', default: 1.5, min: 1.5, max: 2.75 },
      { id: 'boost_clicks', title: 'Boost Clicks', type: 'integer', default: 0, min: 0, max: 4 },
    ],
    panel: [
      { id: 'signal_plot', primitive: 'series', title: 'Signal', bind: { x: 'signal.step', y: 'signal.raw' } },
      { id: 'summary', primitive: 'text', title: 'Shared State', bind: { value: 'signal.raw' }, options: {
        format: 'Latest {value:.3f}  |  Gain {gain:.2f}  |  Boosts {boosts:d}',
        fields: { gain: { state: 'gain' }, boosts: { state: 'boost_clicks' } },
      } },
    ],
    control: [
      { id: 'gain_slider', kind: 'slider', title: 'Gain', bind: 'state:gain', options: { min: 1.5, max: 2.75, step: 1.25 } },
      { id: 'boost_slider', kind: 'slider', title: 'Boosts', bind: 'state:boost_clicks', options: { min: 0, max: 4, step: 4 } },
    ],
    layout: { split: 'vertical', children: ['signal_plot', 'summary', 'gain_slider', 'boost_slider'] },
  };
  const raw = columnSlot('y', 'signal.raw', 'DOUBLE', [0.05, 0.24, -0.3, 0.7452]);
  const panels = [
    panelData('signal_plot', 'series', [columnSlot('x', 'signal.step', 'BIGINT', [1, 2, 3, 4]), raw]),
    panelData('summary', 'text', [{ ...raw, slot: 'value' }]),
  ];
  let version = 'f1';
  const app: MockApp = { snapshots: { signal: (args) => snapshot('signal', blueprint, {
    ...(args.known_blueprint === 'b1' ? { blueprint: undefined } : {}),
    frame_version: version,
    frame: args.known_frame === version ? undefined : { panels, states: { gain: 1.5, boost_clicks: 0 } },
  }) }, requests: [] };
  await mockApp(page, app);
  await page.setViewportSize({ width: 960, height: 480 });
  await openBlueprint(page, 'signal');
  const s = await settled(page, 2);
  await expect(page.locator(PAGE_CANVAS)).toHaveCount(1);
  expect(s.page.panels.signal_plot).toMatchObject({ state: null, info: '4 steps  last 0.7452' });
  expect(s.page.panels.summary.text).toBe('Latest 0.745  |  Gain 1.50  |  Boosts 0');

  const canvas = page.locator(PAGE_CANVAS);
  const setHigh = ({ x, y, w, h }: Json) =>
    canvas.click({ position: { x: x + 0.95 * w, y: y + h / 2 } });
  await setHigh(s.page.controls.gain_slider.rect);
  await setHigh(s.page.controls.boost_slider.rect);
  const summary = async () => (await pageState(page)).page.panels.summary.text;
  await expect.poll(summary).toBe('Latest 0.745  |  Gain 2.75  |  Boosts 4');
  version = 'f2';
  await expect.poll(async () => (await pageState(page)).page.frameVersion).toBe('f2');
  expect(await summary()).toBe('Latest 0.745  |  Gain 2.75  |  Boosts 4');
  expect(app.requests.filter((r) => !r.name.startsWith('GET ')).every((r) => r.name === 'page.snapshot')).toBe(true);
});

test('the state report shows a bound table column', async ({ page }) => {
  const blueprint = {
    caliper_blueprint: 4,
    instrument: { title: 'Metric Score' },
    source: [{ id: 'metrics', catalog: 'table:metrics' }],
    panel: [blueprintPanel('summary', 'text', 'Score', {
      options: { format: 'Score {score:d}', fields: { score: 'metrics.score' } },
    })],
    layout: 'summary',
  };
  const panels = [panelData('summary', 'text', [], { text_columns: { 'metrics.score': 42 } })];
  await mockApp(page, {
    snapshots: { score: snapshot('score', blueprint, { frame: { panels } }) },
    requests: [],
  });
  await openBlueprint(page, 'score');
  const s = await settled(page, 1);
  expect(s.page.panels.summary.text).toBe('Score 42');
});
