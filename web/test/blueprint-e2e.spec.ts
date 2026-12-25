// The blueprint page end to end against the real app: `caliper --hidden --api
// --api-port 0 --workspace <tmp>` with a command script that imports a small
// Parquet file and a small safetensors file, runs their loaders, builds the
// dashboard of src/core/blueprint/tests/fixtures/dashboard.blueprint.toml and saves
// it as an instrument; then headless Chromium opens the blueprint page from the
// app's blueprint_url (the API file) and the test checks that the three panels drew
// and that the page's link opens nothing else. A second case opens the link of
// Open in browser, which the app writes to the file of CALIPER_TEST_OPEN_URL.
//
// The second test opens the page of the person and answers the question about a new
// instrument there. The steps of the app window come from CALIPER_TEST_BLUEPRINT_UI.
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
import fs from 'node:fs';
import path from 'node:path';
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

interface App { proc: ChildProcess; blueprintUrl: string; root: string; log: string[] }

/** The first answer of `read` that is not undefined, asked again after each change in the folders. Fails when the app exits. */
function untilFiles<T>(proc: ChildProcess, log: string[], folders: string[], read: () => T | undefined): Promise<T> {
  let cleanup = () => {};
  return new Promise<T>((resolve, reject) => {
    const check = () => {
      if (proc.exitCode !== null || proc.signalCode !== null)
        return reject(new Error(`the app exited with ${proc.exitCode}\n${log.join('')}`));
      try {
        const value = read();
        if (value !== undefined) resolve(value);
      } catch (error) {
        reject(error);
      }
    };
    const watchers = folders.map((folder) => fs.watch(folder, check));
    proc.once('exit', check);
    cleanup = () => {
      for (const watcher of watchers) watcher.close();
      proc.off('exit', check);
    };
    check();
  }).finally(() => cleanup());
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
  ].map((l) => JSON.stringify(l)).join('\n') + '\n';
  fs.writeFileSync(path.join(root, 'build.jsonl'), script);
  const results = path.join(root, 'results.jsonl');
  // The output of the app goes into messages of the test, thus the token comes from a file.
  const tokenFile = path.join(root, 'api-token');
  fs.writeFileSync(tokenFile, `${randomBytes(24).toString('base64url')}\n`, { mode: 0o600 });
  const proc = spawn(BIN, ['--hidden', '--api', '--api-port', '0', '--api-token-file', tokenFile, '--workspace', ws], {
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
  });
  const log: string[] = [];
  proc.stdout!.on('data', (b) => log.push(String(b)));
  proc.stderr!.on('data', (b) => log.push(String(b)));
  const apiFile = path.join(dataDir, 'api.json');
  const blueprintUrl = await untilFiles<string>(proc, log, [root, dataDir], () => {
    if (!fs.existsSync(results) || !fs.existsSync(apiFile)) return;
    // A partial JSON line can precede the write of the final newline.
    const output = fs.readFileSync(results, 'utf8');
    if (!output.endsWith('\n') || !output.includes('"done"')) return;
    try {
      return JSON.parse(fs.readFileSync(apiFile, 'utf8')).blueprint_url || undefined;
    } catch (error) {
      if (!(error instanceof SyntaxError)) throw error;
    }
  });
  expect(/^http:\/\/127\.0\.0\.1:\d+\/v0\/blueprint\?token=[A-Za-z0-9_-]{22,}$/.test(blueprintUrl)).toBe(true);
  const lines = fs.readFileSync(results, 'utf8').trim().split('\n').map((l) => JSON.parse(l));
  expect(lines.at(-1), JSON.stringify(lines)).toMatchObject({ done: true, failed: 0 });
  return { proc, blueprintUrl, root, log };
}

function stopApp(app: App): Promise<void> {
  return new Promise((ok) => {
    if (app.proc.exitCode !== null) return ok();
    app.proc.once('exit', () => ok());
    app.proc.kill('SIGTERM');
  });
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
    await page.goto(`${app.blueprintUrl}&instrument=run42-dashboard`);
    const s = await settled(page, 3);
    expect(s.status).toBe('connected');
    expect(s.title).toBe('Run 42');
    await expect(page).toHaveTitle('Run 42 · Caliper Web');
    await expect(page.locator(PAGE_CANVAS)).toHaveCount(1);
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
    const info = await page.evaluate(async ([base, token]) =>
      (await fetch(`${base}/v0/info`, { headers: { Authorization: `Bearer ${token}` } })).status, [base, token]);
    expect(info).toBe(403);
    const removed = await page.evaluate(async ([base, token]) => {
      const r = await fetch(`${base}/v0/commands/panel.remove`, { method: 'POST', body: '{"id":"rows"}',
        headers: { Authorization: `Bearer ${token}`, 'Content-Type': 'application/json' } });
      return r.status;
    }, [base, token]);
    expect(removed).toBe(403);
    if (SHOTS) {
      fs.mkdirSync(SHOTS, { recursive: true });
      for (const [w, h] of [[2560, 1440], [1440, 900]]) {
        await page.setViewportSize({ width: w, height: h });
        await expect.poll(() => page.locator(PAGE_CANVAS).boundingBox()).toMatchObject({ x: 0, y: 0, width: w, height: h });
        await expect.poll(async () => (await pageState(page)).page.area[2]).toBeCloseTo(w);
        await settled(page, 3);
        await page.screenshot({ path: path.join(SHOTS, `web-dashboard-${w}x${h}.png`) });
      }
    }
    expect(errors).toEqual([]);
    expect(shownPanels(await pageState(page)).map((p) => p.state)).toEqual([null, null, null]);
  } finally {
    await stopApp(app);
  }
  expect(app.proc.exitCode, app.log.join('')).toBe(0);
  fs.rmSync(root, { recursive: true, force: true });
});

test('a reload of the page of Open in browser says that the access ended and how to open the page again', async ({ page }) => {
  const root = path.join(WEB, 'test-results', `blueprint-e2e-reload-${process.pid}`);
  fs.rmSync(root, { recursive: true, force: true });
  const links = path.join(root, 'links');
  fs.mkdirSync(links, { recursive: true });
  const linkFile = path.join(links, 'link.txt');
  // The app writes the link of the browser session to the file instead of a start of the browser.
  let written = () => {};
  const link = new Promise<string>((resolve) => {
    written = () => {
      const text = fs.existsSync(linkFile) ? fs.readFileSync(linkFile, 'utf8') : '';
      if (text.endsWith('\n')) resolve(text.trim());
    };
  });
  const watcher = fs.watch(links, () => written());
  const app = await startApp(root, {
    [CALIPER_TEST_BLUEPRINT_UI]: 'patience event; page blueprint; tab ready run42-dashboard; press page:browser',
    [CALIPER_TEST_OPEN_URL]: linkFile,
    [CALIPER_WINDOW_SIZE]: '1440x900',   // the full page bar shows Open in browser outside the Actions menu
  }, true);
  try {
    written();
    // No link comes after the app ends or its script stops.
    const ended = new Promise<never>((_, reject) => {
      const stopped = () => { if (app.log.join('').includes('[ui] stopped')) reject(new Error('the UI script stopped')); };
      app.proc.once('exit', () => reject(new Error('the app exited')));
      app.proc.stderr!.on('data', stopped);
      stopped();
    });
    const served = (await page.goto(await Promise.race([link, ended])))!;
    expect(served.status()).toBe(200);
    const file = await served.text();
    await settled(page, 3);
    expect(new URL(page.url()).searchParams.has('token')).toBe(false);
    const refused = (await page.reload())!;
    expect(refused.status()).toBe(401);
    expect(refused.headers()['content-type']).toBe('text/html; charset=utf-8');
    await expect(page.getByRole('heading', { name: 'Access refused' })).toBeVisible();
    await expect(page.getByText('Open the page again with Open in browser in Caliper App.')).toBeVisible();
    await expect(page.locator(PAGE_CANVAS)).toHaveCount(0);
    // The answer is the same file as before the reload. Thus it holds no data of the session.
    expect(await refused.text()).toBe(file);
    expect(file).not.toMatch(/run42|Run 42/);
    if (SHOTS) {
      fs.mkdirSync(SHOTS, { recursive: true });
      await page.screenshot({ path: path.join(SHOTS, 'web-access-refused.png') });
    }
  } finally {
    watcher.close();
    await stopApp(app);
  }
  expect(app.proc.exitCode, app.log.join('')).toBe(0);
  fs.rmSync(root, { recursive: true, force: true });
});

test('the page saves a new instrument, and the app window asks for its name', async ({ page }) => {
  const root = emptyRoot('blueprint-e2e-save');
  const at = (name: string) => path.join(root, name);
  const go = (name: string) => fs.writeFileSync(at(name), '');
  const dialog = (n: number, ...answer: string[]) =>
    [`wait-file ${at(`new-${n}`)}`, 'key f3', 'dialog Save Instrument', `touch ${at(`asks-${n}`)}`, `wait-file ${at(`answer-${n}`)}`, ...answer];
  const app = await startApp(root, {
    [CALIPER_TEST_OPEN_URL]: at('link'),
    [CALIPER_TEST_BLUEPRINT_UI]: ['patience event', 'setup dismiss', `wait-file ${at('open')}`, 'page blueprint', 'press page:browser',
      ...dialog(1, 'key cmd+a', 'type Named', 'key enter'), ...dialog(2, 'key escape')].join(';'),
  }, true);
  const file = (name: string) => untilFiles(app.proc, app.log, [root], () => fs.existsSync(at(name)) || undefined);
  const shows = (title: string) => page.waitForFunction((title) =>
    (window as any).caliperBlueprint.debugState().title === title, title, { timeout: 0 });
  const press = async (item: string) => {
    const { x, y, w, h } = (await pageState(page)).page.bars[item];
    await page.mouse.click(x + w / 2, y + h / 2);
  };
  const saveInPage = async (n: number) => {
    go(`new-${n}`);
    await shows('Untitled');
    await saveQuestion(page);
    await press('tab:run42-dashboard');
    await saveQuestion(page, 'asking');
    await press('save:save');
    await file(`asks-${n}`);
    await saveQuestion(page, 'naming');
    expect((await pageState(page)).page.bars['save:save']).toBeUndefined();
  };
  try {
    go('open');
    const link = await untilFiles(app.proc, app.log, [root], () => {
      const text = fs.existsSync(at('link')) ? fs.readFileSync(at('link'), 'utf8') : '';
      return text.endsWith('\n') ? text.trim() : undefined;
    });
    await page.setViewportSize({ width: 1440, height: 900 });
    await readStateFromStart(page);
    await page.goto(link);
    await settled(page, 3);

    // The app window gets the name, and the page then opens the tab that the person pressed.
    await saveInPage(1);
    go('answer-1');
    await shows('Run 42');
    expect(fs.existsSync(path.join(root, 'workspace', 'instruments', 'named', 'named.blueprint.toml'))).toBe(true);

    // Without a name nothing is saved, and the new instrument stays open in both windows.
    await saveInPage(2);
    go('answer-2');
    await saveQuestion(page);
    expect((await pageState(page)).title).toBe('Untitled');
    expect((await pageState(page)).page.bars['tab:named']).toBeDefined();
  } finally {
    await stopApp(app);
  }
  expect(app.proc.exitCode, app.log.join('')).toBe(0);
  fs.rmSync(root, { recursive: true, force: true });
});
