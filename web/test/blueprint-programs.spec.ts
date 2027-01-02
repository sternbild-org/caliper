// The Caliper Web page draws the recorded MNIST scenes and scripted UI from page.snapshot.
// Mouse input, cursor holds and state writes stay in the browser's shared runtime.
import { test, expect, type JSHandle, type Page } from '@playwright/test';
import { createHash } from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import {
  blueprintPanel, columnSlot, f64, mockApp, openBlueprint, pageState, panelData, snapshot, tensorSlot, VIEWS_FILES, waitForBlueprintDraw, WASM,
  type Json, type MockApp,
} from './blueprint-mock.js';
import { onePixelPerUnit, sliderPlace } from './page-units.js';
import { attachUiPiece, bindUiFixtureSlots } from './ui-snapshot.js';
import { REPO, shotPath } from '../../tests/support/browser/util.js';

const FIXTURE = path.join(REPO, 'tests', 'interface', 'draw_parity', 'dashboard');
const INSTRUMENT_ID = 'mnist_parity';

test.beforeEach(({}, info) => test.skip(info.project.name === 'canvas2d', 'the programs require WebGPU'));
test.skip(!VIEWS_FILES.every((f) => fs.existsSync(path.join(WASM, f))), `needs the WebAssembly views in ${WASM}`);

interface ResourceVersion {
  step: number;
  serial: number;
  count: number;
  stride: number;
  width: number;
  height: number;
  format: string;
  elements?: number;
  base64: string;
}

function resourceAt(key: string, versions: ResourceVersion[], step: number, keep: number): Json {
  const at = versions.findLast((resource) => resource.step <= step);
  return {
    key, first: versions[0].step, last: versions[versions.length - 1].step,
    versions: versions.length, keep, stride: versions[0].stride, fields: [],
    bytes: versions.reduce((total, version) => total + Buffer.byteLength(version.base64, 'base64'), 0),
    ...(at ? { at } : {}),
  };
}

function stepRuns(steps: number[]): number[][] {
  const stride = (steps[1] ?? steps[0]) - steps[0];
  if (steps.every((step, index) => step === steps[0] + stride * index))
    return [[steps[0], stride, steps.length]];
  return steps.map((step) => [step, 0, 1]);
}

function onlyReads(app: MockApp): void {
  const names = app.requests.map((request) => request.name);
  expect(names).toContain('page.snapshot');
  expect(names.filter((name) => name !== 'page.snapshot' && !VIEWS_FILES.some((file) => name === `GET ${file}`))).toEqual([]);
}

async function openProgramPage(
  page: Page, instrument: string, reply: (args: Json) => Json | Promise<Json>, width: number, height: number,
  command?: MockApp['command'],
): Promise<MockApp> {
  // The page of the person follows the open instrument and names none.
  const app: MockApp = { snapshots: { [command ? '' : instrument]: reply }, requests: [], session: Boolean(command), command };
  await mockApp(page, app, WASM);
  await page.setViewportSize({ width, height });
  await openBlueprint(page, instrument);
  const canvas = page.locator('canvas');
  await expect.poll(async () => {
    await facts(page, true);
    return canvas.count();
  }, { message: 'the instrument page mounts one canvas' }).toBe(1);
  return app;
}

function unchangedParts(reply: Json, args: Json): Json {
  if (args.known_blueprint === reply.result.blueprint_version) delete reply.result.blueprint;
  if (args.known_frame === reply.result.frame_version) delete reply.result.frame;
  return reply;
}

async function facts(page: Page, failOnError = false): Promise<Json> {
  return page.evaluate((failOnError) => {
    const browser = window as any;
    const state = browser.caliperBlueprint?.debugState();
    if (failOnError) {
      if (browser.caliperStats?.error) throw new Error(browser.caliperStats.error);
      if (state?.state && document.getElementById('status')?.hidden) throw new Error(state.state);
      const failed = state?.page.programs?.find((program: Json) => program.error || program.draw?.error ||
        program.state === 'refused' || program.draw?.state === 'refused' || program.draw?.state === 'stopped');
      if (failed) throw new Error(`Program ${failed.id} cannot draw: ${JSON.stringify(failed)}`);
    }
    return state?.page ?? {};
  }, failOnError);
}

async function readyPrograms(page: Page, ids: string[], panels: string[] = []): Promise<void> {
  await expect.poll(async () => {
    const state = await facts(page, true);
    return {
      programs: ids.map((id) => {
        const program = state.programs?.find((entry: Json) => entry.id === id);
        return program?.draw?.state === 'running' && program.draw.draws > 0 && program.frames >= (panels.length ? 2 : 1);
      }),
      ui: panels.map((id) => {
        const ui = state.uiPieces?.[id];
        if (ui?.errorCard || ui?.stopped) throw new Error(`Panel ${id} cannot draw: ${ui.message || ui.state}`);
        return ui?.state === 'ready' && ui.frames >= 2;
      }),
    };
  }).toEqual({
    programs: ids.map(() => true), ui: panels.map(() => true),
  });
}

// The native parity tool reads this same recording. Replay its panel tensors and
// retained program resources in page.snapshot form so the browser-only jobs can
// run the interactions with the original pieces.
async function openRecorded(page: Page, change?: (blueprint: Json) => void) {
  const blueprint = JSON.parse(fs.readFileSync(path.join(FIXTURE, 'blueprint.json'), 'utf8')) as Json;
  change?.(blueprint);
  const digitRing = path.join(FIXTURE, '..', 'pieces', 'digit_ring');
  const read = (file: string) => fs.readFileSync(path.join(digitRing, file), 'utf8');
  const pieces = [{
    name: 'digit_ring', version: 1, manifest: read('piece.toml'),
    files: Object.fromEntries(['common.wgsl', 'derive.wgsl', 'draw.wgsl'].map((file) => [file, read(file)])),
  }];
  const resources: Json[] = [];
  const panels = blueprint.panel.map((panel: Json) => {
    const { data } = JSON.parse(fs.readFileSync(path.join(FIXTURE, 'panels', `${panel.id}.json`), 'utf8'));
    for (const program of data?.programs ?? []) {
      for (const recorded of program.resources) {
        const { resource, version, elements, ...fields } = recorded;
        const at = { ...fields, serial: Number(version), ...(elements != null ? { elements } : {}) } as ResourceVersion;
        resources.push(resourceAt(`${program.id}/${resource}`, [at], at.step, 1));
      }
    }
    const lines: Json[] = data?.lines ?? [];
    const slots = lines.map((line, index) => tensorSlot('y', line.binding, line.y, { index }));
    if (lines.length > 0 && !data.x_index) slots.unshift(tensorSlot('x', panel.bind.x, lines[0].x));
    return panelData(panel.id, panel.primitive, slots);
  });
  const step = Math.max(...resources.map((entry) => entry.at.step));
  const fixture = { blueprint, resources, version: 'recorded', frameVersion: 'recorded' };
  const app = await openProgramPage(page, INSTRUMENT_ID, (args) => unchangedParts(snapshot(INSTRUMENT_ID, fixture.blueprint, {
    blueprint: { text: JSON.stringify(fixture.blueprint), pieces },
    blueprint_version: fixture.version,
    frame_version: fixture.frameVersion,
    frame: {
      panels, states: { digit: 0 }, cursor: { step, first: step, latest: step, live: true, playing: false, speed: 10 },
      kept_steps: [[step, 0, 1]], resources: fixture.resources, run: 'recorded-mnist',
    },
  }), args), 1280, 800);
  await readyPrograms(page, ['digit_bars', 'probe_grid']);
  return { fixture, app };
}

interface PixelCapture {
  w: number;
  h: number;
  left: number;
  top: number;
  scaleX: number;
  scaleY: number;
  px: Uint8ClampedArray;
  programs: Json[];
}

// Read the content rectangle and copy its pixels in the same animation frame.
async function pixels(page: Page, panel: string, scene?: string, requireProgram = true): Promise<JSHandle<PixelCapture>> {
  const capture = await page.evaluateHandle(({ panel, scene, requireProgram }) => new Promise<PixelCapture>((resolve, reject) => {
    const browser = window as any;
    let lastFrame: number | undefined;
    let lastPieceFrame: number | undefined;
    function captureFrame() {
      try {
        if (browser.caliperStats?.error) throw new Error(browser.caliperStats.error);
        const state = browser.caliperBlueprint.debugState().page;
        const ui = state.uiPieces?.[panel];
        const previousFrame = lastFrame;
        const previousPieceFrame = lastPieceFrame;
        lastFrame = state.frames;
        lastPieceFrame = ui?.frames;
        // Start after the module's current animation turn and require a new draw.
        if (previousFrame === undefined || state.frames === previousFrame) {
          requestAnimationFrame(captureFrame);
          return;
        }
        const content = state.panels?.[panel]?.contentRect;
        const programs = state.programs.filter((program: Json) => program.panel === panel);
        if (scene) {
          if (ui?.errorCard || ui?.stopped) throw new Error(`${panel}: ${ui.message || ui.state}`);
          const failed = requireProgram && programs.find((program: Json) =>
            program.error || program.draw?.error || ['stopped', 'refused'].includes(program.draw?.state));
          if (failed) throw new Error(`${panel}: ${JSON.stringify(failed)}`);
          // A held draw can replay the scene without publishing its widget rectangle.
          const pending = content && ui && !ui.emptyState && (!ui.published || ui.frames === previousPieceFrame);
          if (state.covered || pending) {
            requestAnimationFrame(captureFrame);
            return;
          }
        }
        const canvas = document.querySelector('canvas')!;
        const bounds = canvas.getBoundingClientRect();
        const rect = scene
          ? content && ui?.widgets.find((widget: Json) => widget.kind === 'scene' && widget.label === scene)?.rect
          : content;
        if (!rect) throw new Error(`no content rectangle for ${panel}/${scene ?? ''}`);
        const [x, y, width, height] = Array.isArray(rect) ? rect : [rect.x, rect.y, rect.w, rect.h];
        const scaleX = canvas.width / bounds.width;
        const scaleY = canvas.height / bounds.height;
        const x0 = Math.round(x * scaleX);
        const y0 = Math.round(y * scaleY);
        const w = Math.round((x + width) * scaleX) - x0;
        const h = Math.round((y + height) * scaleY) - y0;
        const probe = document.createElement('canvas');
        probe.width = w;
        probe.height = h;
        const context = probe.getContext('2d', { willReadFrequently: true })!;
        context.drawImage(canvas, x0, y0, w, h, 0, 0, w, h);
        resolve({
          w, h, left: bounds.left + x0 / scaleX, top: bounds.top + y0 / scaleY, scaleX, scaleY,
          px: context.getImageData(0, 0, w, h).data,
          programs,
        });
      } catch (error) {
        reject(error);
      }
    }
    requestAnimationFrame(captureFrame);
  }), { panel, scene, requireProgram });
  try {
    if (requireProgram) {
      const programs = await capture.evaluate((image) => image.programs);
      expect(programs.length, `${panel}: programs at capture`).toBeGreaterThan(0);
      for (const program of programs) {
        expect(program, `${panel}: ${JSON.stringify(program)}`).toMatchObject({ draw: { state: 'running' } });
        expect(program.error ?? program.draw.error).toBeUndefined();
      }
    }
    return capture;
  } catch (error) {
    await capture.dispose();
    throw error;
  }
}

test.describe(() => {
  test('a digit pick reports its fields, updates local state and highlights the column with zero HTTP writes', verifyDigitPick);
});

async function verifyDigitPick({ page }: { page: Page }): Promise<void> {
  const { app } = await openRecorded(page);

  // The programs' text tables give their labels: the ring's digits and the grid's predictions, drawn over each scene.
  const labels = async (panel: string) => ((await facts(page, true)).panels?.[panel]?.labels ?? [])
    .map((label: Json) => label.text);
  await expect.poll(async () => (await labels('digits')).length).toBeGreaterThan(0);
  await expect.poll(async () => (await labels('samples')).length).toBeGreaterThan(0);
  expect(await labels('digits')).toContain('Digit 0');

  // Wait for column pixels as well as the program state, then keep that image as the baseline.
  // Coloured pixels of the columns (not the white digit labels), at most 24 at least 12 pixels apart.
  let before: JSHandle<PixelCapture> | undefined;
  let chosen: [number, number][] = [];
  try {
    await expect.poll(async () => {
      const image = await pixels(page, 'digits');
      let keep = false;
      try {
        const candidates = await image.evaluate((before) => {
          const all: [number, number, number][] = [];
          for (let y = 0; y < before.h; y += 2)
            for (let x = 0; x < before.w; x += 2) {
              const i = 4 * (y * before.w + x), d = before.px;
              const mx = Math.max(d[i], d[i + 1], d[i + 2]), mn = Math.min(d[i], d[i + 1], d[i + 2]);
              if (mx - mn > 50 && mx > 120) all.push([2 * mx - mn, x, y]);
            }
          all.sort((a, b) => b[0] - a[0]);
          const chosen: [number, number][] = [];
          for (const [, x, y] of all) {
            if (chosen.some((q) => Math.abs(q[0] - x) < 12 && Math.abs(q[1] - y) < 12)) continue;
            chosen.push([x, y]);
            if (chosen.length >= 24) break;
          }
          return chosen;
        });
        if (candidates.length > 0) {
          before = image;
          chosen = candidates;
          keep = true;
        }
        return candidates.length;
      } finally {
        if (!keep) await image.dispose();
      }
    }, { message: 'the digits canvas contains its rendered columns' }).toBeGreaterThan(0);
    if (!before) throw new Error('no baseline capture of the rendered columns');
    const baseline = before;
    const { left, top, scaleX, scaleY } = await baseline.evaluate(({ left, top, scaleX, scaleY }) => ({
      left, top, scaleX, scaleY,
    }));
    const waitForGesture = (down: boolean) => page.waitForFunction((down) => {
      const browser = window as any;
      const state = browser.caliperBlueprint.debugState().page;
      const bars = state.programs?.find((program: Json) => program.id === 'digit_bars');
      const error = browser.caliperStats?.error || bars?.error || bars?.draw?.error;
      if (error) throw new Error(error);
      const gesture = state.panels?.digits?.sceneGesture;
      if (!gesture || gesture.down !== down || gesture.pickPending) return null;
      return { pick: state.picks?.digits ?? null };
    }, down);

    for (const [x, y] of chosen) {
      await page.mouse.move(left + (x + 0.5) / scaleX, top + (y + 0.5) / scaleY);
      await page.mouse.down();
      const pressed = await waitForGesture(true);
      await pressed.dispose();
      await page.mouse.up();
      // The scene applies the pick before it clears the pending readback state.
      const finished = await waitForGesture(false);
      const hit = (await finished.jsonValue())?.pick;
      await finished.dispose();
      if (hit) break;
    }
    const state = await facts(page);
    const pick = state.picks?.digits;
    expect(pick, `no pick from ${chosen.length} column clicks: ${JSON.stringify(state.picks)}`).toBeDefined();
    expect(pick.program).toBe('digit_bars');
    expect(Number.isInteger(pick.item)).toBe(true);
    const fields = Object.fromEntries(pick.program_fields);
    for (const field of ['digit', 'total', 'correct', 'errors', 'has_errors', 'accuracy', 'mean_conf'])
      expect(typeof fields[field], field).toBe('number');
    expect(state.states.digit).toBe(fields.digit);
    await expect.poll(async () => {
      const grid = (await facts(page, true)).programs.find((program: Json) => program.id === 'probe_grid');
      return grid?.params;
    }).toMatchObject({ page: fields.digit, only_errors: fields.has_errors });

    // The picked column draws highlighted: the selection reaches the ring's program, and only the highlight changes
    // its picture (its data and params stay), in the warm gold colour of the piece's selected columns.
    let changed = 0, warm = 0;
    await expect.poll(async () => {
      const after = await pixels(page, 'digits');
      try {
        const count = await after.evaluate((after, before) => {
          let changed = 0, warm = 0;
          for (let i = 0; i < after.px.length; i += 4) {
            const d = Math.max(Math.abs(after.px[i] - before.px[i]), Math.abs(after.px[i + 1] - before.px[i + 1]),
              Math.abs(after.px[i + 2] - before.px[i + 2]));
            if (d <= 24) continue;
            ++changed;
            if (after.px[i] >= 200 && after.px[i + 1] >= 170 && after.px[i] - after.px[i + 2] >= 30) ++warm;
          }
          return { changed, warm };
        }, baseline);
        changed = count.changed;
        warm = count.warm;
        return warm;
      } finally {
        await after.dispose();
      }
    }, { message: 'the picked column is drawn in its highlight colour' }).toBeGreaterThan(20);
    console.log(`pick: item ${pick.item} digit ${fields.digit} errors ${fields.errors}; ` +
      `highlight: ${changed} pixels changed, ${warm} in the highlight colour`);

    // Nothing went to the app but reads.
    onlyReads(app);
  } finally {
    await before?.dispose();
  }
}

test('the camera option of a panel starts the scene camera with its angles, target and distance, as in the app', async ({ page }) => {
  await openRecorded(page, (blueprint) => {
    const digits = blueprint.panel.find((p: Json) => p.id === 'digits');
    digits.options.view_camera = { azimuth: 40, elevation: 25, target: [0.5, 1, -0.5], distance: 7 };
  });
  const deg = Math.PI / 180;
  await expect.poll(async () => (await facts(page)).panels?.digits?.sceneOrbit)
    .toEqual([0.5, 1, -0.5, 7, expect.any(Number), expect.any(Number)]);
  const orbit = (await facts(page)).panels.digits.sceneOrbit as number[];
  // blueprint_entities.cpp turns the degrees into radians in double precision, thus nine decimal places agree.
  expect(orbit[4]).toBeCloseTo(40 * deg, 9);
  expect(orbit[5]).toBeCloseTo(25 * deg, 9);
});

test('the panel resolves the name of a saved camera before a camera path', async ({ page }) => {
  await openRecorded(page, (blueprint) => {
    const panel = blueprint.panel.find((p: Json) => p.id === 'digits');
    panel.options.view_camera = 'side';
    panel.options.views = [
      { name: 'front', target: [0, 0, 0], distance: 1, azimuth: 0, elevation: 0 },
      { name: 'side', target: [1, 2, 3], distance: 7, azimuth: 40, elevation: 25 },
    ];
  });
  await expect.poll(async () => (await facts(page)).panels?.digits?.sceneOrbit)
    .toEqual([1, 2, 3, 7, expect.any(Number), expect.any(Number)]);
});

test('removing the last program clears its draw and resources on the shared canvas', async ({ page }) => {
  const { fixture } = await openRecorded(page);
  const { blueprint, resources } = fixture;

  fixture.blueprint = { ...blueprint, program: blueprint.program.filter((program: Json) => program.panel !== 'digits') };
  fixture.resources = resources.filter((resource) => !resource.key.startsWith('digit_bars/'));
  fixture.version = fixture.frameVersion = 'removed-program';
  await expect.poll(async () => {
    const state = await facts(page);
    return {
      version: state.blueprintVersion,
      digitsDraw: state.programs?.some((program: Json) => program.id === 'digit_bars'),
      digitsLabels: state.panels?.digits?.labels?.length ?? 0,
      digitsFrames: state.panels?.digits?.sceneFrames ?? 0,
      samplesDraw: state.programs?.find((program: Json) => program.id === 'probe_grid')?.draw?.state,
    };
  }).toEqual({ version: 'removed-program', digitsDraw: false, digitsLabels: 0, digitsFrames: 0, samplesDraw: 'running' });
  await expect(page.locator('canvas')).toBeVisible();
  await waitForBlueprintDraw(page, { versions: { blueprint: fixture.version, frame: fixture.frameVersion } });
  const empty = await pixels(page, 'digits', undefined, false);
  try {
    expect(await empty.evaluate((image) => {
      for (let i = 0; i < image.px.length; i += 4) {
        const rgb = [image.px[i], image.px[i + 1], image.px[i + 2]];
        if (Math.max(...rgb) - Math.min(...rgb) > 50 && Math.max(...rgb) > 120) return true;
      }
      return false;
    }), 'the shared canvas no longer contains colored bars in the digits panel').toBe(false);
  } finally {
    await empty.dispose();
  }

  fixture.blueprint = blueprint;
  fixture.resources = resources;
  fixture.version = fixture.frameVersion = 'restored-program';
  await readyPrograms(page, ['digit_bars', 'probe_grid']);
});

test('a resource replacement at the same step changes the dashboard pixels', async ({ page }) => {
  const { fixture } = await openRecorded(page);
  const before = await pixels(page, 'samples');
  try {
    const originalStep = await before.evaluate((image) => image.programs[0].draw.resource_step);
    const atlas = fixture.resources.find((resource) => resource.key === 'probe_grid/atlas')!;
    const replacement = structuredClone(atlas);
    const bytes = Buffer.from(replacement.at.base64, 'base64');
    for (let offset = 0; offset < bytes.length; offset += 4) {
      bytes[offset] = 255 - bytes[offset];
      bytes[offset + 1] = 255 - bytes[offset + 1];
      bytes[offset + 2] = 255 - bytes[offset + 2];
    }
    replacement.at.base64 = bytes.toString('base64');
    replacement.at.serial = Math.max(...fixture.resources.map((resource) => resource.at.serial)) + 1;
    fixture.resources = fixture.resources.map((resource) => resource === atlas ? replacement : resource);
    fixture.frameVersion = 'same-step-replacement';
    await expect.poll(async () => {
      const after = await pixels(page, 'samples');
      try {
        expect(await after.evaluate((image) => image.programs[0].draw.resource_step)).toBe(originalStep);
        return await after.evaluate((after, before) => {
          let changedPixels = 0;
          for (let i = 0; i < after.px.length; i += 4)
            if (Math.abs(after.px[i] - before.px[i]) + Math.abs(after.px[i + 1] - before.px[i + 1]) +
                Math.abs(after.px[i + 2] - before.px[i + 2]) > 30) ++changedPixels;
          return changedPixels;
        }, before);
      } finally {
        await after.dispose();
      }
    }).toBeGreaterThan(100);
  } finally {
    await before.dispose();
  }
});

// ---- Continuous Channel: page-local state.set -> WGSL params and cursor scrubbing ----

const CHANNEL_PROBE_MANIFEST = {
  draw: {
    camera: 'pan_zoom',
    passes: [
      {
        blend: 'opaque',
        depth: 'none',
        fragment: 'quad_fs',
        kind: 'render',
        vertex: 'quad_vs',
        vertices: 6,
      },
    ],
  },
  name: 'channel_probe',
  params: [
    { default: 0.5, max: 1, min: 0, name: 'gain' },
    { max: 1, min: 0, name: 'invert', type: 'u32' },
  ],
  resources: [
    { count: 1, element: 'vec4<f32>', id: 'swatch', keep: 16, kind: 'buffer' },
  ],
  version: 1,
};

const QUAD_VERTEX_WGSL = `struct QuadOut {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}

@vertex
fn quad_vs(@builtin(vertex_index) v: u32) -> QuadOut {
    var pos = array<vec2<f32>, 6>(
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, -1.0), vec2<f32>(1.0, 1.0),
        vec2<f32>(-1.0, -1.0), vec2<f32>(1.0, 1.0), vec2<f32>(-1.0, 1.0),
    );
    var uvs = array<vec2<f32>, 6>(
        vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 0.0), vec2<f32>(1.0, 1.0),
        vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 1.0), vec2<f32>(0.0, 1.0),
    );
    var out: QuadOut;
    out.position = vec4<f32>(pos[min(v, 5u)], 0.0, 1.0);
    out.uv = uvs[min(v, 5u)];
    return out;
}

`;

const CHANNEL_PROBE_DRAW_WGSL = `${QUAD_VERTEX_WGSL}@fragment
fn quad_fs(in: QuadOut) -> @location(0) vec4<f32> {
    if (in.uv.x < 0.5) {
        var rgb = swatch[0].rgb * params.gain;
        if (params.invert != 0u) {
            rgb = vec3<f32>(1.0, 1.0, 1.0) - rgb;
        }
        return vec4<f32>(clamp(rgb, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
    }
    let cur = clamp(f32(caliper_view.step.x) / 40.0, 0.0, 1.0);
    let res = clamp(f32(caliper_view.step.z) / 40.0, 0.0, 1.0);
    let live = select(0.0, 1.0, caliper_view.step.w != 0u);
    return vec4<f32>(cur, res, live, 1.0);
}
`;

const SCENE_PANEL = { id: 'view', primitive: 'scene', title: 'Scene' };

function attachDrawProbe(blueprint: Json, panel: string, params: Json, manifest: Json = CHANNEL_PROBE_MANIFEST,
  draw = CHANNEL_PROBE_DRAW_WGSL): void {
  const body = `caliper-piece/1\n${JSON.stringify(manifest)}\n--- draw.wgsl ${Buffer.byteLength(draw)}\n${draw}`;
  const hash = `sha256:${createHash('sha256').update(body).digest('hex')}`;
  (blueprint.piece ??= []).push({ ...manifest, files: { draw } });
  (blueprint.program ??= []).push({ id: 'probe', panel, params, piece: { name: manifest.name, version: 1, from: 'inline', hash } });
}

function swatchResource(step: number, rgba: [number, number, number, number], serial = step + 1): ResourceVersion {
  const bytes = Buffer.alloc(16);
  rgba.forEach((channel, index) => bytes.writeFloatLE(channel, index * 4));
  return { step, serial, count: 1, stride: 16, width: 0, height: 0, format: '', base64: bytes.toString('base64') };
}

interface ProbeHistory {
  version: string;
  run: string;
  step: number;
  live: boolean;
  resources: ResourceVersion[];
}

function probeReply(instrument: string, blueprint: Json, states: Json, history: ProbeHistory, args: Json, keep = 16): Json {
  const steps = history.resources.map((resource) => resource.step);
  const first = steps[0];
  const latest = steps[steps.length - 1];
  // The app keeps the page cursor within its kept steps (session_page_snapshot.cpp).
  const pageStep = typeof args.cursor_step === 'number' ? Math.min(Math.max(args.cursor_step, first), latest) : args.cursor_step;
  const at = pageStep ?? (pageStep === null || history.live ? latest : history.step);
  return unchangedParts(snapshot(instrument, blueprint, {
    frame_version: `${history.version}:${args.cursor_step === undefined ? 'follow' : args.cursor_step}`,
    frame: {
      panels: blueprint.panel.map((panel: Json) => panelData(panel.id, panel.primitive)),
      states, run: history.run, page_step: pageStep,
      cursor: { step: history.step, first, latest, live: history.live, playing: false, speed: 10 },
      kept_steps: stepRuns(steps), resources: [resourceAt('probe/swatch', history.resources, at, keep)],
    },
  }), args);
}

test('a finished workspace with a busy panel keeps the accepted programs until its instrument draws', async ({ page }) => {
  const makeBlueprint = (program: string) => {
    const blueprint: Json = {
      caliper_blueprint: 4,
      instrument: { title: 'Workspace Display' },
      source: [{ id: 'probe_data', catalog: 'live:probe' }],
      panel: [{ id: 'view', primitive: 'scene' }, { id: 'details', primitive: 'text', options: { text: 'Details' } }],
    };
    attachDrawProbe(blueprint, 'view', { gain: 1, invert: 0 });
    blueprint.program[0].id = program;
    return blueprint;
  };
  const first = makeBlueprint('probe');
  const second = makeBlueprint('replacement_probe');
  const reply = (workspace: string, version: string, busy: boolean, args: Json) => {
    const original = workspace === 'a';
    const history = { version, run: 'same-run', step: 10, live: true, resources: [swatchResource(10, [1, 0, 0, 1])] };
    const answer = probeReply(INSTRUMENT_ID, original ? first : second, {}, history, {});
    answer.result.blueprint_version = workspace;
    const frame = answer.result.frame;
    frame.workspace_generation = workspace;
    frame.load = { state: 'finished', shaders: busy ? [0, 1] : null };
    if (!original) frame.resources[0].key = 'replacement_probe/swatch';
    if (busy) frame.panels[1] = panelData('details', 'text', [], {
      generation: 2, error: { code: 'resolve.busy', message: 'A loader is running.', where: 'worker' },
    });
    else if (!original) frame.panels[1].generation = 3;
    return unchangedParts(answer, args);
  };
  let answer = (args: Json) => reply('a', 'accepted', false, args);
  await mockApp(page, { session: true, snapshots: { '': (args) => answer(args) }, requests: [] });
  await openBlueprint(page, INSTRUMENT_ID);
  const active = async (version: string) => {
    await page.waitForFunction((wanted) => {
      const app = (window as any).caliperBlueprint?.debugState();
      return app?.page.frameVersion === `${wanted}:follow` && !app.page.covered &&
        app.page.programs.some((program: Json) => program.draw?.state === 'running') &&
        !(document.querySelector('#drawing') as HTMLElement).inert;
    }, version);
  };
  await active('accepted');
  const canvas = await page.locator('#canvas').elementHandle();

  // Observe a canvas submission after the busy replacement reaches the renderer.
  const watchStagedDraw = () => page.evaluate(() => {
    const browser = window as any;
    delete browser.stagedDraw;
    const acquire = GPUCanvasContext.prototype.getCurrentTexture;
    const submit = GPUQueue.prototype.submit;
    let staged = false;
    GPUCanvasContext.prototype.getCurrentTexture = function () {
      const texture = acquire.call(this);
      staged = this.canvas === document.querySelector('#canvas') && browser.caliperBlueprint.debugState().replacing;
      return texture;
    };
    GPUQueue.prototype.submit = function (commands) {
      submit.call(this, commands);
      if (!staged) return;
      staged = false;
      GPUCanvasContext.prototype.getCurrentTexture = acquire;
      GPUQueue.prototype.submit = submit;
      queueMicrotask(() => { browser.stagedDraw = browser.caliperBlueprint.debugState(); });
    };
  });
  const staged = async () => {
    const observed = await page.waitForFunction(() => (window as any).stagedDraw, null);
    const state = await observed.jsonValue();
    await observed.dispose();
    expect(state.page.workspaceGeneration).toBe('a');
    expect(state.page.covered).toBe(true);
    expect(state.page.terminalCover).toBe(false);
    expect(state.page.programs.map((program: Json) => program.id)).toEqual(['probe']);
  };
  const stageBusyWorkspace = async () => {
    // Keep the accepted page covered before the complete replacement arrives.
    // Its first submission can then exercise the runtime's busy panel cover.
    answer = (args) => {
      const pending = reply('b', 'incomplete', false, args);
      pending.result.frame.panels.pop();
      return pending;
    };
    await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.covered, null);
    await watchStagedDraw();
    answer = (args) => reply('b', 'busy', true, args);
    await staged();
  };

  await stageBusyWorkspace();
  answer = (args) => reply('a', 'accepted', false, args);
  await active('accepted');
  const recovered = await facts(page, true);
  expect(recovered.programs.map((program: Json) => [program.id, program.draw.resource_step])).toEqual([['probe', 10]]);

  await stageBusyWorkspace();
  answer = (args) => reply('b', 'ready', false, args);
  await active('ready');
  const ready = await facts(page, true);
  expect(ready.workspaceGeneration).toBe('b');
  expect(ready.programs.map((program: Json) => program.id)).toEqual(['replacement_probe']);
  expect(await canvas?.evaluate((element) => element === document.querySelector('#canvas'))).toBe(true);
});

async function sampleSceneRgb(
  page: Page, panel: string, fracX: number, fracY: number, scene?: string, requireProgram = true,
): Promise<[number, number, number]> {
  const cap = await pixels(page, panel, scene, requireProgram);
  try {
    return await cap.evaluate((img, [fx, fy]) => {
      const x = Math.min(img.w - 1, Math.floor(img.w * fx));
      const y = Math.min(img.h - 1, Math.floor(img.h * fy));
      const i = 4 * (y * img.w + x);
      return [img.px[i], img.px[i + 1], img.px[i + 2]] as [number, number, number];
    }, [fracX, fracY] as [number, number]);
  } finally {
    await cap.dispose();
  }
}

async function clickUiWidget(page: Page, panel: string, label: string, kind: 'button' | 'scene' = 'button'): Promise<void> {
  const match = await page.waitForFunction(({ panel, label, kind }) => {
    const canvas = document.querySelector('canvas');
    const ui = (window as any).caliperBlueprint?.debugState().page.uiPieces?.[panel];
    const widget = ui?.widgets.find((item: Json) => item.kind === kind && item.label === label);
    if (!canvas || !widget) return null;
    const bounds = canvas.getBoundingClientRect();
    const [x, y, w, h] = widget.rect;
    return { x: bounds.left + x + w / 2, y: bounds.top + y + h / 2 };
  }, { panel, label, kind });
  try {
    const target = (await match.jsonValue())!;
    await page.mouse.click(target.x, target.y, { delay: 40 });
    await page.mouse.move(1, 1);
  } finally {
    await match.dispose();
  }
}

function cursorLabel(step: number, live: boolean, playing: boolean): string {
  return `Cursor ${step} live=${live} playing=${playing}`;
}

async function expectCursor(
  page: Page, step: number, live: boolean, panels: string[],
  // Only Play starts playback. Only the embedded panel draws a resource with a shown step.
  { after, playing = false, shownStep = null }: { after?: number; playing?: boolean; shownStep?: number | null } = {},
): Promise<Json> {
  // The scene can advance while a script is suspended, and the result of that script comes first.
  // All panels must then publish the new cursor together.
  const { page: state } = await waitForBlueprintDraw(page, { pieces: panels, after });
  // The probe draws the resource at the cursor. Each script labels that same cursor.
  expect(state.cursor).toMatchObject({ step, live, playing });
  expect(state.programs.find((program: Json) => program.id === 'probe')?.draw?.resource_step).toBe(step);
  for (const id of panels) {
    expect(state.uiPieces[id]).toMatchObject({ shownStep, errorCard: false });
    expect(state.uiPieces[id].widgets).toEqual(expect.arrayContaining([
      expect.objectContaining({ label: cursorLabel(step, live, playing) }),
    ]));
  }
  return state;
}

test('page-local UI state.set updates WGSL numeric and boolean params on the next frame with zero HTTP writes', async ({ page }) => {
  const pageErrors: string[] = [];
  page.on('pageerror', (e) => pageErrors.push(e.message));

  const uiScript = `--!strict
local function draw(_ctx: UiContext): ()
    local raw_gain = state.get("gain")
    local g = if type(raw_gain) == "number" then raw_gain else 0.5
    local raw_inv = state.get("invert")
    local inv = if type(raw_inv) == "boolean" then raw_inv else false
    ui.text_mono(string.format("gain=%.2f inv=%s", g, tostring(inv)))
    if ui.button("Max Gain", 140, 28) then
        state.set("gain", 1.0)
    end
    if ui.button("Invert On", 140, 28) then
        state.set("invert", true)
    end
end
return { draw = draw }
`;

  const instId = 'channel_state_params';
  const blueprint: Json = {
    caliper_blueprint: 4,
    instrument: { title: 'Continuous State to WGSL Params' },
    state: [
      { id: 'gain', type: 'number', default: 0.5, min: 0.0, max: 1.0 },
      { id: 'invert', type: 'boolean', default: false },
    ],
    panel: [
      { id: 'ctrl', primitive: 'ui', title: 'Controls' },
      SCENE_PANEL,
    ],
    layout: { split: 'horizontal', ratio: 0.4, children: ['ctrl', 'view'] },
  };
  attachUiPiece(blueprint, 'ctrl', uiScript);
  attachDrawProbe(blueprint, 'view', { gain: { state: 'gain', default: 0.5 }, invert: { state: 'invert', default: 0 } });
  const states = { gain: 0.5, invert: false };
  const history = { version: 'state', run: 'probe-1', step: 10, live: true, resources: [swatchResource(10, [1, 0, 0, 1])] };
  const app = await openProgramPage(page, instId, (args) => probeReply(instId, blueprint, states, history, args), 960, 540);
  await readyPrograms(page, ['probe'], ['ctrl']);

  // Initial: red * 0.5 => (~128, 0, 0).
  const initial = await waitForBlueprintDraw(page, { pieces: ['ctrl'] });
  expect(initial.page.programs.find((p: Json) => p.id === 'probe').params).toMatchObject({ gain: 0.5, invert: 0 });
  const rgb0 = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  expect(rgb0).toEqual([expect.any(Number), expect.any(Number), expect.any(Number)]);
  expect(rgb0[0]).toBeGreaterThan(100);
  expect(rgb0[0]).toBeLessThan(160);
  expect(rgb0[1]).toBeLessThan(15);
  expect(rgb0[2]).toBeLessThan(15);

  // 1. Click "Max Gain" -> state.set("gain", 1.0) updates WGSL params.gain to 1.0 on the next animation frame.
  await clickUiWidget(page, 'ctrl', 'Max Gain');
  await expect.poll(async () => {
    const state = await facts(page);
    return [state.states?.gain, state.programs?.find((program: Json) => program.id === 'probe')?.params?.gain];
  }).toEqual([1, 1]);

  const rgbGain = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  expect(rgbGain[0]).toBeGreaterThan(235);
  expect(rgbGain[1]).toBeLessThan(15);
  expect(rgbGain[2]).toBeLessThan(15);

  // 2. Click "Invert On" -> boolean state.set("invert", true) converts to 1 and flips red -> cyan (~0, 255, 255).
  await clickUiWidget(page, 'ctrl', 'Invert On');
  await expect.poll(async () => {
    const state = await facts(page);
    return [state.states?.invert, state.programs?.find((program: Json) => program.id === 'probe')?.params?.invert];
  }).toEqual([true, 1]);

  const rgbInv = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  expect(rgbInv[0]).toBeLessThan(15);
  expect(rgbInv[1]).toBeGreaterThan(235);
  expect(rgbInv[2]).toBeGreaterThan(235);

  // Zero HTTP write commands sent to server (only viewer reads and WASM asset fetches).
  onlyReads(app);
  expect(pageErrors).toEqual([]);
});

test('page-local UI cursor.set, cursor.step, and cursor.follow scrub retained shader resources with zero HTTP writes', async ({ page }) => {
  // Luau can suspend a draw across browser refreshes. Only publication or failure ends the cursor wait.
  const pageErrors: string[] = [];
  page.on('pageerror', (e) => pageErrors.push(e.message));

  const scrubUiScript = `--!strict
local function draw(_ctx: UiContext): ()
    local cur = cursor.get()
    if not cur.has_history or cur.first ~= 10 or cur.latest ~= 30 or #cur.steps ~= 3 then
        error(string.format("unexpected cursor info first=%d latest=%d len=%d", cur.first, cur.latest, #cur.steps))
    end
    ui.small_button(string.format("Cursor %d live=%s playing=%s", cur.step, tostring(cur.live), tostring(cur.playing)))
    if ui.button("Step 10", 120, 26) then
        cursor.set(10)
    end
    if ui.button("Step +1", 120, 26) then
        cursor.step(1)
    end
    if ui.button("Follow Live", 120, 26) then
        cursor.follow()
    end
end
return { draw = draw }
`;

  const mirrorUiScript = `--!strict
local function draw(_ctx: UiContext): ()
    local cur = cursor.get()
    ui.small_button(string.format("Cursor %d live=%s playing=%s", cur.step, tostring(cur.live), tostring(cur.playing)))
end
return { draw = draw }
`;

  const instId = 'channel_cursor_scrub';
  const blueprint: Json = {
    caliper_blueprint: 4,
    instrument: { title: 'Continuous Cursor Scrubbing' },
    panel: [
      { id: 'scrubber', primitive: 'ui', title: 'Scrubber' },
      { id: 'mirror', primitive: 'ui', title: 'Mirror' },
      SCENE_PANEL,
    ],
    layout: {
      split: 'horizontal', ratio: 0.45,
      children: [{ split: 'vertical', ratio: 0.65, children: ['scrubber', 'mirror'] }, 'view'],
    },
  };
  attachUiPiece(blueprint, 'scrubber', scrubUiScript);
  attachUiPiece(blueprint, 'mirror', mirrorUiScript);
  attachDrawProbe(blueprint, 'view', { gain: 1, invert: 0 });
  const history = {
    version: 'scrub', run: 'probe-1', step: 30, live: true,
    resources: [
      swatchResource(10, [1, 0, 0, 1]),
      swatchResource(20, [0, 1, 0, 1]),
      swatchResource(30, [0, 0, 1, 1]),
    ],
  };
  const app = await openProgramPage(page, instId, (args) => probeReply(instId, blueprint, {}, history, args), 960, 540);
  const panels = ['scrubber', 'mirror'];
  await readyPrograms(page, ['probe'], panels);

  // Initial live state (step 30): left half blue (0, 0, 255), right half (30/40, 30/40, live=1).
  const initial = await expectCursor(page, 30, true, panels);
  expect(initial.cursor).toMatchObject({ step: 30, first: 10, latest: 30, live: true, keptSteps: [10, 20, 30] });
  const left30 = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  const right30 = await sampleSceneRgb(page, 'view', 0.75, 0.5);
  expect(left30[0]).toBeLessThan(15);
  expect(left30[1]).toBeLessThan(15);
  expect(left30[2]).toBeGreaterThan(235);
  expect(right30[0]).toBeGreaterThan(175);
  expect(right30[1]).toBeGreaterThan(175);
  expect(right30[2]).toBeGreaterThan(235);

  // 1. Click "Step 10" -> cursor.set(10): scene switches to red (step 10) and sibling mirror updates to step 10.
  await clickUiWidget(page, 'scrubber', 'Step 10');
  // Each cursor change requests a snapshot. Use the count from before the click, even if the reply already arrived.
  const first = await expectCursor(page, 10, false, panels, { after: initial.framesApplied });

  const left10 = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  const right10 = await sampleSceneRgb(page, 'view', 0.75, 0.5);
  expect(left10[0]).toBeGreaterThan(235);
  expect(left10[1]).toBeLessThan(15);
  expect(left10[2]).toBeLessThan(15);
  expect(Math.abs(right10[0] - 64)).toBeLessThan(15);
  expect(Math.abs(right10[1] - 64)).toBeLessThan(15);
  expect(right10[2]).toBeLessThan(15);

  // 2. Click "Step +1" -> cursor.step(1): advances to step 20 (green) on the next frame.
  await clickUiWidget(page, 'scrubber', 'Step +1');
  const next = await expectCursor(page, 20, false, panels, { after: first.framesApplied });

  const left20 = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  const right20 = await sampleSceneRgb(page, 'view', 0.75, 0.5);
  expect(left20[0]).toBeLessThan(15);
  expect(left20[1]).toBeGreaterThan(235);
  expect(left20[2]).toBeLessThan(15);
  expect(Math.abs(right20[0] - 128)).toBeLessThan(15);
  expect(Math.abs(right20[1] - 128)).toBeLessThan(15);
  expect(right20[2]).toBeLessThan(15);

  // 3. Click "Follow Live" -> cursor.follow(): returns to live step 30 (blue, live=1).
  await clickUiWidget(page, 'scrubber', 'Follow Live');
  await expectCursor(page, 30, true, panels, { after: next.framesApplied });

  const leftFollow = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  const rightFollow = await sampleSceneRgb(page, 'view', 0.75, 0.5);
  expect(leftFollow[0]).toBeLessThan(15);
  expect(leftFollow[1]).toBeLessThan(15);
  expect(leftFollow[2]).toBeGreaterThan(235);
  expect(rightFollow[0]).toBeGreaterThan(175);
  expect(rightFollow[1]).toBeGreaterThan(175);
  expect(rightFollow[2]).toBeGreaterThan(235);

  // Zero HTTP write commands sent to server (only viewer reads and WASM asset fetches).
  onlyReads(app);
  expect(pageErrors).toEqual([]);
});

test('each panel title shows the step of its data', async ({ page }, info) => {
  // Luau can suspend a draw across browser refreshes. Only publication or failure ends the wait.
  test.setTimeout(0);
  const instrument = 'title_steps';
  const blueprint: Json = {
    caliper_blueprint: 4,
    instrument: { title: 'Title Steps' },
    source: [{ id: 'scores', catalog: 'live:scores' }, { id: 'loss', catalog: 'live:loss' }],
    panel: [
      blueprintPanel('curve', 'series', 'Loss', { bind: { x: 'loss.step', y: 'loss.value' } }),
      blueprintPanel('evidence', 'ui', 'Evidence', { bind: { values: 'scores' } }),
      blueprintPanel('legend', 'ui', 'Evidence'),
    ],
    layout: { split: 'vertical', children: ['curve', 'evidence', 'legend'] },
  };
  // The pieces draw the same pixels at each step, thus only a title can change.
  const piece = "--!strict\nreturn { draw = function(_ctx: UiContext): () ui.text('Scores') end }\n";
  attachUiPiece(blueprint, 'evidence', piece);
  attachUiPiece(blueprint, 'legend', piece);
  const source = (id: string, slot: string, step?: number) =>
    ({ source: `live:${id}`, slot, state: 'ready', on_demand: false, ...(step === undefined ? {} : { step }) });
  const at = (version: string, step?: number, live = true) => (args: Json) => unchangedParts(snapshot(instrument, blueprint, {
    frame_version: version,
    frame: {
      run: 'run-1', run_state: { state: 'running', attached: true, control: false, params: [], actions: [] },
      cursor: { step: step ?? 0, first: 0, latest: live ? step ?? 0 : 20, live, playing: false, speed: 1 },
      panels: [
        // New data has a new generation. The page keeps the prepared panel of an equal one.
        panelData('curve', 'series', [columnSlot('x', 'loss.step', 'BIGINT', [1, 2]), columnSlot('y', 'loss.value', 'DOUBLE', [2, 1])],
          { generation: step ?? 1, sources: [source('loss', 'y', step)] }),
        panelData('evidence', 'ui', [], { generation: step ?? 1, sources: [source('scores', 'values', step)] }),
        panelData('legend', 'ui'),
      ],
    },
  }), args);
  let reply = at('no-step');
  await openProgramPage(page, instrument, (args) => reply(args), 600, 480);
  // Equal texts have equal pixels only when each title starts at a whole pixel.
  const unit = await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page?.unit, undefined, { timeout: 0 });
  await onePixelPerUnit(page, await unit.jsonValue());
  const drawn = async (version: string, step: number | null) => {
    // A suspended piece can still publish its frame of the previous data.
    await page.waitForFunction((step) => (window as any).caliperBlueprint.debugState().page.uiPieces?.evidence?.shownStep === step,
      step, { timeout: 0 });
    await waitForBlueprintDraw(page, { versions: { blueprint: 'b1', frame: version } });
    // The title of a held draw shows its time and Stop in place of the step, and each draw can be held on a slow computer.
    // Thus the pixels of each title come from the canvas in an animation frame in which the script of its panel is complete.
    const titles = await page.evaluate((step) => new Promise<Record<string, string>>((resolve) => {
      const debugState = () => (window as any).caliperBlueprint.debugState().page;
      const before = debugState().frames;
      const titles: Record<string, string> = {};
      requestAnimationFrame(function sample() {
        const { frames, panels, uiPieces } = debugState();
        const canvas = document.querySelector('canvas')!;
        const scale = canvas.width / canvas.getBoundingClientRect().width;
        for (const id of ['curve', 'evidence', 'legend']) {
          const ui = uiPieces[id];
          if (frames === before || titles[id] || (ui && (ui.state !== 'ready' || ui.shownStep !== (id === 'evidence' ? step : null)))) continue;
          const { x, y, w } = panels[id].rect;
          const copy = document.createElement('canvas');
          copy.width = Math.round(w * scale);
          copy.height = Math.round((panels[id].contentRect.y - y) * scale);
          copy.getContext('2d')!.drawImage(canvas, -Math.round(x * scale), -Math.round(y * scale));
          titles[id] = copy.toDataURL();
        }
        if (Object.keys(titles).length === 3) resolve(titles);
        else requestAnimationFrame(sample);
      });
    }), step);
    await page.screenshot({ path: shotPath(info, `title-steps-${version}`), timeout: 0 });
    return titles;
  };

  // Data without a step states none, as the panel without data.
  const none = await drawn('no-step', null);
  expect(none.evidence).toBe(none.legend);
  reply = at('first', 12);
  const first = await drawn('first', 12);
  expect(first.evidence).not.toBe(none.evidence);
  expect(first.curve).not.toBe(none.curve);
  expect(first.legend).toBe(none.legend);
  reply = at('second', 13);
  const second = await drawn('second', 13);
  expect(second.evidence).not.toBe(first.evidence);
  expect(second.curve).not.toBe(first.curve);
  expect(second.legend).toBe(none.legend);
  // The cursor of the app window is held at the same step, and the run goes on.
  reply = at('held', 13, false);
  const held = await drawn('held', 13);
  expect(held.evidence).toBe(second.evidence);
  expect(held.legend).toBe(none.legend);
});

test('page-local cursor.set({ playing = true }), live resume after cursor.follow(), and run restart update UI and WGSL { state: cursor }', async ({ page }) => {
  // Luau can suspend a draw across browser refreshes. Only publication or failure ends the wait.
  const pageErrors: string[] = [];
  page.on('pageerror', (e) => pageErrors.push(e.message));

  const cursorBoundManifest = {
    ...CHANNEL_PROBE_MANIFEST,
    name: 'cursor_param_probe',
    params: [
      { max: 100, min: 0, name: 'cursor_step' },
      { max: 1, min: 0, name: 'cursor_live', type: 'u32' },
    ],
  };

  const cursorBoundDrawWgsl = `${QUAD_VERTEX_WGSL}@fragment
fn quad_fs(in: QuadOut) -> @location(0) vec4<f32> {
    if (in.uv.x < 0.5) {
        return vec4<f32>(clamp(swatch[0].rgb, vec3<f32>(0.0), vec3<f32>(1.0)), 1.0);
    }
    let p_step = clamp(params.cursor_step / 40.0, 0.0, 1.0);
    let v_step = clamp(f32(caliper_view.step.x) / 40.0, 0.0, 1.0);
    let p_live = select(0.0, 1.0, params.cursor_live != 0u);
    return vec4<f32>(p_step, v_step, p_live, 1.0);
}
`;

  const scrubUiScript = `--!strict
local function draw(_ctx: UiContext): ()
    local cur = cursor.get()
    ui.small_button(string.format("Cursor %d live=%s playing=%s", cur.step, tostring(cur.live), tostring(cur.playing)))
    if ui.button("Play", 120, 26) then
        cursor.set({ playing = true, speed = 0.1 })
    end
    if ui.button("Step 10", 120, 26) then
        cursor.set(10)
    end
    if ui.button("Follow Live", 120, 26) then
        cursor.follow()
    end
end
return { draw = draw }
`;

  const mirrorUiScript = `--!strict
local function draw(_ctx: UiContext): ()
    local cur = cursor.get()
    local raw_pstep = params.get("p_step")
    local pstep = if type(raw_pstep) == "number" then raw_pstep else -1
    if math.abs(pstep - cur.step) > 0.5 then
        error(string.format("mirror param p_step=%.1f diverged from cur.step=%d", pstep, cur.step))
    end
    ui.small_button(string.format("Cursor %d live=%s playing=%s", cur.step, tostring(cur.live), tostring(cur.playing)))
end
return { draw = draw }
`;

  const instId = 'channel_cursor_live_resume';
  const blueprint: Json = {
    caliper_blueprint: 4,
    instrument: { title: 'Live Resume and Playback' },
    panel: [
      { id: 'scrubber', primitive: 'ui', title: 'Scrubber' },
      { id: 'mirror', primitive: 'ui', title: 'Mirror' },
      SCENE_PANEL,
    ],
    program: [{ id: 'mirror_prog', panel: 'mirror', params: { p_step: { state: 'cursor' } } }],
    layout: {
      split: 'horizontal', ratio: 0.45,
      children: [{ split: 'vertical', ratio: 0.65, children: ['scrubber', 'mirror'] }, 'view'],
    },
  };
  attachUiPiece(blueprint, 'scrubber', scrubUiScript);
  attachUiPiece(blueprint, 'mirror', mirrorUiScript, { params: [{ name: 'p_step' }] });
  attachDrawProbe(blueprint, 'view', {
    cursor_step: { state: 'cursor' }, cursor_live: { state: 'cursor', field: 'live' },
  }, cursorBoundManifest, cursorBoundDrawWgsl);
  const history: ProbeHistory = {
    version: 'first-run', run: 'probe-1', step: 30, live: true,
    resources: [
      swatchResource(10, [1, 0, 0, 1]), swatchResource(20, [0, 1, 0, 1]), swatchResource(30, [0, 0, 1, 1]),
    ],
  };
  const app = await openProgramPage(page, instId, (args) => probeReply(instId, blueprint, {}, history, args), 960, 540);
  // Both pieces read the same cursor. Only the mirror also checks its bound parameter.
  const panels = ['scrubber', 'mirror'];
  await readyPrograms(page, ['probe'], panels);

  // Each input or history change supplies a new snapshot. A pixel read leaves the snapshot in place.
  let applied = (await facts(page, true)).framesApplied;
  const checkCursor = async (step: number, live: boolean, playing: boolean, event: 'snapshot' | 'draw') => {
    const state = await expectCursor(page, step, live, panels, {
      playing, after: event === 'snapshot' ? applied : undefined,
    });
    applied = state.framesApplied;
    return state;
  };

  // Play detaches at the latest retained step. The flag must persist across the shader pixel read.
  await clickUiWidget(page, 'scrubber', 'Play');
  await checkCursor(30, false, true, 'snapshot');
  const rightPlay = await sampleSceneRgb(page, 'view', 0.75, 0.5);
  expect(rightPlay[2]).toBeLessThan(15);
  await checkCursor(30, false, true, 'draw');

  await clickUiWidget(page, 'scrubber', 'Step 10');
  await checkCursor(10, false, false, 'snapshot');

  // Eviction advances the floor of the same run while the page holds step 10.
  const beforeEviction = app.requests.length;
  history.resources = history.resources.slice(1);
  history.version = 'evicted';
  await checkCursor(20, false, false, 'snapshot');
  await expect.poll(() => app.requests.slice(beforeEviction).some(
    (request) => request.name === 'page.snapshot' && request.args.cursor_step === 20,
  ), { timeout: 0 }).toBe(true);

  await clickUiWidget(page, 'scrubber', 'Follow Live');
  await checkCursor(30, true, false, 'snapshot');

  // The next live step updates both UI pieces and both WGSL inputs.
  history.resources.push(swatchResource(40, [1, 1, 0, 1]));
  history.step = 40;
  history.version = 'live-40';
  await checkCursor(40, true, false, 'snapshot');

  const left40 = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  const right40 = await sampleSceneRgb(page, 'view', 0.75, 0.5);
  expect(left40[0]).toBeGreaterThan(235);
  expect(left40[1]).toBeGreaterThan(235);
  expect(left40[2]).toBeLessThan(15);
  expect(right40[0]).toBeGreaterThan(235); // params.cursor_step == 40
  expect(right40[1]).toBeGreaterThan(235); // caliper_view.step.x == 40
  expect(right40[2]).toBeGreaterThan(235); // params.cursor_live == 1

  // A new run drops the old cursor scope and draws its first resource.
  history.run = 'probe-2';
  history.step = 0;
  history.resources = [swatchResource(0, [0, 1, 1, 1], 42)];
  history.version = 'restarted';
  const restarted = await checkCursor(0, true, false, 'snapshot');
  expect(restarted.frameVersion).toBe('restarted:follow');
  const leftRestart = await sampleSceneRgb(page, 'view', 0.25, 0.5);
  const rightRestart = await sampleSceneRgb(page, 'view', 0.75, 0.5);
  expect(leftRestart[0]).toBeLessThan(15);
  expect(leftRestart[1]).toBeGreaterThan(235);
  expect(leftRestart[2]).toBeGreaterThan(235);
  expect(rightRestart[0]).toBeLessThan(15);
  expect(rightRestart[1]).toBeLessThan(15);
  expect(rightRestart[2]).toBeGreaterThan(235);

  onlyReads(app);
  expect(pageErrors).toEqual([]);
});

// ---- Embedded GPU scene views inside UI panels (scene.* and [draw] programs on ui panels) ----

test('embedded scene.points, scene.lines, scene.draw_* overlay, and GPU click inp.pick work inside a UI panel', async ({ page }) => {
  // Keep GPU readback pending across frames, as on a busy software adapter.
  await page.addInitScript(() => {
    const buffer = (globalThis as any).GPUBuffer;
    if (!buffer) return;
    const mapAsync = buffer.prototype.mapAsync;
    buffer.prototype.mapAsync = async function (...args: unknown[]) {
      await mapAsync.apply(this, args);
      for (let frame = 0; frame < 3; ++frame)
        await new Promise<void>((resolve) => requestAnimationFrame(() => resolve()));
    };
  });
  const pageErrors: string[] = [];
  page.on('pageerror', (e) => pageErrors.push(e.message));

  const uiScript = `--!strict
local function draw(_ctx: UiContext): ()
    local raw_idx = state.get("picked_idx")
    local idx = if type(raw_idx) == "number" then raw_idx else -1
    local raw_ent = state.get("picked_ent")
    local ent = if type(raw_ent) == "string" then raw_ent else ""
    ui.small_button(string.format("Pick %s:%d", ent, idx))
    if scene.begin("tour", 320, 240, { interactive = false, half_height = 1.0 }) then
        scene.points("pts", {
            xs = { 0.0 },
            ys = { 0.0 },
            colors = { theme.rgba(255, 40, 40, 255) },
            size = 24,
        })
        scene.lines("seg", {
            xs = { 0.4, 0.9 },
            ys = { 0.0, 0.0 },
            color = theme.rgba(40, 230, 70, 255),
            width = 10,
        })
        local ox, oy = scene.world_to_pixels(-0.5, 0.0)
        if math.abs(ox - 100.0) > 1.5 or math.abs(oy - 120.0) > 1.5 then
            error(string.format("expected viewport-local world_to_pixels (~100, 120), got (%.2f, %.2f)", ox, oy))
        end
        scene.draw_circle_filled(ox, oy, 14, theme.rgba(40, 120, 255, 255))
        scene.draw_rect(12, 12, 80, 40, theme.rgba(255, 220, 30, 255), 3)
        local inp = scene.finish()
        if inp.pick then
            state.set("picked_idx", inp.pick.index or -1)
            state.set("picked_ent", inp.pick.entity or "")
        end
    end
end
return { draw = draw }
`;

  const instId = 'ui_embedded_scene_pick';
  const blueprint: Json = {
    caliper_blueprint: 4,
    instrument: { title: 'UI Embedded Scene Pick' },
    state: [
      { id: 'picked_idx', type: 'integer', default: -1 },
      { id: 'picked_ent', type: 'text', default: '' },
    ],
    panel: [
      { id: 'viewer', primitive: 'ui', title: 'Embedded Scene' },
    ],
    layout: 'viewer',
  };
  attachUiPiece(blueprint, 'viewer', uiScript);
  const app = await openProgramPage(page, instId, (args) => unchangedParts(snapshot(instId, blueprint, {
    frame: {
      panels: [panelData('viewer', 'ui')],
      states: { picked_idx: -1, picked_ent: '' },
    },
  }), args), 640, 480);
  await readyPrograms(page, [], ['viewer']);
  await expect.poll(async () => {
    const ui = (await facts(page)).uiPieces?.viewer;
    return [ui?.sceneViewsDrawn, ui?.widgets?.some((widget: Json) => widget.kind === 'scene' && widget.label === 'tour')];
  }).toEqual([1, true]);

  // 1. Center (world 0, 0): red GPU points@1 disc.
  await expect.poll(async () => {
    const [r, g, b] = await sampleSceneRgb(page, 'viewer', 0.5, 0.5, 'tour', false);
    return r > 180 && g < 90 && b < 90;
  }, { message: 'red GPU points@1 disc at viewport center' }).toBe(true);

  // 2. Right side (world 0.65, 0 -> fracX = (0.65 / (4/3) + 1) / 2 = 0.74375): green GPU lines@1 segment.
  await expect.poll(async () => {
    const [r, g, b] = await sampleSceneRgb(page, 'viewer', 0.74375, 0.5, 'tour', false);
    return g > 160 && r < 100 && b < 110;
  }, { message: 'green GPU lines@1 segment at world (0.65, 0)' }).toBe(true);

  // 3. Left side (world -0.5, 0 -> fracX = (-0.5 / (4/3) + 1) / 2 = 0.3125): blue scene.draw_circle_filled overlay.
  await expect.poll(async () => {
    const [r, g, b] = await sampleSceneRgb(page, 'viewer', 0.3125, 0.5, 'tour', false);
    return b > 180 && r < 90 && g > 70 && g < 170;
  }, { message: 'blue scene.draw_circle_filled overlay at world (-0.5, 0)' }).toBe(true);

  // 3b. Top-left viewport-local border (x=52/320=0.1625, y=12/240=0.05): yellow scene.draw_rect border pixels.
  await expect.poll(async () => {
    const [r, g, b] = await sampleSceneRgb(page, 'viewer', 52 / 320, 12 / 240, 'tour', false);
    return r > 200 && g > 170 && b < 80;
  }, { message: 'yellow scene.draw_rect border pixels at viewport-local (52, 12)' }).toBe(true);

  // 4. Click viewport center -> WebGPU FramePick resolves inp.pick (index == 0, entity == "pts").
  await clickUiWidget(page, 'viewer', 'tour', 'scene');
  await expect.poll(async () => {
    const state = await facts(page);
    return {
      values: state.states,
      widget: state.uiPieces?.viewer?.widgets?.find((item: Json) => item.label === 'Pick pts:0')?.label,
    };
  }).toMatchObject({ values: { picked_idx: 0, picked_ent: 'pts' }, widget: 'Pick pts:0' });

  const finalUi = (await facts(page)).uiPieces.viewer;
  expect(finalUi.errorCard).toBe(false);
  expect(finalUi.commandsQueued).toBe(0);
  onlyReads(app);
  expect(pageErrors).toEqual([]);
});

// An instrument with one panel that draws a script.
function uiPanelBlueprint(id: string, title: string, script: string): Json {
  const blueprint: Json = { caliper_blueprint: 4, instrument: { title }, panel: [{ id, primitive: 'ui', title }], layout: id };
  attachUiPiece(blueprint, id, script);
  return blueprint;
}

test('embedded [draw] program targeting a UI panel responds immediately to local state.set and cursor.set', async ({ page }) => {
  // Luau can suspend a draw across browser refreshes. Only publication or failure ends the cursor wait.
  const pageErrors: string[] = [];
  page.on('pageerror', (e) => pageErrors.push(e.message));

  // The installed Stable Diffusion demo retains 51 PNDM evaluations.
  const retainedSteps = Array.from({ length: 51 }, (_, i) => i + 1);
  const drawManifest = { ...CHANNEL_PROBE_MANIFEST,
    resources: CHANNEL_PROBE_MANIFEST.resources.map((resource) =>
      ({ ...resource, keep: retainedSteps.length })),
  };
  const uiScript = `--!strict
local function draw(_ctx: UiContext): ()
    local raw_gain = state.get("gain")
    local g: number = if type(raw_gain) == "number" then raw_gain else 0.5
    local cur = cursor.get()
    ui.text_mono(string.format("gain=%.2f", g))
    ui.small_button(string.format("Cursor %d live=%s playing=%s", cur.step, tostring(cur.live), tostring(cur.playing)))
    if ui.button("Max Gain", 120, 26) then
        state.set("gain", 1.0)
    end
    ui.same_line()
    if ui.button("Step 10", 120, 26) then
        cursor.set(10)
    end
    ui.same_line()
    if ui.button("Step 1", 82, 26) then
        cursor.set(1)
    end
    ui.same_line()
    if ui.button("Next", 72, 26) then
        cursor.step(1)
    end
    ui.same_line()
    if ui.button("Previous", 86, 26) then
        cursor.step(-1)
    end
    if scene.begin("shader_vp", 320, 200, { interactive = false, program = "probe" }) then
        scene.finish()
    end
end
return { draw = draw }
`;

  const instId = 'ui_embedded_draw_program';
  const blueprint = uiPanelBlueprint('combo', 'Combo Panel', uiScript);
  blueprint.state = [{ id: 'gain', type: 'number', default: 0.5, min: 0, max: 1 }];
  attachDrawProbe(blueprint, 'combo', { gain: { state: 'gain', default: 0.5 }, invert: 0 }, drawManifest);
  const history: ProbeHistory = {
    version: 'embedded', run: 'embedded-run', step: 20, live: false,
    resources: retainedSteps.map((step) => swatchResource(step, step === 10 ? [0, 1, 0, 1] : [1, 0, 0, 1])),
  };
  const app = await openProgramPage(page, instId,
    (args) => probeReply(instId, blueprint, { gain: 0.5 }, history, args, retainedSteps.length), 640, 480);
  await readyPrograms(page, ['probe'], ['combo']);
  await expect.poll(async () => (await facts(page)).uiPieces?.combo?.sceneViewsDrawn).toBe(1);

  // Initial: step 20 red * 0.5 => (~128, 0, 0) on the left half of shader_vp.
  await expect.poll(async () => {
    const [r, g, b] = await sampleSceneRgb(page, 'combo', 0.25, 0.5, 'shader_vp');
    return r > 100 && r < 160 && g < 15 && b < 15;
  }, { message: 'initial embedded shader renders red * 0.5' }).toBe(true);

  // 1. Click "Max Gain" -> state.set("gain", 1.0) updates embedded WebGPU shader pixels to full red (~255, 0, 0).
  await clickUiWidget(page, 'combo', 'Max Gain');
  await expect.poll(async () => {
    const state = await facts(page);
    return [state.states?.gain, state.programs?.find((program: Json) => program.id === 'probe')?.params?.gain];
  }).toEqual([1, 1]);

  await expect.poll(async () => {
    const [r, g, b] = await sampleSceneRgb(page, 'combo', 0.25, 0.5, 'shader_vp');
    return r > 235 && g < 15 && b < 15;
  }, { message: 'state.set(gain, 1.0) updates embedded shader pixels to full red' }).toBe(true);

  // 2. Click "Step 10" -> same-WASM-instance cursor.set(10) scrubs embedded shader immediately to green (~0, 255, 0).
  // Take the count before input. The embedded probe must show the resource at the requested step.
  const after = (await facts(page, true)).framesApplied;
  await clickUiWidget(page, 'combo', 'Step 10');
  await expectCursor(page, 10, false, ['combo'], { after, shownStep: 10 });

  await expect.poll(async () => {
    const [r, g, b] = await sampleSceneRgb(page, 'combo', 0.25, 0.5, 'shader_vp');
    return r < 15 && g > 235 && b < 15;
  }, { message: 'cursor.set(10) scrubs embedded shader pixels to green' }).toBe(true);

  // Observe the module's own facts on every animation frame across each scrub.
  const observer = await page.evaluateHandle(() => {
    const frames: { frame: number; cursor: number; state: string; shown: number | null;
      partial: boolean; held: boolean; resource: number | null }[] = [];
    let pending = requestAnimationFrame(function sample() {
      const state = (window as any).caliperBlueprint.debugState().page;
      const ui = state.uiPieces?.combo;
      if (ui && state.frames !== frames.at(-1)?.frame) {
        const program = state.programs.find((entry: Json) => entry.id === 'probe');
        frames.push({ frame: state.frames, cursor: state.cursor.step, state: ui.state, shown: ui.shownStep,
          partial: ui.partialFrame, held: ui.heldMark, resource: program?.draw?.resource_step ?? null });
      }
      pending = requestAnimationFrame(sample);
    });
    return { frames, stop: () => cancelAnimationFrame(pending) };
  });
  try {
    let previous = 10;
    let afterFrame = (await facts(page)).frames;
    const scrubs = [...retainedSteps, ...retainedSteps.slice(0, -1).reverse()];
    for (const [index, requested] of scrubs.entries()) {
      const action = index === 0 ? 'Step 1' : (requested > previous ? 'Next' : 'Previous');
      await clickUiWidget(page, 'combo', action);
      const complete = await page.waitForFunction(({ observed, requested, afterFrame }) => observed.frames.find((entry) =>
        entry.frame > afterFrame && entry.cursor === requested && entry.state === 'ready' && entry.shown === requested)?.frame,
      { observed: observer, requested, afterFrame });
      const throughFrame = await complete.jsonValue() as number;
      await complete.dispose();
      const frames = await observer.evaluate(({ frames }, { afterFrame, throughFrame }) =>
        frames.filter(({ frame }) => frame > afterFrame && frame <= throughFrame), { afterFrame, throughFrame });
      const firstRequest = frames.findIndex((frame) => frame.cursor === requested);
      expect(firstRequest, `the input frame for step ${requested}`).toBeGreaterThanOrEqual(0);
      const firstComplete = frames.findIndex((frame, index) =>
        index >= firstRequest && frame.shown === requested && frame.state === 'ready');
      expect(firstComplete, `the first complete frame for step ${requested}`).toBeGreaterThanOrEqual(firstRequest);
      const input = frames[firstRequest];
      // The draw that emits cursor.set/step can still be the prior complete frame.
      const firstChecked = input.state === 'ready' && input.shown === previous ? firstRequest + 1 : firstRequest;
      for (let index = firstChecked; index < firstComplete; index++) {
        const frame = frames[index];
        if (index > firstRequest) expect(frame.frame).toBe(frames[index - 1].frame + 1);
        expect(frame).toMatchObject({ shown: previous, partial: false, held: true });
        expect([previous, requested]).toContain(frame.resource);
      }
      const published = frames[firstComplete];
      if (firstComplete > firstRequest) expect(published.frame).toBe(frames[firstComplete - 1].frame + 1);
      expect(published).toMatchObject({ state: 'ready', shown: requested, partial: false, held: false, resource: requested });
      previous = requested;
      afterFrame = throughFrame;
    }
  } finally {
    await observer.evaluate(({ stop }) => stop());
    await observer.dispose();
  }

  const finalUi = (await facts(page)).uiPieces.combo;
  expect(finalUi.errorCard).toBe(false);
  expect(finalUi.commandsQueued).toBe(0);
  onlyReads(app);
  expect(pageErrors).toEqual([]);
});

// The data follows the pointer with the replies. The page of a viewer moves its own cursor and asks for the step. The page
// of the person sends its step to the app, whose next frame has it. The replies wait for events of this test, so that the
// order of the pointer and the replies is the same in each run.
for (const person of [false, true]) test(`a drag of the step slider follows the pointer through normal, late and withheld replies ${
  person ? 'in the page of the person' : 'in the page of a viewer'}`, async ({ page }) => {
  test.setTimeout(0);
  const retainedSteps = Array.from({ length: 51 }, (_, i) => i + 1);
  const drawManifest = { ...CHANNEL_PROBE_MANIFEST,
    resources: CHANNEL_PROBE_MANIFEST.resources.map((resource) => ({ ...resource, keep: retainedSteps.length })),
  };
  // The script keeps a value for each step of the cursor, as a chart that keeps its curve does. The canvas starts at
  // the left end of the slider and gives the pointer position that this frame read.
  const uiScript = `--!strict
local kept, kept_step = -1, -1
local function draw(ctx: UiContext): ()
    local cur = cursor.get()
    local value = sources.tensor("value")
    local data = if value then value.values[1] else -1
    if cur.step ~= kept_step then kept, kept_step = data, cur.step end
    ui.set_next_width(500)
    local step, changed = ui.slider_int("##step", cur.step, 1, 51)
    if changed then cursor.set(step) end
    canvas.begin("pointer", 1, 1)
    local pointer = canvas.local_pointer().x
    canvas.finish()
    ui.small_button(string.format("Data %d Label %d Cursor %d Kept %d Handle %d Pointer %d", data, ctx.step or -1, cur.step, kept, step, pointer))
    if scene.begin("shader_vp", 320, 200, { interactive = false, program = "probe" }) then
        scene.finish()
    end
end
return { draw = draw }
`;
  const instId = 'ui_step_slider';
  const blueprint = uiPanelBlueprint('scrub', 'Step Slider', uiScript);
  bindUiFixtureSlots(blueprint, 'scrub', ['value']);
  attachDrawProbe(blueprint, 'scrub', { gain: 1, invert: 0 }, drawManifest);
  const history: ProbeHistory = {
    version: 'slider', run: 'slider-run', step: 40, live: false,
    resources: retainedSteps.map((step) => swatchResource(step, [step / 51, 0, 0, 1])),
  };

  // Each reply waits for this number of later pointer moves, or for the release of the pointer.
  let waitMoves = 0;
  let moves = 0;
  let open = 0;
  let inFlight = 0;
  const waiting: { moves: number; go: () => void }[] = [];
  const letGo = (all = false) => {
    for (let i = waiting.length - 1; i >= 0; i--) if (all || waiting[i].moves <= moves) waiting.splice(i, 1)[0].go();
  };
  const replied: number[] = [];
  const late = async () => {
    if (waitMoves > 0) await new Promise<void>((go) => { waiting.push({ moves: moves + waitMoves, go }); });
  };
  // The app of the person: it counts the completed commands, and a new number answers a held request.
  let number = 0, sending = 0, sent = 0, mostSending = 0;
  let answerHeld = () => {};
  let changed: Promise<void>;
  const publish = () => {
    answerHeld();
    changed = new Promise((resolve) => { answerHeld = resolve; });
  };
  publish();
  const complete = async (name: string, args: Json) => {
    if (name !== 'cursor.set') return { body: { id: name, ok: false, error: { code: 'test', message: name, where: '' } } };
    mostSending = Math.max(mostSending, ++sending);
    sent++;
    const steps = history.resources.map((resource) => resource.step);
    history.step = steps.reduce((best, step) => Math.abs(step - args.step) < Math.abs(best - args.step) ? step : best);
    const answered = String(++number);
    publish();
    await late();
    sending--;
    return { body: { id: name, ok: true, result: { cursor: { step: history.step } } }, headers: { 'X-Caliper-Completed': answered } };
  };
  const app = await openProgramPage(page, instId, async (args) => {
    inFlight = Math.max(inFlight, ++open);
    const version = () => `${history.version}:follow:${history.step}`;
    if (person && args.follow && args.known_frame === version() && args.known_completed === number) await changed;
    const now = { ...history }, published = { version: version(), number };
    await late();
    open--;
    const reply = probeReply(instId, blueprint, {}, now, person ? {} : args, retainedSteps.length);
    const step = args.cursor_step ?? now.step;
    if (person) {
      Object.assign(reply.result, { frame_version: published.version, completed: published.number });
      unchangedParts(reply, args);
    }
    if (reply.result.frame) {
      replied.push(step);
      reply.result.frame.panels = [panelData('scrub', 'ui', [tensorSlot('value', 'value', f64([step]))], {
        generation: step, sources: [{ source: 'value', slot: 'value', state: 'ready', on_demand: false, step }],
      })];
    }
    return reply;
  }, 640, 480, person ? complete : undefined);
  await readyPrograms(page, ['probe'], ['scrub']);

  const observer = await page.evaluateHandle(() => {
    type Frame = { frame: number; cursor: number; shown: number; drawn: number[]; swatch: number; mark: boolean; partial: boolean };
    const frames: Frame[] = [];
    const pixel = document.createElement('canvas').getContext('2d', { willReadFrequently: true })!;
    // The red of the left half of the scene is 5 for each step.
    const swatch = (rect: number[]) => {
      const canvas = document.querySelector('canvas')!;
      const bounds = canvas.getBoundingClientRect();
      pixel.drawImage(canvas, (rect[0] + rect[2] / 4) * canvas.width / bounds.width, (rect[1] + rect[3] / 2) * canvas.height / bounds.height,
        1, 1, 0, 0, 1, 1);
      return Math.round(pixel.getImageData(0, 0, 1, 1).data[0] / 5);
    };
    let pending = requestAnimationFrame(function sample() {
      const state = (window as any).caliperBlueprint.debugState().page;
      const ui = state.uiPieces?.scrub;
      const drawn = ui?.widgets.find((widget: Json) => widget.label.startsWith('Data '))?.label.match(/-?\d+/g).map(Number);
      if (drawn && state.frames !== frames.at(-1)?.frame)
        frames.push({ frame: state.frames, cursor: state.cursor.step, shown: ui.shownStep, drawn,
          swatch: swatch(ui.widgets.find((widget: Json) => widget.kind === 'scene').rect), mark: ui.heldMark, partial: ui.partialFrame });
      pending = requestAnimationFrame(sample);
    });
    return { frames, stop: () => cancelAnimationFrame(pending) };
  });
  // The page lists the widgets of a complete draw only. A script that does not finish in one display frame lists none.
  let place: number[] = [];
  await expect.poll(async () => {
    const { widgets } = (await facts(page, true)).uiPieces.scrub;
    place = widgets.find((widget: Json) => widget.label === '##step')?.rect ?? [];
    return place.length;
  }, { message: 'the page lists the step slider' }).toBe(4);
  const [x, y, w, h] = place;
  const slider = { x, y: y + h / 2, w };
  const { unit } = (await pageState(page)).page;
  const at = sliderPlace(slider, unit, retainedSteps.length);
  // The page reads a press and the next move in two script frames, and a frame that started before them can end after them.
  const pointerFrame = async (step: number, act: () => Promise<void>) => {
    const before = await observer.evaluate(({ frames }) => frames.length);
    await act();
    const seen = await page.waitForFunction(({ observed: { frames }, before, x }) =>
      frames.slice(before).find(({ drawn }) => Math.abs(drawn[5] - x) < 2),
    { observed: observer, before, x: (at(step) - slider.x) / unit }, { timeout: 0 });
    return await seen.jsonValue() as { drawn: number[] };
  };
  const moveTo = async (step: number, title: string) => {
    const { drawn } = await pointerFrame(step, async () => {
      await page.mouse.move(at(step), slider.y);
      moves++;
      letGo();
    });
    expect(drawn[4], `${title}: handle after the move to step ${step}`).toBe(step);
  };

  const release = async (step: number) => {
    await page.mouse.up();
    waitMoves = 0;
    letGo(true);
    await page.waitForFunction(({ observed, step }) => {
      const last = observed.frames.at(-1)!;
      return last.shown === step && last.cursor === step && last.drawn.slice(0, 5).every((drawn) => drawn === step) && !last.mark;
    }, { observed: observer, step }, { timeout: 0 });
  };

  try {
    const from = history.step;
    for (const [name, wait] of [['normal', 0], ['late', 3], ['withheld', Infinity]] as const) {
      for (const [to, stride] of [[from - 24, -2], [from, 2]]) {
        const start = to < from ? from : from - 24;
        const title = `${name} replies, step ${start} to ${to}`;
        const begin = await observer.evaluate(({ frames }) => frames.length);
        const asked = replied.length, before = sent;
        await page.mouse.move(at(start), slider.y);
        await page.mouse.down();
        waitMoves = wait;
        for (let step = start + stride; stride < 0 ? step >= to : step <= to; step += stride) {
          // The handle is at the pointer before the next move, also while the reply waits.
          await moveTo(step, title);
        }
        await release(to);

        const frames = await observer.evaluate(({ frames }, begin) => frames.slice(begin), begin);
        const shown: number[] = [];
        let handle = start;
        for (const frame of frames) {
          const [data, label, cursor, kept, drawnHandle] = frame.drawn;
          expect([data, label, cursor, kept, frame.swatch, frame.partial], `${title}: frame ${frame.frame}`)
            .toEqual([frame.shown, frame.shown, frame.shown, frame.shown, frame.shown, false]);
          // The frame that moves the handle is drawn before the page asks for the new step.
          expect(frame.mark || drawnHandle === data || drawnHandle !== handle, `${title}: frame ${frame.frame} states its step`).toBe(true);
          handle = drawnHandle;
          if (shown.at(-1) !== data) shown.push(data);
        }
        // The panel shows the replies in the order of their requests.
        const order = [start, ...replied.slice(asked)];
        let place = 0;
        for (const step of shown) {
          place = order.indexOf(step, place);
          expect(place, `${title}: step ${step} of ${shown} in the order of the requests ${order}`).toBeGreaterThanOrEqual(0);
        }
        if (name === 'withheld') expect(shown.length, `${title}: ${shown}`).toBeLessThanOrEqual(3);
        else expect(shown.length, `${title}: ${shown}`).toBeGreaterThan(3);
        // While an answer waits, one newest step waits behind it, and no list of steps grows.
        if (person && name === 'withheld') expect(sent - before, `${title}: commands`).toBeLessThanOrEqual(2);
      }
    }
    // This run keeps each third step only. The slider ends at the step of the data, and not at its own step.
    history.version = 'spaced';
    history.resources = history.resources.filter(({ step }) => step % 3 === 1);
    publish();
    await page.waitForFunction((count) => (window as any).caliperBlueprint.debugState().page.cursor.keptSteps.length === count,
      history.resources.length, { timeout: 0 });
    await page.mouse.move(at(from), slider.y);
    await page.mouse.down();
    waitMoves = Infinity;
    await moveTo(20, 'spaced steps');
    await release(19);
    // The nearest kept step is the shown one, thus no new frame comes. The slider still returns to it.
    // The pointer was at 20 before this press. A frame from that time must not count as the next move.
    await pointerFrame(19, async () => {
      await page.mouse.move(at(19), slider.y);
      await page.mouse.down();
    });
    waitMoves = Infinity;
    await moveTo(20, 'spaced steps, shown step');
    await release(19);
  } finally {
    letGo(true);
    await observer.evaluate(({ stop }) => stop());
    await observer.dispose();
  }
  expect(inFlight, 'snapshot requests in flight').toBe(1);
  if (person) expect(mostSending, 'cursor commands in flight').toBe(1);
  else onlyReads(app);
});

// This loop needs more than one display frame.
const SLOW_LUAU = `local total = 0
    for _i = 1, 2000000 do
        total += 1
    end`;

test('a slow panel shows a new live step after the draw that the step met', async ({ page }) => {
  const instId = 'ui_slow_live_step';
  const blueprint = uiPanelBlueprint('slow', 'Slow Live Step', `--!strict
return { draw = function(_ctx: UiContext)
    local cur = cursor.get()
    ${SLOW_LUAU}
    ui.small_button(string.format("Cursor %d live=%s playing=%s", cur.step, tostring(cur.live), tostring(cur.playing)))
end }
`);
  blueprint.panel.push(SCENE_PANEL);
  blueprint.layout = { split: 'horizontal', ratio: 0.5, children: ['slow', 'view'] };
  attachDrawProbe(blueprint, 'view', { gain: 1, invert: 0 });
  const history: ProbeHistory = {
    version: 'live-30', run: 'slow-run', step: 30, live: true, resources: [swatchResource(30, [0, 0, 1, 1])],
  };
  let advance = false;
  const app = await openProgramPage(page, instId, async (args) => {
    if (advance) {
      // The new step arrives while the script still draws step 30.
      await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.uiPieces.slow.state === 'held');
      Object.assign(history, { version: 'live-40', step: 40, resources: [...history.resources, swatchResource(40, [1, 1, 0, 1])] });
      advance = false;
    }
    return probeReply(instId, blueprint, {}, history, args);
  }, 960, 540);
  const first = await expectCursor(page, 30, true, ['slow']);
  advance = true;
  await expectCursor(page, 40, true, ['slow'], { after: first.framesApplied });
  onlyReads(app);
});

test('a drag of the step slider shows each complete result of a script that needs several display frames', async ({ page }) => {
  test.setTimeout(0);
  const retainedSteps = Array.from({ length: 51 }, (_, i) => i + 1);
  // The number of the draw shows a complete result that never came to the page.
  const uiScript = `--!strict
local draws = 0
local function draw(_ctx: UiContext): ()
    local value = sources.tensor("value")
    local data = if value then value.values[1] else -1
    ui.set_next_width(500)
    local step, changed = ui.slider_int("##step", cursor.get().step, 1, 51)
    if changed then cursor.set(step) end
    ${SLOW_LUAU}
    draws += 1
    ui.small_button(string.format("Draw %d Data %d Handle %d", draws, data, step))
end
return { draw = draw }
`;
  const instId = 'ui_slow_step_slider';
  const blueprint = uiPanelBlueprint('slow', 'Slow Step Slider', uiScript);
  bindUiFixtureSlots(blueprint, 'slow', ['value']);
  const history: ProbeHistory = {
    version: 'slow', run: 'slow-run', step: 40, live: false,
    resources: retainedSteps.map((step) => swatchResource(step, [step / 51, 0, 0, 1])),
  };
  const replied: number[] = [];
  let pressed = false;
  const app = await openProgramPage(page, instId, async (args) => {
    // During the drag, each reply arrives while the script draws an earlier step.
    if (pressed) {
      await page.waitForFunction(() => (window as any).caliperBlueprint.debugState().page.uiPieces.slow.state === 'held', undefined, { timeout: 0 });
    }
    const reply = probeReply(instId, blueprint, {}, { ...history }, args, retainedSteps.length);
    if (reply.result.frame) {
      const step = args.cursor_step ?? history.step;
      replied.push(step);
      reply.result.frame.panels = [panelData('slow', 'ui', [tensorSlot('value', 'value', f64([step]))], {
        generation: step, sources: [{ source: 'value', slot: 'value', state: 'ready', on_demand: false, step }],
      })];
    }
    return reply;
  }, 640, 480);
  await page.waitForFunction(() => (window as any).caliperBlueprint?.debugState().page?.uiPieces?.slow?.frames > 0, undefined, { timeout: 0 });

  const observer = await page.evaluateHandle(() => {
    type Result = { draw: number; data: number; handle: number };
    const results: Result[] = [];
    const seen = { slider: [] as number[], met: 0, snapshots: 0, held: false, mark: false };
    let pending = requestAnimationFrame(function sample() {
      const state = (window as any).caliperBlueprint.debugState().page;
      const ui = state.uiPieces.slow;
      const slider = ui.widgets.find((widget: Json) => widget.label === '##step');
      const label = ui.widgets.find((widget: Json) => widget.label.startsWith('Draw '))?.label;
      const held = ui.state === 'held';
      if (held && seen.held && state.snapshots !== seen.snapshots) seen.met++;
      Object.assign(seen, { held, mark: ui.heldMark, snapshots: state.snapshots, slider: slider?.rect ?? seen.slider });
      if (label) {
        const [draw, data, handle] = label.match(/-?\d+/g).map(Number);
        if (draw !== results.at(-1)?.draw) results.push({ draw, data, handle });
      }
      pending = requestAnimationFrame(sample);
    });
    return { results, seen, stop: () => cancelAnimationFrame(pending) };
  });
  try {
    const [x, y, w, h] = await (await page.waitForFunction(({ seen }) => seen.slider.length && seen.slider, observer, { timeout: 0 })).jsonValue() as number[];
    const at = sliderPlace({ x, w }, (await pageState(page)).page.unit, retainedSteps.length);
    await page.mouse.move(at(40), y + h / 2);
    await page.mouse.down();
    pressed = true;
    const last = 32;
    for (let step = 38; step >= last; step -= 2) {
      await page.mouse.move(at(step), y + h / 2);
      await page.waitForFunction(({ observed, step }) => observed.results.at(-1)?.handle === step, { observed: observer, step }, { timeout: 0 });
    }
    pressed = false;
    await page.mouse.up();
    await page.waitForFunction(({ observed: { results, seen }, last }) => {
      const result = results.at(-1)!;
      return result.data === last && result.handle === last && !seen.mark;
    }, { observed: observer, last }, { timeout: 0 });

    const { results, met } = await observer.evaluate(({ results, seen }) => ({ results, met: seen.met }));
    expect(met, 'replies that arrived during a draw').toBeGreaterThan(0);
    expect(results.map(({ draw }) => draw), 'complete draws on the page').toEqual(results.map((_, i) => results[0].draw + i));
    // The panel shows the replies in their order. Each draw starts with the newest reply, thus a reply that
    // arrives before the next draw replaces the step of the reply before it.
    const shown = results.map(({ data }) => data).filter((step, i, all) => step !== all[i - 1]);
    expect(shown).toEqual([...new Set(replied)].filter((step) => shown.includes(step)));
  } finally {
    await observer.evaluate(({ stop }) => stop());
    await observer.dispose();
  }
  onlyReads(app);
});
