// The blueprint page end to end against the real app: `caliper --hidden --api
// --api-port 0 --workspace <tmp>` with a command script that imports a small
// Parquet file and a small safetensors file, runs their loaders, builds the
// dashboard of src/core/blueprint/tests/fixtures/dashboard.blueprint.toml and saves
// it as an instrument; then headless Chromium opens the blueprint page from the
// app's blueprint_url (the API file) and the test checks that the three panels drew
// and that the page's link opens nothing else. The other two cases open the link of
// Open in browser, which the app writes to the file of CALIPER_TEST_OPEN_URL. The
// last one answers the question about a new instrument in the page of the person.
// The steps of the app window come from CALIPER_TEST_BLUEPRINT_UI.
//
// A case waits for a line of the app, and then it reads the file that the app closed
// before that line. A file watch can lose a file that comes before the watch starts.
//
// It needs the built app in CALIPER_BIN and a Python with pyarrow in
// CALIPER_PYTHON (for the Parquet file), and is skipped without them. With
// CALIPER_BLUEPRINT_E2E_DATA naming a folder that holds run42_metrics.parquet and
// attn.safetensors, it imports those instead; with CALIPER_SHOTS it saves the
// page at 2560x1440 and 1440x900 there as web-dashboard-<size>.png. The app runs
// with CALIPER_AGENT_OFFLINE=1, its own CALIPER_DATA_DIR and a hidden window,
// and is stopped by the pid the test started.

import { test, expect } from '@playwright/test';
import { execFileSync, spawn, type ChildProcess } from 'node:child_process';
import { randomBytes } from 'node:crypto';
import { EventEmitter } from 'node:events';
import fs from 'node:fs';
import path from 'node:path';
import { createInterface } from 'node:readline';
import {
  CALIPER_AGENT_OFFLINE,
  CALIPER_COMMAND_RESULTS,
  CALIPER_COMMAND_SCRIPT,
  CALIPER_DATA_DIR,
  CALIPER_TEST_BLUEPRINT_UI,
  CALIPER_TEST_OPEN_URL,
  CALIPER_WINDOW_SIZE,
} from '../../sdk/js/env.gen.js';
import { PAGE_CANVAS, pageState, readStateFromStart, saveQuestion, settled, shownPanels, type Json } from './blueprint-mock.js';
import { inUnits } from './page-units.js';
import { REPO, WEB } from '../../tests/support/browser/util.js';

const BIN = process.env.CALIPER_BIN ?? '';
const PYTHON = process.env.CALIPER_PYTHON ?? path.join(REPO, '.venv', 'bin', 'python');
const DATA = process.env.CALIPER_BLUEPRINT_E2E_DATA ?? '';
const SHOTS = process.env.CALIPER_SHOTS ?? '';

test.beforeEach(({}, info) => {
  test.skip(info.project.name !== 'swiftshader', 'the production page uses the software WebGPU adapter here');
  test.skip(!BIN || !fs.existsSync(BIN), 'needs the built app in CALIPER_BIN');
  test.skip(!DATA && !fs.existsSync(PYTHON), 'needs a Python with pyarrow in CALIPER_PYTHON');
});

/** Writes the small data files: 200 steps of metrics as Parquet, and weights [2, 3, 8, 8] with a diagonal in every head. */
function writeData(dir: string): void {
  fs.mkdirSync(dir, { recursive: true });
  execFileSync(PYTHON, ['-I', '-c', [
    'import math, sys, pyarrow as pa, pyarrow.parquet as pq',
    'n = 200',
    'pq.write_table(pa.table({"step": pa.array(range(n), pa.int64()),',
    '  "loss": pa.array([0.1 + 2.0 * math.exp(-i / 50.0) for i in range(n)], pa.float64()),',
    '  "accuracy": pa.array([0.1 + 0.8 * (1 - math.exp(-i / 40.0)) for i in range(n)], pa.float64())}), sys.argv[1])',
  ].join('\n'), path.join(dir, 'run42_metrics.parquet')]);
  const w = new Float32Array(2 * 3 * 8 * 8);
  for (let l = 0; l < 2; l++) for (let h = 0; h < 3; h++) for (let q = 0; q < 8; q++) w[((l * 3 + h) * 8 + q) * 8 + q] = 1 + h;
  let header = JSON.stringify({ weights: { dtype: 'F32', shape: [2, 3, 8, 8], data_offsets: [0, w.byteLength] } });
  while (header.length % 8) header += ' ';
  const len = Buffer.alloc(8);
  len.writeBigUInt64LE(BigInt(header.length));
  fs.writeFileSync(path.join(dir, 'attn.safetensors'), Buffer.concat([len, Buffer.from(header), Buffer.from(w.buffer)]));
}

/** After one of these lines the app does not do what a case waits for. */
const REFUSAL = /^\[(ui\] stopped|api\] not started|session\] workspace not opened): /;

/** The hidden app of a case, and the waits of the case for the app and for its page. */
class App {
  /** The lines that the app wrote. Its output goes into messages of the test, thus the token comes from a file. */
  readonly log: string[] = [];
  blueprintUrl = '';
  private readonly lines = new EventEmitter();
  private readonly exited: Promise<void>;
  private readonly ended: Promise<never>;

  constructor(readonly proc: ChildProcess) {
    this.exited = new Promise((resolve) => { proc.once('exit', () => resolve()); });
    this.ended = new Promise((_, reject) => {
      const end = (why: string) => reject(new Error(`${why}\n${this.log.join('\n')}`));
      proc.once('exit', (code, signal) => end(`the app exited with ${code ?? signal}`));
      for (const input of [proc.stdout!, proc.stderr!]) {
        createInterface({ input }).on('line', (line) => {
          this.log.push(line);
          this.lines.emit('line');
          if (REFUSAL.test(line)) end(line);
        });
      }
    });
    this.ended.catch(() => {});   // The waits report it.
  }

  /**
   * Waits for the answer. The name goes to the output of the test first, thus the log of a job that stands shows the wait.
   * The wait fails when the app exits or refuses, because the answer cannot come after that.
   */
  waits<T>(name: string, answer: Promise<T>): Promise<T> {
    console.log(`waits for ${name}`);
    return Promise.race([answer, this.ended]);
  }

  /** The n-th line of the app that matches. The log has each line from the start, thus the line can come before the call. */
  async prints(line: RegExp, n = 1): Promise<void> {
    while (this.log.filter((text) => line.test(text)).length < n)
      await new Promise<void>((resolve) => { this.lines.once('line', resolve); });
  }

  /** Stops the app. It can be gone already. */
  async stop(): Promise<void> {
    console.log('waits for the exit of the app');
    this.proc.kill('SIGTERM');
    await this.exited;
  }
}

/** Starts the app, and with `open` its window shows the saved instrument. */
async function startApp(root: string, env: Record<string, string> = {}, open = false): Promise<App> {
  const data = DATA || path.join(root, 'data');
  if (!DATA) writeData(data);
  const ws = path.join(root, 'workspace');
  const dataDir = path.join(root, 'app-data');
  fs.mkdirSync(dataDir, { recursive: true });
  const fixture = fs.readFileSync(path.join(REPO, 'src', 'core', 'blueprint', 'tests', 'fixtures', 'dashboard.blueprint.toml'), 'utf8');
  const script = [
    { name: 'data.import', args: { paths: [path.join(data, 'run42_metrics.parquet'), path.join(data, 'attn.safetensors')], run: true } },
    { name: 'blueprint.new', args: {} },
    { name: 'blueprint.set_text', args: { text: fixture } },
    { name: 'instrument.save', args: { id: 'run42-dashboard', overwrite: true } },
    ...(open ? [{ name: 'instrument.open', args: { id: 'run42-dashboard' } }] : []),
  ];
  fs.writeFileSync(path.join(root, 'build.jsonl'), script.map((l) => `${JSON.stringify(l)}\n`).join(''));
  const results = path.join(root, 'results.jsonl');
  const tokenFile = path.join(root, 'api-token');
  fs.writeFileSync(tokenFile, `${randomBytes(24).toString('base64url')}\n`, { mode: 0o600 });
  const app = new App(spawn(BIN, ['--hidden', '--api', '--api-port', '0', '--api-token-file', tokenFile, '--workspace', ws], {
    env: {
      ...process.env,
      [CALIPER_AGENT_OFFLINE]: '1',
      [CALIPER_DATA_DIR]: dataDir,
      [CALIPER_WINDOW_SIZE]: '1280x800',
      [CALIPER_COMMAND_SCRIPT]: path.join(root, 'build.jsonl'),
      [CALIPER_COMMAND_RESULTS]: results,
      ...env,
    },
    stdio: ['ignore', 'pipe', 'pipe'],
  }));
  try {
    await app.waits('the API file', app.prints(/^\[api\] Instruments in a browser: /));
    app.blueprintUrl = JSON.parse(fs.readFileSync(path.join(dataDir, 'api.json'), 'utf8')).blueprint_url;
    expect(/^http:\/\/127\.0\.0\.1:\d+\/v0\/blueprint\?token=[A-Za-z0-9_-]{22,}$/.test(app.blueprintUrl)).toBe(true);
    await app.waits('the end of the command script', app.prints(/^\[session\] script done: /));
    const lines = fs.readFileSync(results, 'utf8').trim().split('\n').map((l) => JSON.parse(l));
    expect(lines.at(-1), JSON.stringify(lines)).toMatchObject({ done: true, commands: script.length, failed: 0 });
    return app;
  } catch (error) {
    await app.stop();
    throw error;
  }
}

/** The link of Open in browser. The app closes the file before it reports the press. */
async function openedLink(app: App, file: string): Promise<string> {
  await app.waits('the press of Open in browser', app.prints(/^\[ui\] pressed page:browser$/));
  return fs.readFileSync(file, 'utf8').trim();
}

function emptyRoot(name: string): string {
  const root = path.join(WEB, 'test-results', `${name}-${process.pid}`);
  fs.rmSync(root, { recursive: true, force: true });
  fs.mkdirSync(root, { recursive: true });
  return root;
}

test('a saved instrument opens in the browser from the running app', async ({ page }) => {
  const root = emptyRoot('blueprint-e2e');
  const app = await startApp(root);
  try {
    const errors: string[] = [];
    page.on('pageerror', (e) => errors.push(e.message));
    await page.setViewportSize({ width: 1440, height: 900 });
    await readStateFromStart(page);
    await app.waits('the page', page.goto(`${app.blueprintUrl}&instrument=run42-dashboard`));
    const s = await app.waits('a draw of the three panels', settled(page, 3));
    expect(s.status).toBe('connected');
    expect(s.title).toBe('Run 42');
    await app.waits('the title of the browser tab', expect(page).toHaveTitle('Run 42 · Caliper Web'));
    await app.waits('one canvas', expect(page.locator(PAGE_CANVAS)).toHaveCount(1));
    const panels = shownPanels(s);
    expect(panels.map((p) => [p.id, p.primitive, p.state])).toEqual([
      ['curves', 'series', null], ['attention', 'heatmap', null], ['rows', 'table', null],
    ]);
    expect(panels[0].title).toBe('Loss and accuracy');
    expect(panels[2].title).toBe('run42_metrics');
    const { area: [, top, w, areaHeight], layout } = inUnits(s.page);
    // blueprint_layout.cpp rounds the edges of the area to whole units.
    const h = Math.round(top + areaHeight) - top;
    const half = Math.round((w - 1) / 2), split = Math.round((h - 1) * 0.65);
    expect(w * s.page.unit).toBeCloseTo(1440);
    expect(layout.map((p: Json) => p.rect)).toEqual([
      { x: 0, y: 0, w: half, h: split }, { x: half + 1, y: 0, w: w - half - 1, h: split },
      { x: 0, y: split + 1, w, h: h - split - 1 },
    ]);
    if (!DATA) {
      expect(panels[0].info).toBe('200 steps  2 lines');
      expect(panels[1].info).toBe('8×8  0 … 1');
      expect(panels[2].info).toBe('200 rows');
    }
    expect(s.panelCount).toBe(3);
    // The page's token opens nothing beyond the page and its reads.
    const token = new URL(app.blueprintUrl).searchParams.get('token')!;
    const base = new URL(app.blueprintUrl).origin;
    const info = await app.waits('the refusal of /v0/info', page.evaluate(async ([base, token]) =>
      (await fetch(`${base}/v0/info`, { headers: { Authorization: `Bearer ${token}` } })).status, [base, token]));
    expect(info).toBe(403);
    const removed = await app.waits('the refusal of panel.remove', page.evaluate(async ([base, token]) => {
      const r = await fetch(`${base}/v0/commands/panel.remove`, { method: 'POST', body: '{"id":"rows"}',
        headers: { Authorization: `Bearer ${token}`, 'Content-Type': 'application/json' } });
      return r.status;
    }, [base, token]));
    expect(removed).toBe(403);
    if (SHOTS) {
      fs.mkdirSync(SHOTS, { recursive: true });
      for (const [w, h] of [[2560, 1440], [1440, 900]]) {
        await page.setViewportSize({ width: w, height: h });
        await app.waits('the size of the canvas',
          expect.poll(() => page.locator(PAGE_CANVAS).boundingBox()).toMatchObject({ x: 0, y: 0, width: w, height: h }));
        await app.waits('the area of the instrument', expect.poll(async () => (await pageState(page)).page.area[2]).toBeCloseTo(w));
        await app.waits('a draw of the three panels', settled(page, 3));
        await page.screenshot({ path: path.join(SHOTS, `web-dashboard-${w}x${h}.png`) });
      }
    }
    expect(errors).toEqual([]);
    expect(shownPanels(await pageState(page)).map((p) => p.state)).toEqual([null, null, null]);
  } finally {
    await app.stop();
  }
  expect(app.proc.exitCode, app.log.join('\n')).toBe(0);
  fs.rmSync(root, { recursive: true, force: true });
});

test('a reload of the page of Open in browser says that the access ended and how to open the page again', async ({ page }) => {
  const root = emptyRoot('blueprint-e2e-reload');
  const linkFile = path.join(root, 'link');
  const app = await startApp(root, {
    [CALIPER_TEST_BLUEPRINT_UI]: 'patience event; page blueprint; tab ready run42-dashboard; press page:browser',
    [CALIPER_TEST_OPEN_URL]: linkFile,
    [CALIPER_WINDOW_SIZE]: '1440x900',   // the full page bar shows Open in browser outside the Actions menu
  }, true);
  try {
    const link = await openedLink(app, linkFile);
    const served = (await app.waits('the page', page.goto(link)))!;
    expect(served.status()).toBe(200);
    const file = await served.text();
    await app.waits('a draw of the three panels', settled(page, 3));
    expect(new URL(page.url()).searchParams.has('token')).toBe(false);
    const refused = (await app.waits('the page after the reload', page.reload()))!;
    expect(refused.status()).toBe(401);
    expect(refused.headers()['content-type']).toBe('text/html; charset=utf-8');
    await app.waits('the heading of the refusal', expect(page.getByRole('heading', { name: 'Access refused' })).toBeVisible());
    await app.waits('the text of the refusal',
      expect(page.getByText('Open the page again with Open in browser in Caliper App.')).toBeVisible());
    await app.waits('no canvas', expect(page.locator(PAGE_CANVAS)).toHaveCount(0));
    // The answer is the same file as before the reload. Thus it holds no data of the session.
    expect(await refused.text()).toBe(file);
    expect(file).not.toMatch(/run42|Run 42/);
    if (SHOTS) {
      fs.mkdirSync(SHOTS, { recursive: true });
      await page.screenshot({ path: path.join(SHOTS, 'web-access-refused.png') });
    }
  } finally {
    await app.stop();
  }
  expect(app.proc.exitCode, app.log.join('\n')).toBe(0);
  fs.rmSync(root, { recursive: true, force: true });
});

test('the page saves a new instrument, and the app window asks for its name', async ({ page }) => {
  const root = emptyRoot('blueprint-e2e-save');
  const at = (name: string) => path.join(root, name);
  const go = (name: string) => fs.writeFileSync(at(name), '');
  const dialog = (n: number, ...answer: string[]) =>
    [`wait-file ${at(`new-${n}`)}`, 'key f3', 'dialog Save Instrument', `wait-file ${at(`answer-${n}`)}`, ...answer];
  const app = await startApp(root, {
    [CALIPER_TEST_OPEN_URL]: at('link'),
    [CALIPER_TEST_BLUEPRINT_UI]: ['patience event', 'setup dismiss', `wait-file ${at('open')}`, 'page blueprint', 'press page:browser',
      ...dialog(1, 'key cmd+a', 'type Named', 'key enter'), ...dialog(2, 'key escape')].join(';'),
  }, true);
  // The title of the last draw, as the places of its tabs are. A new title can move the tabs, and a snapshot can wait for its draw.
  const shows = (title: string) => app.waits(`a draw of ${title}`, page.waitForFunction((title) =>
    (window as any).caliperBlueprint.debugState().page.title === title, title, { timeout: 0 }));
  const question = (state?: 'asking' | 'naming') =>
    app.waits(state ? `the page to show the question as ${state}` : 'the page to show no question', saveQuestion(page, state));
  const press = async (item: string) => {
    const { x, y, w, h } = (await pageState(page)).page.bars[item];
    await page.mouse.click(x + w / 2, y + h / 2);
  };
  const saveInPage = async (n: number) => {
    go(`new-${n}`);
    await shows('Untitled');
    await question();
    await press('tab:run42-dashboard');
    await question('asking');
    await press('save:save');
    await app.waits(`dialog ${n} of the app window`, app.prints(/^\[ui\] dialog Save Instrument$/, n));
    await question('naming');
    expect((await pageState(page)).page.bars['save:save']).toBeUndefined();
  };
  try {
    go('open');
    const link = await openedLink(app, at('link'));
    await page.setViewportSize({ width: 1440, height: 900 });
    await readStateFromStart(page);
    await app.waits('the page', page.goto(link));
    await app.waits('a draw of the three panels', settled(page, 3));

    // The app window gets the name, and the page then opens the tab that the person pressed.
    await saveInPage(1);
    go('answer-1');
    await shows('Run 42');
    expect(fs.existsSync(path.join(root, 'workspace', 'instruments', 'named', 'named.blueprint.toml'))).toBe(true);

    // Without a name nothing is saved, and the new instrument stays open in both windows.
    await saveInPage(2);
    go('answer-2');
    await question();
    const { title, bars } = (await pageState(page)).page;
    expect(title).toBe('Untitled');
    expect(bars['tab:named']).toBeDefined();
  } finally {
    await app.stop();
  }
  expect(app.proc.exitCode, app.log.join('\n')).toBe(0);
  fs.rmSync(root, { recursive: true, force: true });
});
