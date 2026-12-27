// Serve the product page and app-shaped snapshots. The WebAssembly views draw the canvas.

import type { Page } from '@playwright/test';
import { createHash } from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import { instrumentList, type Json } from './command-results.js';
import { decodePng, REPO, WEB } from '../../tests/support/browser/util.js';

export const ORIGIN = 'http://127.0.0.1:7399';
export const TOKEN = 'viewer_token-0123456789abcdefghij';
export const WASM = process.env.CALIPER_WASM_DIR ?? path.join(REPO, 'sdk', 'python', 'caliper', '_web');
export const VIEWS_FILES = ['caliper-views-loader.js', 'caliper-views.js', 'caliper-views.wasm'];
export const PAGE_CANVAS = 'canvas';

export { snapshot } from './command-results.js';
export type { Json };
export type Rect = { x: number; y: number; w: number; h: number };
type Envelope = Json | string;

export interface MockApp {
  snapshots: Record<string, Envelope | ((args: Json) => Envelope | Promise<Envelope>)>;
  requests: { name: string; args: Json; headers: Record<string, string> }[];
  instruments?: Record<string, string>;
  session?: boolean;
  beforeSnapshot?: (args: Json) => number | 'abort' | undefined;
  /** The answer of a command that the page of the person sends. */
  command?: (name: string, args: Json) => Promise<{ body: Envelope; headers?: Record<string, string> }>;
}

export function f64(values: ArrayLike<number>, shape?: number[]): Json {
  const data = Buffer.alloc(values.length * 8);
  for (let i = 0; i < values.length; i++) data.writeDoubleLE(values[i], i * 8);
  return { dtype: 'f64', shape: shape ?? [values.length], base64: data.toString('base64') };
}

export function f32(values: ArrayLike<number>, shape?: number[]): Json {
  const data = Buffer.alloc(values.length * 4);
  for (let i = 0; i < values.length; i++) data.writeFloatLE(values[i], i * 4);
  return { dtype: 'f32', shape: shape ?? [values.length], base64: data.toString('base64') };
}

export function tensorSlot(slot: string, binding: string, tensor: Json, overrides: Json = {}): Json {
  const [source, column = ''] = binding.split('.');
  return { slot, binding, source, column, index: 0, kind: 'tensor', generation: 1,
    truncated: false, live_only: false, tensor, columns: [], values: null, ...overrides };
}

/** A panel of a blueprint. */
export function blueprintPanel(id: string, kind: string, title: string, rest: Json = {}): Json {
  return { id, primitive: kind, title, ...rest };
}

export function panelData(panel: string, primitive: string, slots: Json[] = [], overrides: Json = {}): Json {
  const sources = [...new Map(slots.map((slot) =>
    [slot.source, { source: slot.source, slot: slot.slot, state: 'ready', on_demand: false }])).values()];
  return { panel, primitive, slots, sources, entities: [], generation: 1, ...overrides };
}

/** A seeded pseudo-random sequence for repeatable captures. */
export function rng(seed: number): () => number {
  let state = seed >>> 0;
  return () => {
    state = (state * 1664525 + 1013904223) >>> 0;
    return state / 2 ** 32;
  };
}

/** The page keeps the state of its last draw from the first read on. This read comes before any step of a test. */
export const readStateFromStart = (page: Page) => page.addInitScript(() => {
  const read = () => {
    if ((window as any).caliperBlueprint?.debugState().page.covered === undefined) requestAnimationFrame(read);
  };
  read();
});

export async function mockApp(page: Page, app: MockApp, assets = WASM): Promise<void> {
  const html = fs.readFileSync(path.join(WEB, 'dist', 'blueprint.html'), 'utf8');
  // The rule of the app: the policy names the hash of the one inline script of the page (page_policy in api_server.cpp).
  const script = /<script type="module">([\s\S]*?)<\/script>/.exec(html)![1];
  const scriptHash = `'sha256-${createHash('sha256').update(script).digest('base64')}'`;
  await readStateFromStart(page);
  await page.route(`${ORIGIN}/**`, async (route) => {
    const req = route.request();
    const url = new URL(req.url());
    const headers = req.headers();
    const viewer = headers.authorization === `Bearer ${TOKEN}`;
    const reply = (status: number, body: Envelope) => route.fulfill({
      status, contentType: 'application/json', body: typeof body === 'string' ? body : JSON.stringify(body),
    });
    if (req.method() === 'GET' && url.pathname === '/v0/blueprint') {
      return route.fulfill({ status: 200, contentType: 'text/html; charset=utf-8', body: html, headers: {
        'Content-Security-Policy': `default-src 'none'; script-src 'self' ${scriptHash} 'wasm-unsafe-eval'; ` +
          "style-src 'unsafe-inline'; font-src data:; img-src data: blob:; connect-src 'self'; base-uri 'none'; " +
          "form-action 'none'; frame-ancestors 'none'",
      } });
    }
    const asset = /^\/v0\/blueprint\/([a-z-]+\.(?:js|wasm))$/.exec(url.pathname)?.[1];
    if (req.method() === 'GET' && asset && VIEWS_FILES.includes(asset)) {
      app.requests.push({ name: `GET ${asset}`, args: { token: url.searchParams.get('token') }, headers });
      if (url.searchParams.get('token') !== TOKEN) return reply(401, { error: 'the asset token is missing or wrong' });
      const file = path.join(assets, asset);
      if (!fs.existsSync(file)) return reply(404, { error: 'no such file' });
      return route.fulfill({ status: 200, contentType: asset.endsWith('.wasm') ? 'application/wasm' : 'text/javascript',
        body: fs.readFileSync(file) });
    }
    if (req.method() === 'POST' && url.pathname === '/v0/session') {
      if (!viewer) return reply(401, { error: 'the launch code is used or expired' });
      return reply(200, app.session ? { token: TOKEN, asset_token: TOKEN } : { origin: 'viewer' });
    }
    const name = /^\/v0\/commands\/([a-z._]+)$/.exec(url.pathname)?.[1];
    if (req.method() !== 'POST' || !name) return reply(404, { error: 'no such endpoint' });
    const args = JSON.parse(req.postData() ?? '{}') as Json;
    app.requests.push({ name, args, headers });
    if (!viewer) return reply(401, { error: 'the session token is missing or wrong' });
    if (name === 'instrument.list' || name === 'events.wait') {
      const scan = instrumentList(app.instruments ?? {}, app.session ? 'ui' : 'viewer');
      if (name === 'instrument.list') return reply(200, scan.receipt);
      if (args.job === scan.receipt.result.job && args.snapshot) return reply(200, scan.events);
    }
    if (name === 'page.snapshot') {
      const failure = app.beforeSnapshot?.(args);
      if (failure === 'abort') return route.abort();
      if (failure) return reply(failure, { error: 'snapshot transport failure' });
      const response = app.snapshots[args.instrument ?? ''];
      if (response === undefined) {
        return reply(200, { id: 'api-1', ok: false,
          error: { code: 'instrument.not_found', message: 'No such instrument.', where: 'args.instrument' } });
      }
      return reply(200, typeof response === 'function' ? await response(args) : response);
    }
    if (app.session && app.command) {
      const { body, headers: answered } = await app.command(name, args);
      return route.fulfill({ status: 200, json: body, headers: answered });
    }
    return reply(403, { error: 'the viewer token opens only the blueprint page' });
  });
}

export async function openBlueprint(page: Page, instrument: string): Promise<void> {
  await page.addInitScript(() => {
    (globalThis as typeof globalThis & { __caliperTestUiClock: boolean }).__caliperTestUiClock = true;
  });
  await page.goto(`${ORIGIN}/v0/blueprint?token=${TOKEN}&instrument=${encodeURIComponent(instrument)}`);
}

export interface PageState {
  status: string;
  state: string | null;
  answer?: string;
  hasBlueprint?: boolean;
  instrument: string;
  title: string;
  displayed?: boolean;
  banner: string;
  notOpen: boolean;
  panelCount?: number;
  sourceCount?: number;
  requests: number;
  disconnected: boolean;
  workspaceGeneration?: string;
  /** The snapshots that the page has, with one that waits for its draw. */
  snapshots?: number;
  /** What the last submitted draw shows. */
  page: Json;
}

export const pageState = (page: Page): Promise<PageState> =>
  page.evaluate(() => (window as unknown as { caliperBlueprint: { debugState(): PageState } }).caliperBlueprint.debugState());

/**
 * Waits until the page shows the question about unsaved changes in this state, or shows none. A dim tab or button takes
 * no press, and a new dialog has the places of its buttons from its second frame.
 */
export const saveQuestion = (page: Page, state?: 'asking' | 'naming') => page.waitForFunction((wanted) => {
  const { caliperBlueprint } = window as unknown as { caliperBlueprint: { debugState(): PageState } };
  const { saveQuestion: shown, tabsBusy, bars } = caliperBlueprint.debugState().page;
  if (!wanted) return !shown && !tabsBusy;
  return shown?.[wanted] && (wanted === 'naming' || bars['save:save']);
}, state, { timeout: 0 });

/**
 * Return the first uncovered canvas submission after this call that meets the request.
 * Use versions for an edit. Set after to the previous framesApplied count to require
 * a new payload, or omit it to allow another draw of the same snapshot.
 * Each named UI piece must publish on that draw, from a script that started with the same snapshot.
 * Compare its output in the caller. The wait goes by the start of the script and not by a label,
 * thus a wrong label is a failed check and not a wait without an end.
 * For a cover or disconnect check, nextSubmission returns the first submission in any state.
 * Await one request per page at a time because the observer wraps the page's WebGPU calls.
 */
export function waitForBlueprintDraw(page: Page, request: {
  versions?: { blueprint: string; frame: string };
  after?: number;
  pieces?: string[];
  panels?: number;
  allowPending?: boolean;
  nextSubmission?: boolean;
}): Promise<PageState> {
  return page.evaluate(async ({ versions, after, pieces = [], panels, allowPending, nextSubmission }) => {
    const browser = window as unknown as {
      caliperBlueprint: { debugState(): PageState };
      caliperStats: { error?: string };
    };
    // A snapshot can change between draws. The module records the cover after submit
    // returns, before the promise continuation runs. Ignore offscreen queue work.
    const acquire = GPUCanvasContext.prototype.getCurrentTexture;
    const submit = GPUQueue.prototype.submit;
    let acquired = false;
    let wake: (submitted: boolean) => void;
    GPUCanvasContext.prototype.getCurrentTexture = function () {
      const texture = acquire.call(this);
      acquired = this.canvas === document.querySelector('#canvas');
      return texture;
    };
    GPUQueue.prototype.submit = function (commands) {
      submit.call(this, commands);
      if (acquired) wake(true);
      acquired = false;
    };

    // A disconnect or a stopped renderer can leave the page without another submission.
    // A notice that replaces a visible notice changes only the heading.
    const failure = new MutationObserver((changes) => {
      if (changes.some(({ type, target }) => type === 'childList' || !(target as HTMLElement).hidden)) wake(false);
    });
    try {
      for (const id of ['notice', 'disconnect'])
        failure.observe(document.getElementById(id)!, { attributeFilter: ['hidden'] });
      failure.observe(document.getElementById('heading')!, { childList: true });

      let submitted = false;
      let previous: Json = {};
      const started: Record<string, number> = {};
      for (;;) {
        const app = browser.caliperBlueprint.debugState();
        const state = app.page;
        if (browser.caliperStats.error) throw new Error(browser.caliperStats.error);
        if (nextSubmission) {
          if (submitted) return app;
          submitted = await new Promise<boolean>((resolve) => { wake = resolve; });
          continue;
        }
        // The initial connection notice stays visible until the first answer. A stopped page hides its status.
        const connecting = app.status === 'connecting' && !document.getElementById('status')!.hidden;
        if (app.disconnected || (app.state && !connecting))
          throw new Error(app.state || app.status);
        if (state.terminalCover) throw new Error(`The instrument cannot draw (${state.loadState}).`);

        // A cover can report the new versions with the previous panel notices.
        // A pending answer or staged replacement still describes the previous instrument.
        // A panel also draws while the snapshot for the page cursor is on its way.
        let complete = submitted && state.answer === 'ok' && !state.replacing && !state.covered &&
          (allowPending || !state.snapshotPending) &&
          (!versions || (state.blueprintVersion === versions.blueprint && state.frameVersion === versions.frame)) &&
          (after === undefined || state.framesApplied > after);
        if (panels !== undefined) {
          const shown = state.layout?.filter((leaf: Json) => !leaf.control);
          complete &&= shown?.length === panels && shown.every(({ id }: Json) => {
            const phase = state.panels?.[id]?.phase;
            return phase === 1 || phase === 2;
          });
        }

        // A refused or stopped program cannot supply the requested draw.
        const failed = state.programs?.find((program: Json) => program.error || program.draw?.error ||
          program.state === 'refused' || ['stopped', 'refused'].includes(program.draw?.state));
        if (failed) throw new Error(`Program ${failed.id} cannot draw: ${JSON.stringify(failed)}`);
        for (const id of pieces) {
          // A suspended piece can replay its last pixels while the scene advances.
          const ui = state.uiPieces?.[id];
          // An error, Stop or an empty panel ends the piece without a publication.
          if (ui?.errorCard || ui?.stopped || ui?.emptyState) throw new Error(`${id}: ${ui.message || ui.state}`);
          // A piece that did not publish on the previous submission still draws the snapshot of its first slice.
          if ((previous[id] ?? ui)?.published) started[id] = state.framesApplied;
          if (!ui?.published || ui.partialFrame || ui.frames === previous[id]?.frames ||
            started[id] !== state.framesApplied) complete = false;
        }
        if (complete) return app;
        previous = state.uiPieces ?? {};
        submitted = await new Promise<boolean>((resolve) => { wake = resolve; });
      }
    } finally {
      failure.disconnect();
      GPUCanvasContext.prototype.getCurrentTexture = acquire;
      GPUQueue.prototype.submit = submit;
    }
  }, request);
}

export function settled(page: Page, panels: number): Promise<PageState> {
  return waitForBlueprintDraw(page, { panels });
}

export async function clickCanvas(page: Page, { x, y, w, h }: Rect): Promise<void> {
  const before = await page.evaluate(() => (window as any).caliperStats.inputButtons ?? 0);
  await page.locator(PAGE_CANVAS).click({ position: { x: x + w / 2, y: y + h / 2 } });
  // ImGui can consume the two button edges on separate draws. Observe the release before the next submission.
  await page.waitForFunction(before => (window as any).caliperStats.inputButtons >= before + 2, before);
  await waitForBlueprintDraw(page, {});
}

export async function canvasPixels(page: Page): Promise<ReturnType<typeof decodePng>> {
  return decodePng(await page.locator(PAGE_CANVAS).screenshot({ scale: 'css' }));
}

export function columnSlot(slot: string, binding: string, type: string, values: unknown[], index = 0): Json {
  const [source, column] = binding.split('.');
  return { slot, index, binding, source, column, kind: 'column', generation: 1, truncated: false, live_only: false,
    columns: [{ name: column, type }], values };
}

export function tableSlot(source: string, columns: Json[], values: unknown[][]): Json {
  return { slot: 'rows', index: 0, binding: source, source, column: '', kind: 'table', generation: 1,
    truncated: false, live_only: false, columns, values };
}

export function shownPanels({ page }: PageState): Json[] {
  return (page.layout ?? []).filter((leaf: Json) => !leaf.control).map(({ id }: Json) => ({ id, ...page.panels[id] }));
}

export function countColor(pixels: ReturnType<typeof decodePng>, rgb: readonly number[], area: Rect, tolerance = 3): number {
  let count = 0;
  for (let y = Math.max(0, Math.ceil(area.y)); y < Math.min(pixels.height, area.y + area.h); y++) {
    for (let x = Math.max(0, Math.ceil(area.x)); x < Math.min(pixels.width, area.x + area.w); x++) {
      const start = 4 * (y * pixels.width + x);
      if (rgb.every((value, i) => Math.abs(value - pixels.data[start + i]) <= tolerance)) count++;
    }
  }
  return count;
}
