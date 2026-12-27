// Browser verifier for viewer_driver.py. The app serves the instrument page in Chromium.
// In programs mode, verify the scene programs' draw state and compare the drawn panels with their backgrounds.
// In not-open mode, read the banner and the state of every panel.
// In session mode, sample a submitted canvas draw, press another tab of the page and follow the tab
// that the app window opens, on the same document. In run-again mode, follow the replacement run, and
// then press or follow each tab. The driver sends the link, the tabs and the change on standard input.
// Each step prints one line when it starts, thus the last line names the step that a waiting page has reached.
import path from 'node:path';
import { writeFile } from 'node:fs/promises';
import { createRequire } from 'node:module';
import { createInterface } from 'node:readline';
import { pathToFileURL } from 'node:url';

export function redactCredentials(text) {
  return text.replace(/([?&]token=)[^&#\s"'<>]+/gi, '$1[redacted]')
    .replace(/\bBearer\s+[\w-]+/gi, 'Bearer [redacted]');
}

export const step = (text) => console.log(`[step] ${text}`);

// Print each console message when it arrives, and keep it for the result.
export function recordConsole(page, lines) {
  const record = (line) => {
    lines.push(line);
    console.log(line);
  };
  page.on('console', (m) => record(`[${m.type()}] ${redactCredentials(m.text())}`));
  page.on('pageerror', (e) => record(`[pageerror] ${redactCredentials(e.message)}`));
}

// The WebGPU canvas keeps its texture only through the task that draws it.
// Copy the panel content after the module's frame callback in that task.
export function installPanelPixelProbe({ rectKey, tolerance, submittedDraws = false }) {
  const raf = window.requestAnimationFrame.bind(window);
  const probe = document.createElement('canvas');
  const context = probe.getContext('2d', { willReadFrequently: true });
  let sample;
  let lastFrame;
  let submittedCanvas;
  let readSubmission;

  // The page keeps the state of its last draw from the first read on. This read comes before any step of a test.
  const readState = () => {
    if (window.caliperBlueprint?.debugState().page.covered === undefined) raf(readState);
  };
  readState();

  if (submittedDraws && typeof GPUCanvasContext !== 'undefined') {
    // Follow the canvas attachment through the command buffer. The scene
    // programs can submit offscreen work even when the page draw skips.
    const textures = new WeakMap();
    const views = new WeakMap();
    const encoders = new WeakMap();
    const buffers = new WeakMap();
    const getTexture = GPUCanvasContext.prototype.getCurrentTexture;
    GPUCanvasContext.prototype.getCurrentTexture = function (...args) {
      const texture = getTexture.apply(this, args);
      textures.set(texture, this.canvas);
      return texture;
    };
    const createView = GPUTexture.prototype.createView;
    GPUTexture.prototype.createView = function (...args) {
      const view = createView.apply(this, args);
      if (textures.has(this)) views.set(view, textures.get(this));
      return view;
    };
    const begin = GPUCommandEncoder.prototype.beginRenderPass;
    GPUCommandEncoder.prototype.beginRenderPass = function (descriptor) {
      const pass = begin.call(this, descriptor);
      for (const attachment of descriptor.colorAttachments) {
        const canvas = views.get(attachment?.view);
        if (canvas) encoders.set(this, canvas);
      }
      return pass;
    };
    const finish = GPUCommandEncoder.prototype.finish;
    GPUCommandEncoder.prototype.finish = function (...args) {
      const buffer = finish.apply(this, args);
      if (encoders.has(this)) buffers.set(buffer, encoders.get(this));
      return buffer;
    };
    const submit = GPUQueue.prototype.submit;
    GPUQueue.prototype.submit = function (commands) {
      submit.call(this, commands);
      for (const command of commands) {
        const canvas = buffers.get(command);
        if (canvas) submittedCanvas = canvas;
      }
    };
  }

  window.requestAnimationFrame = (callback) => raf((t) => {
    submittedCanvas = undefined;
    callback(t);
    if (!sample && !(readSubmission && submittedCanvas)) return;
    const canvas = document.querySelector('#canvas');
    if (!canvas?.width || !canvas.height) return;
    const state = window.caliperBlueprint?.debugState();
    if (readSubmission && submittedCanvas === canvas && state?.page) readSubmission(canvas, state);
    const facts = state?.page;
    if (!sample || !facts || facts.frames === lastFrame) return;
    lastFrame = facts.frames;
    sample(canvas, facts.panels);
  });

  const nextFrames = (count, read) => new Promise((resolve) => {
    lastFrame = window.caliperBlueprint.debugState().page.frames;
    sample = (canvas, panels) => {
      const result = read(canvas, panels);
      if (count === undefined || --count === 0) {
        sample = null;
        resolve(result);
      }
    };
  });

  const measurePixels = (canvas, panels, ids, counts) => {
    const bounds = canvas.getBoundingClientRect();
    const sx = canvas.width / bounds.width;
    const sy = canvas.height / bounds.height;
    for (const id of ids) {
      const rect = panels?.[id]?.[rectKey];
      if (!rect) continue;
      const x = Math.max(0, Math.ceil(rect.x * sx));
      const y = Math.max(0, Math.ceil(rect.y * sy));
      const w = Math.min(canvas.width, Math.floor((rect.x + rect.w) * sx)) - x;
      const h = Math.min(canvas.height, Math.floor((rect.y + rect.h) * sy)) - y;
      if (w <= 0 || h <= 0) continue;
      probe.width = w;
      probe.height = h;
      context.drawImage(canvas, x, y, w, h, 0, 0, w, h);
      const data = context.getImageData(0, 0, w, h).data;
      // The top-left pixel gives the background color of the panel content.
      // Allow for RGBA8 quantization during drawImage color conversion.
      let pixels = 0;
      for (let i = 0; i < data.length; i += 4) {
        const delta = Math.max(Math.abs(data[i] - data[0]), Math.abs(data[i + 1] - data[1]),
          Math.abs(data[i + 2] - data[2]));
        if (delta > tolerance) pixels++;
      }
      counts[id] = Math.max(counts[id] ?? 0, pixels);
    }
    return counts;
  };

  const afterSubmittedDraw = (read) => new Promise((resolve, reject) => {
    if (!submittedDraws || typeof GPUCanvasContext === 'undefined') {
      reject(new Error('WebGPU canvas submission evidence is unavailable'));
      return;
    }
    readSubmission = (canvas, state) => {
      try {
        const result = read(canvas, state);
        if (result === undefined) return;
        readSubmission = null;
        resolve(result);
      } catch (error) {
        readSubmission = null;
        reject(error);
      }
    };
  });

  window.__panelPixels = {
    measure: (frames, ids) => {
      const counts = {};
      return nextFrames(frames, (canvas, panels) => measurePixels(canvas, panels, ids, counts));
    },
    afterDraw: (read) => nextFrames(undefined, read),
    afterSubmittedDraw,
    measureSubmitted: (ids, ready) => afterSubmittedDraw((canvas, state) => {
      if (ready(state)) return measurePixels(canvas, state.page.panels, ids, {});
    }),
  };
}

// Record the adapter that creates the page module's WebGPU device.
function installAdapterProbe() {
  if (!globalThis.GPUAdapter) return;
  const requestDevice = GPUAdapter.prototype.requestDevice;
  GPUAdapter.prototype.requestDevice = async function (...args) {
    const device = await requestDevice.apply(this, args);
    const { vendor, architecture, device: id, description, isFallbackAdapter } = this.info;
    window.__viewerAdapter = { vendor, architecture, device: id, description, isFallbackAdapter };
    return device;
  };
}

async function readLinuxAdapter(page, project) {
  const adapter = await page.evaluate(() => window.__viewerAdapter ?? null);
  const hardware = project === 'webgpu';
  const matches = hardware
    ? adapter?.vendor === 'nvidia' && adapter.isFallbackAdapter === false
    : adapter?.isFallbackAdapter === true && /swiftshader/i.test(adapter.architecture);
  if (!matches) {
    const expected = hardware ? 'a hardware NVIDIA adapter' : 'the SwiftShader adapter';
    throw new Error(`Expected ${expected}, got ${JSON.stringify(adapter)}`);
  }
  return adapter;
}

async function readPrograms(page, out, session, instrument) {
  step('wait for both programs');
  const admitted = await page.waitForFunction(({ appSession, instrument }) => {
    const state = window.caliperBlueprint?.debugState();
    const programs = state?.page.programs ?? [];
    const active = state?.page.instrument === instrument && !state.page.covered &&
      document.querySelector('#drawing')?.inert === false;
    if (programs.length < 2 || !programs.every((p) =>
      (p.draw?.state === 'running' && (appSession ? active && p.draw.draws > 0 : p.frames >= 1)) ||
      p.draw?.state === 'stopped' || p.draw?.state === 'refused' || p.state === 'refused')) return false;
    return { run: state.page.run, workspaceGeneration: state.page.workspaceGeneration };
  }, { appSession: session, instrument }, { timeout: 0 });
  const scope = await admitted.jsonValue();
  await admitted.dispose();
  out.programs = await page.evaluate(() => window.caliperBlueprint.debugState().page.programs.map((p) => ({
    id: p.id, panel: p.panel, state: p.state, module: p.draw?.state, code: p.code, frames: p.frames,
  })));
  // A stopped or refused renderer supplies a terminal result without another draw.
  if (!out.programs.every((p) => p.module === 'running')) return;
  step('measure the panels');
  if (session) {
    out.counts = await page.evaluate(({ instrument, scope }) =>
      window.__panelPixels.measureSubmitted(['digits', 'matrix'], (state) => {
        const drawing = document.querySelector('#drawing');
        if (state.status !== 'connected' || state.answer !== 'ok' || !state.displayed || state.disconnected ||
            state.replacing || state.page.covered || drawing?.inert !== false ||
            drawing.classList.contains('quiet')) return false;
        if (state.page.instrument !== instrument || state.page.run !== scope.run ||
            state.page.workspaceGeneration !== scope.workspaceGeneration) {
          throw new Error('The session changed instruments, runs, or workspaces before the program pixel sample');
        }
        const programs = state.page.programs;
        const stopped = programs.find((p) =>
          p.draw?.state === 'stopped' || p.draw?.state === 'refused' || p.state === 'refused');
        if (stopped) throw new Error(`The program ${stopped.id} stopped or was refused: ${stopped.code}`);
        return programs.length >= 2 && programs.every((p) => p.draw?.state === 'running' && p.draw.draws > 0);
      }), { instrument, scope });
  } else {
    out.counts = await page.evaluate(() => window.__panelPixels.measure(undefined, ['digits', 'matrix']));
  }
}

async function readNotOpen(page, out) {
  step('wait for the state of each panel');
  await page.waitForFunction(() => {
    const s = window.caliperBlueprint?.debugState();
    const panels = Object.values(s?.page.panels ?? {});
    return s?.notOpen && panels.length > 0 && panels.every((p) => p.state != null);
  }, null, { timeout: 0 });
  const s = await page.evaluate(() => window.caliperBlueprint.debugState());
  if (Object.values(s.page.panels).some((p) => p.sceneRect != null) ||
      s.page.programs.some((p) => p.draw?.state === 'running')) {
    throw new Error('An offline dashboard still holds live scene output');
  }
  out.banner = s.banner;
  out.panels = Object.entries(s.page.panels).map(([id, p]) => ({ id, state: p.state }));
}

// The policy of the page permits the script of the build. It refuses another inline script, which would run at once here.
async function checkScriptPolicy(page, lines) {
  const refused = lines.filter((line) => line.includes('Content Security Policy'));
  if (refused.length) throw new Error(`The policy of the page refuses a part of the page: ${refused[0]}`);
  const ran = await page.evaluate(() => new Promise((resolve) => {
    document.addEventListener('securitypolicyviolation', () => resolve(false), { once: true });
    const script = document.createElement('script');
    script.textContent = 'window.__otherInlineScript = true';
    document.head.append(script);
    if (window.__otherInlineScript) resolve(true);
  }));
  if (ran) throw new Error('The page runs an inline script that is not the script of the build');
}

async function pressTab(page, id) {
  const canvas = await page.locator('#canvas').boundingBox();
  const tab = await page.evaluate((name) => window.caliperBlueprint.debugState().page.bars[name], `tab:${id}`);
  if (!canvas || !tab) throw new Error(`The page has no tab for ${id}`);
  await page.mouse.click(canvas.x + tab.x + tab.w / 2, canvas.y + tab.y + tab.h / 2);
}

// Run Again of the page asks with a card. The person approves it there, and the app shows the new run.
async function pressRun(page, run, verify, captures) {
  const press = async (name) => {
    const control = await verify(page.waitForFunction((item) => {
      const { page: shown } = window.caliperBlueprint.debugState();
      return !shown.covered && shown.bars[item];
    }, name, { timeout: 0 }));
    const canvas = await page.locator('#canvas').boundingBox();
    const { x, y, w, h } = await control.jsonValue();
    await page.mouse.click(canvas.x + x + w / 2, canvas.y + y + h / 2);
  };
  await press('page:run');
  const waiting = await verify(page.waitForFunction(() => {
    const [card] = window.caliperBlueprint.debugState().page.approvals;
    return card?.state === 'WAITING' && card;
  }, null, { timeout: 0 }));
  const card = await waiting.jsonValue();
  await verify(page.waitForFunction((name) => window.caliperBlueprint.debugState().page.bars[name],
    `approval:${card.id}:approve`, { timeout: 0 }));
  await page.screenshot({ path: path.join(captures, 'browser-run-card.png'), timeout: 0 });
  await press(`approval:${card.id}:approve`);
  await verify(page.waitForFunction((id) => {
    const { page: shown } = window.caliperBlueprint.debugState();
    return shown.run === id && !shown.covered && !shown.bars['page:run'];
  }, run, { timeout: 0 }));
  await page.screenshot({ path: path.join(captures, 'browser-run-started.png'), timeout: 0 });
  return card;
}

// Presses Stop of the page when the app started `run`, and waits until the page has no run to stop.
async function pressStop(page, run, verify, captures) {
  const control = await verify(page.waitForFunction((id) => {
    const { page: shown } = window.caliperBlueprint.debugState();
    return shown.run === id && !shown.covered && shown.bars['page:stop'];
  }, run, { timeout: 0 }));
  const canvas = await page.locator('#canvas').boundingBox();
  const { x, y, w, h } = await control.jsonValue();
  await page.screenshot({ path: path.join(captures, 'browser-stop.png'), timeout: 0 });
  await page.mouse.click(canvas.x + x + w / 2, canvas.y + y + h / 2);
  await verify(page.waitForFunction(() => {
    const { page: shown } = window.caliperBlueprint.debugState();
    return !shown.bars['page:stop'] && shown.loadState === 'exited';
  }, null, { timeout: 0 }));
  await page.screenshot({ path: path.join(captures, 'browser-stopped.png'), timeout: 0 });
}

// Waits for an instrument, and gives the run and the kept steps that the page shows for it.
async function readTab(page, id, verify) {
  const shown = await verify(page.waitForFunction((instrument) => {
    const s = window.caliperBlueprint.debugState();
    return s.page.instrument === instrument && s.displayed && s.answer === 'ok' && s.status === 'connected' &&
      !s.page.covered && !s.page.snapshotPending && document.querySelector('#notice').hidden &&
      { run: s.page.run, load: s.page.loadState, step: s.page.readout?.step, cursor: s.page.cursor };
  }, id, { timeout: 0 }));
  const facts = await shown.jsonValue();
  await shown.dispose();
  return facts;
}

// Draws a 7 on the pad of Stroke Evidence with the mouse. The result has the evaluation of the complete ink that the page got.
async function drawOnPad(page, verify, captures) {
  const sent = [];
  page.on('request', (request) => {
    if (request.url().endsWith('/v0/commands/stroke.input')) sent.push(request.postDataJSON());
  });
  // The app window paints the ink and evaluates it. Its ink is complete when it has each point of the closed stroke and
  // no evaluation runs. The evaluation of the last frame part then belongs to this ink.
  const complete = new Promise((resolve) => {
    let ink = null;
    let evaluations = new Set();
    page.on('response', async (response) => {
      if (!response.url().endsWith('/v0/commands/page.snapshot')) return;
      const { result } = await response.json().catch(() => ({}));
      if (result?.frame)
        evaluations = new Set([...JSON.stringify(result.frame).matchAll(/"evaluation_id":"([0-9a-f]+)"/g)].map(([, id]) => id));
      ink = result?.ink ?? ink;
      const points = sent.flatMap((input) => input.points ?? []).length;
      const taken = ink?.taken[sent[0]?.window];
      if (sent.at(-1)?.action === 'release' && taken && !taken.open && taken.points === points && !ink.updating && evaluations.size === 1)
        resolve({ evaluation: [...evaluations][0], points });
    });
  });
  const shown = await verify(page.waitForFunction(() => {
    const s = window.caliperBlueprint.debugState().page;
    const clear = s.uiPieces?.draw_pad?.widgets.find((widget) => widget.label === 'Clear');
    return !s.covered && s.uiPieces.draw_pad.published && clear && { panel: s.panels.draw_pad.contentRect, clear: clear.rect };
  }, null, { timeout: 0 }));
  const { panel, clear } = await shown.jsonValue();
  const canvas = await page.locator('#canvas').boundingBox();
  // The pad is between the prediction and the buttons, in the middle of the panel.
  const [x, y] = [canvas.x + panel.x + panel.w / 2, canvas.y + (panel.y + 46 + clear[1]) / 2];
  const size = Math.min(panel.w, clear[1] - panel.y - 46);
  const at = (cx, cy) => [x + cx * size, y + cy * size];
  await page.mouse.move(...at(-0.2, -0.25));
  await page.mouse.down();
  await page.mouse.move(...at(0.2, -0.25), { steps: 6 });
  await page.mouse.move(...at(-0.05, 0.3), { steps: 10 });
  const early = sent.find((input) => input.action !== 'ink');
  if (early) throw new Error(`The page ended the stroke with ${early.action} while the button was down`);
  await page.mouse.up();
  const result = await verify(complete);
  const frames = await page.evaluate(() => window.caliperBlueprint.debugState().page.uiPieces.draw_pad.frames);
  await page.mouse.move(...at(0, -0.6));   // off the pad: the picture has no ring of the brush, and the pad draws again
  await verify(page.waitForFunction((from) => {
    const s = window.caliperBlueprint.debugState();
    return s.status === 'connected' && !s.page.covered && s.page.uiPieces.draw_pad.frames > from;
  }, frames, { timeout: 0 }));
  await page.screenshot({ path: path.join(captures, 'browser-pen.png'), timeout: 0 });
  return { ...result, actions: sent.map((input) => input.action) };
}

function watchSession(page) {
  const exchangeStatus = [];
  const otherCommands = new Set();
  let snapshots = 0;
  let navigations = 0;
  page.on('load', () => { navigations++; });
  page.on('request', (request) => {
    const path = new URL(request.url()).pathname;
    if (request.method() !== 'POST' || !path.startsWith('/v0/commands/')) return;
    const command = path.slice('/v0/commands/'.length);
    if (command !== 'page.snapshot') otherCommands.add(command);
  });
  page.on('response', (response) => {
    const request = response.request();
    if (request.method() !== 'POST') return;
    const path = new URL(response.url()).pathname;
    if (path === '/v0/session') exchangeStatus.push(response.status());
    if (path === '/v0/commands/page.snapshot' && response.status() === 200 &&
        request.headers()['x-caliper-origin'] === 'ui') snapshots++;
  });
  // `writes`: the other commands that this session can send.
  return async (instrument, displayed, writes = []) => {
    const facts = await page.evaluate(() => {
      const s = window.caliperBlueprint.debugState();
      const address = new URLSearchParams(location.search);
      return {
        linkRemoved: !address.has('token') && !address.has('instrument'),
        connected: s.status === 'connected' && s.answer === 'ok',
        instrument: s.instrument,
        displayed: s.displayed,
      };
    });
    if (exchangeStatus.length !== 1 || exchangeStatus[0] !== 200 || !facts.linkRemoved || !snapshots) {
      throw new Error('Open in Browser did not exchange its link for a live browser session with a clean address');
    }
    if (!facts.connected || facts.instrument !== instrument || facts.displayed !== displayed) {
      throw new Error('The browser session did not stay connected to the requested instrument');
    }
    if (navigations !== 1) throw new Error('The browser session changed documents');
    const others = [...otherCommands].filter((command) => !writes.includes(command));
    if (others.length) throw new Error(`The browser session sent another command: ${others.join(', ')}`);
    return { ...facts, navigations, exchangeStatus: exchangeStatus[0], snapshots };
  };
}

function installDisplayTrace() {
  const trace = { rows: [], recording: false, last: '', coverImage: null, document };
  window.caliperDisplayTrace = trace;
  const raf = window.requestAnimationFrame.bind(window);
  window.requestAnimationFrame = (callback) => raf((time) => {
    callback(time);
    const state = window.caliperBlueprint?.debugState();
    const drawing = document.querySelector('#drawing');
    const shown = drawing && !drawing.classList.contains('quiet');
    if (!state?.page || !shown) return;
    if (!trace.recording) return;
    const row = {
      run: state.page.run, instrument: state.page.instrument, covered: state.page.covered,
      inert: drawing.inert, answer: state.answer, connection: state.status,
    };
    const key = JSON.stringify(row);
    if (key === trace.last) return;
    trace.last = key;
    trace.rows.push(row);
    if (row.covered && !trace.coverImage) {
      // Sample in the draw callback, before WebGPU releases the canvas texture.
      const canvas = document.querySelector('#canvas');
      if (canvas?.width && canvas.height) trace.coverImage = canvas.toDataURL('image/png');
    }
  });
}

async function beginDisplayTrace(page) {
  return page.evaluateHandle(() => {
    const trace = window.caliperDisplayTrace;
    trace.recording = true;
    return trace.document;
  });
}

async function checkDisplayTransition(page, sameDocument, from, to, key) {
  const handle = await page.waitForFunction(({ from, to, key }) => {
    const trace = window.caliperDisplayTrace;
    if (!trace.recording) throw new Error('The browser replaced the traced document');
    const rows = trace.rows;
    const ready = (row) => !row.inert && !row.covered && row.answer === 'ok' &&
      row.connection === 'connected';
    const first = rows.findIndex((row) => row[key] === to && ready(row));
    if (first < 0) return false;
    // The page of the person takes input under a cover, because its tabs stay in use there.
    const cover = rows.findIndex((row) => row.covered);
    const relevant = rows.slice(cover, first);
    return { rows: rows.slice(0, first + 1), cover, first,
      valid: from !== to && cover >= 0 && cover < first &&
        rows.slice(0, cover).every((row) => !ready(row) || row[key] === from) &&
        relevant.every((row) => row.covered) };
  }, { from, to, key }, { timeout: 0 });
  const transition = await handle.jsonValue();
  await handle.dispose();
  if (!transition.valid) throw new Error('The page did not keep the cover through the first replacement draw');
  if (!await page.evaluate((original) => original === document, sameDocument))
    throw new Error('The replacement drew in another document');
  return transition;
}

function installRunAgainTrace({ instrument, original }) {
  const drawing = document.querySelector('#drawing');
  const rows = [];
  const resolve = {};
  const trace = { rows, baseline: null, released: false, images: {}, beforeEvidence: {}, stepBehind: null };
  for (const name of ['before', 'first', 'replacement', 'finished']) {
    trace[name] = new Promise((done) => { resolve[name] = done; });
  }
  window.caliperRunAgainTrace = trace;
  const capture = (canvas, regions, saveImage = true) => {
    const copy = document.createElement('canvas');
    copy.width = canvas.width;
    copy.height = canvas.height;
    const context = copy.getContext('2d', { willReadFrequently: true });
    context.drawImage(canvas, 0, 0);
    const bounds = canvas.getBoundingClientRect();
    const sx = canvas.width / bounds.width;
    const sy = canvas.height / bounds.height;
    for (const rect of regions) {
      const x = Math.max(0, Math.ceil(rect.x * sx));
      const y = Math.max(0, Math.ceil(rect.y * sy));
      const w = Math.min(canvas.width, Math.floor((rect.x + rect.w) * sx)) - x;
      const h = Math.min(canvas.height, Math.floor((rect.y + rect.h) * sy)) - y;
      if (w <= 0 || h <= 0) throw new Error('The submitted canvas region is absent');
      const data = context.getImageData(x, y, w, h).data;
      let color;
      let visible = false;
      for (let i = 0; i < data.length; i += 4) {
        if (!data[i + 3]) continue;
        const rgb = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
        color ??= rgb;
        if (rgb !== color) { visible = true; break; }
      }
      if (!visible) throw new Error('The submitted canvas region has no visible image content');
    }
    if (saveImage) return copy.toDataURL('image/png');
  };
  window.__panelPixels.afterSubmittedDraw((canvas, s) => {
    const { page } = s;
    const bounds = canvas.getBoundingClientRect();
    const panels = {};
    const pieces = {};
    for (const id of ['class_projection', 'digit_inspector']) {
      const rect = page.panels?.[id]?.contentRect;
      const piece = page.uiPieces?.[id];
      const region = rect?.w > 0 && rect?.h > 0;
      const terminal = !!(piece?.errorCard || piece?.stopped || piece?.emptyState || piece?.partialFrame || piece?.code);
      pieces[id] = { region, output: !!piece, terminal, loading: !!piece?.loading, running: !!piece?.running,
        published: !!piece?.published, retained: !!piece?.keptLastGoodFrame, held: !!piece?.heldMark };
      if (region && (piece?.published || piece?.keptLastGoodFrame) && !piece.errorCard && !piece.heldMark)
        panels[id] = { ...rect, x: bounds.x + rect.x, y: bounds.y + rect.y };
    }
    const row = {
      run: page.run, instrument: page.instrument, generation: page.workspaceGeneration,
      frame: page.frameVersion, snapshot: page.snapshots, load: page.loadState,
      inert: drawing.inert, covered: page.covered, answer: s.answer, connection: s.status, panels,
      visible: !drawing.classList.contains('quiet') && document.querySelector('#notice')?.hidden === true,
      disconnected: s.disconnected,
    };
    if (page.readout?.step !== undefined && page.cursor.latest > page.readout.step)
      trace.stepBehind ??= { run: page.run, step: page.readout.step, kept: page.cursor.latest };
    const panelRegions = () => Object.values(panels).map((rect) =>
      ({ ...rect, x: rect.x - bounds.x, y: rect.y - bounds.y }));
    // The finish event can precede either panel's publication on both
    // runs. Only a panel with an explicit wait can defer this draw.
    const panelsReady = (phase) => {
      if (Object.values(pieces).some((piece) => piece.terminal))
        throw new Error(`The submitted finished ${phase} has a terminal Class Separation panel`);
      const missing = Object.entries(pieces).filter(([id]) => !panels[id]);
      if (missing.some(([, piece]) => !piece.region || (!piece.loading && !piece.running)))
        throw new Error(`The submitted finished ${phase} has an invalid Class Separation panel`);
      return !missing.length;
    };
    if (trace.baseline === null) {
      if (trace.beforeEvidence.accepted || row.run !== original || row.load !== 'finished' ||
          !row.visible || row.inert || row.covered) return;
      const evidence = {
        snapshot: row.snapshot, finished: row.load === 'finished', originalRun: row.run === original,
        visible: row.visible, inert: row.inert, covered: row.covered, instrumentMatches: row.instrument === instrument,
        generationPresent: !!row.generation, framePresent: !!row.frame, open: s.displayed === true,
        answerOk: row.answer === 'ok', connected: row.connection === 'connected' && !row.disconnected, pieces,
      };
      trace.beforeEvidence.rejected = evidence;
      if (!evidence.instrumentMatches || !evidence.generationPresent || !evidence.framePresent ||
          !evidence.open || !evidence.answerOk || !evidence.connected)
        throw new Error('The submitted finished baseline has invalid page state');
      if (!panelsReady('baseline')) {
        trace.beforeEvidence.pending = evidence;
        delete trace.beforeEvidence.rejected;
        return;
      }
      capture(canvas, panelRegions(), false);
      trace.beforeEvidence.accepted = evidence;
      delete trace.beforeEvidence.rejected;
      resolve.before(row);
      return;
    }
    if (row.snapshot <= trace.baseline) return;
    const index = trace.released ? -1 : rows.push(row) - 1;
    if (index === 0) {
      if (row.covered)
        trace.images.cover = capture(canvas, [{ x: 0, y: 0, w: bounds.width, h: bounds.height }]);
      resolve.first({ row, index });
    }
    if (!row.covered) {
      if (!trace.released) {
        trace.released = true;
        const regions = panelRegions();
        if (regions.length === 2) trace.images.replacement = capture(canvas, regions);
        resolve.replacement({ row, index });
      }
      if (row.run !== original && row.load === 'finished') {
        if (!panelsReady('replacement')) return;
        resolve.finished(row);
        return true;
      }
    }
  }).catch((error) => {
    for (const done of Object.values(resolve)) done({ error: String(error) });
  });
  return document;
}

/** Each answer of page.snapshot from now on, in the order of the answers. */
function recordAnswers(page) {
  const answers = [];
  const read = (response) => {
    if (response.url().endsWith('/v0/commands/page.snapshot') && response.ok()) answers.push(response.json());
  };
  page.on('response', read);
  return { stop: () => page.off('response', read), all: () => Promise.all(answers) };
}

/**
 * Two facts of each answer: the age in a panel title belongs to a step that the panel shows, and the trail of the probe,
 * which is a window over its logits, ends at the step of the logits.
 */
function checkArrivals(answers, instrument) {
  let before = {};
  let newer = 0;
  for (const { result } of answers) {
    const frame = result?.instrument === instrument && result.frame;
    if (frame) {
      const steps = {};
      const copies = {};
      for (const { panel, sources, slots } of frame.panels) {
        steps[panel] = sources.map((source) => source.step);
        // A slot with steps has a window over the kept steps. The others have the copy of their source.
        for (const slot of slots) if (!slot.steps && slot.snapshot_step !== undefined) copies[slot.source] = slot.snapshot_step;
      }
      for (const { panel, sources } of frame.panels) {
        const step = (name) => sources.find(({ source }) => source === name)?.step;
        if (step('digit_trajectory') !== step('probe_logits'))
          throw new Error(`A window ends at another step than its source: ${JSON.stringify({ panel, sources })}`);
      }
      const shown = { run: frame.run, copies };
      if (before.run === shown.run && Object.keys(copies).some((source) => copies[source] > before.copies[source])) newer += 1;
      for (const [panel, late] of Object.entries(frame.late ?? {}))
        if (!steps[panel]?.includes(late.step))
          throw new Error(`The age of a panel belongs to another step: ${JSON.stringify({ panel, late, steps })}`);
      before = shown;
    }
  }
  if (!newer) throw new Error('The run brought no newer data to the page');
}

function runAgainBoundary() {
  let arm;
  let dispatch;
  let checked;
  let observeNext;
  const armed = new Promise((done) => { arm = done; });
  const sent = new Promise((done) => { dispatch = done; });
  const firstDraw = new Promise((done) => { checked = done; });
  const next = new Promise((done) => { observeNext = done; });
  let first;
  let following;
  const pattern = '**/v0/commands/page.snapshot';
  const route = async (intercept) => {
    if (!first) {
      // Let the page load. Its first follow waits for a new frame.
      if (!intercept.request().postDataJSON().follow) return intercept.continue();
      first = intercept.request();
      arm(first);
      await sent;
    } else if (!following) {
      following = intercept.request();
      observeNext();
      await firstDraw;
    }
    await intercept.continue();
  };
  return { pattern, route, armed, next, dispatch, checked };
}

async function runAgain(page, boundary, instrument, original, messages, emit, verify, verifySession, captures) {
  step('wait for a draw of the first run');
  const sameDocument = await page.evaluateHandle(installRunAgainTrace, { instrument, original });
  const traceResult = async (key) => {
    const result = await verify(page.evaluate((name) => window.caliperRunAgainTrace[name], key));
    if (result.error) throw new Error(result.error);
    return result;
  };
  const before = await traceResult('before');
  const validDraw = (row, id) => row.run === id && row.instrument === instrument && row.generation &&
    row.generation === before.generation && row.frame && row.visible && !row.disconnected && !row.covered &&
    !row.inert && row.answer === 'ok' && row.connection === 'connected' &&
    row.panels.class_projection && row.panels.digit_inspector;
  const covered = (row) => row.visible && row.covered && row.instrument === instrument &&
    row.generation === before.generation;
  if (!validDraw(before, original)) throw new Error('The old run did not submit both Class Separation panels');
  await page.screenshot({ path: path.join(captures, 'browser-before-run-again.png'), timeout: 0 });
  let extraPage = false;
  const markExtraPage = () => { extraPage = true; };
  page.context().on('page', markExtraPage);
  const answers = recordAnswers(page);
  try {
    step('wait for the next snapshot request');
    const request = await verify(boundary.armed);
    const baseline = await page.evaluate(() => {
      const version = window.caliperBlueprint.debugState().snapshots;
      window.caliperRunAgainTrace.baseline = version;
      return version;
    });
    const received = page.waitForResponse((response) => response.request() === request, { timeout: 0 });
    received.catch(() => {});
    const submittedBaseline = await page.evaluate(() => window.caliperRunAgainTrace.beforeEvidence);
    emit({ before: await verifySession(instrument, true), run: original, submittedBaseline });
    step('wait for the start event of the second run');
    const launch = JSON.parse((await verify(messages.next())).value);
    if (launch.state !== 'starting' || launch.change !== 'runner' || !launch.run || launch.run === original)
      throw new Error('The replacement has no native start event');
    // The intercepted request was issued before the action and reaches the app
    // only after the real runner event. Hold the following read for this draw.
    boundary.dispatch();
    step('wait for the first snapshot after Run Again');
    const response = await verify(received);
    const envelope = response.ok() && await verify(response.json());
    if (!envelope?.ok) throw new Error('The first post-action snapshot was refused');
    const frame = envelope.result?.frame;
    if (!envelope.result?.displayed || envelope.result.instrument !== instrument ||
        frame?.workspace_generation !== before.generation ||
        (frame.run !== launch.run && (frame.run !== original || frame.load?.state !== 'starting')))
      throw new Error('The first post-action snapshot did not carry the pending or replacement run');
    step('wait for the cover');
    const first = await verify(Promise.race([
      traceResult('first'),
      boundary.next.then(async () => {
        if (await page.evaluate(() => window.caliperBlueprint.debugState().snapshots) <= baseline)
          throw new Error('The browser did not apply the first post-action snapshot');
        return traceResult('first');
      }),
    ]));
    if (!covered(first.row))
      throw new Error('The first post-action snapshot drew without the Run Again cover');
    boundary.checked();
    const next = launch.run;
    step('wait for a draw of the second run');
    const replacement = await traceResult('replacement');
    if (!validDraw(replacement.row, next)) throw new Error('Run Again released the cover before a valid replacement draw');
    step('wait for the finish event of the second run');
    const events = JSON.parse((await verify(messages.next())).value);
    if (events.click !== 'run_again_clicked' || events.finish.run !== next ||
        events.launch.run !== next || events.launch.seq !== launch.seq ||
        events.launch.state !== 'starting' || events.finish.state !== 'finished' ||
        events.launch.seq >= events.finish.seq)
      throw new Error('The driver did not supply ordered launch and finish events for the replacement run');
    step('wait for a draw of the finished run');
    const finished = await traceResult('finished');
    if (!validDraw(finished, next)) throw new Error('The finished run did not submit both Class Separation panels');
    const trace = await page.evaluate((end) => {
      const { rows, images, stepBehind } = window.caliperRunAgainTrace;
      return { rows: rows.slice(0, end + 1), images, stepBehind };
    }, replacement.index);
    if (trace.stepBehind)
      throw new Error(`The run bar of the page was behind the kept steps: ${JSON.stringify(trace.stepBehind)}`);
    checkArrivals(await answers.all(), instrument);
    if (extraPage || !trace.images.cover || !trace.images.replacement ||
        !trace.rows.slice(first.index, replacement.index).every(covered) ||
        !await page.evaluate((doc) => doc === document, sameDocument))
      throw new Error('The page did not keep the cover through the first submitted replacement');
    for (const [name, image] of Object.entries(trace.images))
      await writeFile(path.join(captures, `browser-run-again-${name}.png`), Buffer.from(image.split(',')[1], 'base64'));
    await page.screenshot({ path: path.join(captures, 'browser-after-run-again.png'), timeout: 0 });
    const session = await verify(verifySession(instrument, true));
    if (extraPage || !await page.evaluate((doc) => doc === document, sameDocument))
      throw new Error('Run Again did not stay in the original page and document');
    const transition = { rows: trace.rows, cover: first.index, first: replacement.index, valid: true };
    const firstSnapshot = { issuedBeforeAction: true, dispatchedAfterLaunch: launch.seq,
      knownFrame: request.postDataJSON().known_frame, version: envelope.result?.frame_version,
      run: frame.run, load: frame.load?.state };
    return { run: next, covered: false, transition, events, firstSnapshot, before, finished, session };
  } finally {
    boundary.dispatch();
    boundary.checked();
    page.context().off('page', markExtraPage);
    answers.stop();
    await page.unroute(boundary.pattern, boundary.route).catch(() => {});
    await sameDocument.dispose().catch(() => {});
  }
}

function waitForStoppedPage(page) {
  return page.waitForFunction(() => {
    const notice = document.querySelector('#notice');
    // A visible notice with its status hidden means the page stopped reading snapshots.
    if (notice && !notice.hidden && document.querySelector('#status')?.hidden) {
      throw new Error(`The instrument page reported ${document.querySelector('#heading')?.textContent}`);
    }
  }, null, { timeout: 0 });
}

async function readOnlyPad(page, instrument, captures, writes, verify) {
  if (instrument !== 'stroke_evidence') throw new Error('The read-only link did not name Stroke Evidence');
  const readPad = ({ before, confirm }) => {
    // The rule of displayed_ui_step (blueprint_runtime.cpp): the draw shows a new picture or the last complete one again.
    // A script over a guard limit also keeps its last picture, and its error has a code.
    const showsPicture = (piece) => piece?.code === '' && (piece.published || piece.keptLastGoodFrame);
    const read = (canvas, s) => {
      const drawing = document.querySelector('#drawing');
      const area = s?.page.panels?.draw_pad?.contentRect;
      if (s?.page.instrument !== 'stroke_evidence' || !s.displayed || s.status !== 'connected' ||
          s.answer !== 'ok' || s.disconnected || s.replacing || s.page.covered || drawing?.inert !== false ||
          drawing.classList.contains('quiet') || !area?.w || !area.h) return;
      if (!showsPicture(s.page.uiPieces?.draw_pad)) return;
      const { workspaceGeneration, run } = s.page;
      if (before && (workspaceGeneration !== before.workspaceGeneration || run !== before.run)) {
        throw new Error('The read-only display changed runs or workspaces during the click');
      }
      const { act_mode: mode } = s.page.states;
      if (before && mode !== 'signed') return;
      // Each panel comes when its own draw is complete, and the maps of a drawn digit need more time than the pad. A draw of
      // the last picture lists no control of the piece, thus the choice needs a new picture.
      const maps = s.page.uiPieces.conv_layers;
      if (!before && !maps?.published) return;
      const choice = maps?.widgets.find((widget) => widget.kind === 'segmented' && widget.label === '##act');
      const bounds = canvas.getBoundingClientRect();
      const region = { x: bounds.x + area.x, y: bounds.y + area.y, w: area.w, h: area.h };
      return { mode, choice: choice?.rect, run, workspaceGeneration, region };
    };
    if (confirm) return read(document.querySelector('#canvas'), window.caliperBlueprint?.debugState());
    return window.__panelPixels.afterSubmittedDraw(read);
  };
  step('wait for a draw of the pad');
  const before = await verify(page.evaluate(readPad, {}));
  if (before.mode !== 'relu' || !before.choice) throw new Error('The read-only view omitted the choice of the activation');
  const canvas = await page.locator('#canvas').boundingBox();
  if (!canvas) throw new Error('The read-only view has no visible canvas');
  // The right half of the choice is Signed. A viewer changes the states of its own page and sends no command.
  step('press the choice of the activation');
  const [x, y, w, h] = before.choice;
  await page.mouse.click(canvas.x + x + 3 * w / 4, canvas.y + y + h / 2, { delay: 40 });
  const after = await verify(page.evaluate(readPad, { before }));
  const still = 'browser-read-only-stroke-evidence.png';
  await page.screenshot({ path: path.join(captures, still), timeout: 0 });
  const confirmed = await page.evaluate(readPad, { before, confirm: true });
  if (!confirmed || JSON.stringify(confirmed.region) !== JSON.stringify(after.region)) {
    throw new Error('The read-only pad changed during the browser capture');
  }
  if (writes.length) throw new Error('The viewer sent a command other than page.snapshot');
  return { instrument, writes, localStateChanged: true, noticeEvidence: {
    still, panel: 'draw_pad', viewportCssRect: after.region, inspection: 'required',
  } };
}

async function main() {
  const arg = (k, d) => { const i = process.argv.indexOf(`--${k}`); return i > 0 ? process.argv[i + 1] : d; };
  const web = arg('web'), project = arg('project', 'webgpu'), mode = arg('mode', 'programs');
  const session = process.argv.includes('--session');
  const captures = arg('captures');
  const linux = process.platform === 'linux';
  const { chromium } = createRequire(path.join(web, 'package.json'))('@playwright/test');
  const flags = {
    webgpu: linux
      ? ['--enable-unsafe-webgpu', '--enable-features=Vulkan,WebGPU', '--use-angle=vulkan', '--disable-vulkan-surface']
      : ['--enable-unsafe-webgpu', '--use-angle=metal'],
    swiftshader: ['--enable-unsafe-webgpu', '--enable-features=Vulkan,WebGPU', '--use-angle=swiftshader',
      ...(linux ? ['--use-webgpu-adapter=swiftshader'] : [])],
  }[project];
  const input = arg('url') ? null : createInterface({ input: process.stdin, crlfDelay: Infinity });
  const messages = input?.[Symbol.asyncIterator]();
  const emit = (result) => console.log(JSON.stringify(result));
  const out = { project, mode };
  let browser = null;
  let page = null;
  let result = out;
  const lines = [];
  // An uncaught error ended the script with no reason. It now ends the wait of verify, and the
  // output gives it after the first error.
  let uncaught = null;
  const crashed = new Promise((_, reject) => {
    process.on('uncaughtException', (e) => {
      uncaught ??= redactCredentials(String(e?.stack ?? e));
      reject(e);
    });
  });
  crashed.catch(() => {});
  try {
    const url = arg('url') ?? (await messages.next()).value;
    if (!url) throw new Error('The driver did not send the instrument link');
    const instrument = new URL(url).searchParams.get('instrument');
    step('start the browser');
    const original = mode === 'run-again' ? (await messages.next()).value : null;
    browser = await chromium.launch({ headless: true, args: flags, timeout: 0 });
    page = await browser.newPage({ viewport: { width: 1280, height: 800 }, deviceScaleFactor: captures ? 2 : 1 });
    const verifySession = session ? watchSession(page) : null;
    const writes = [];
    if (mode === 'read-only') {
      page.on('request', (request) => {
        const name = new URL(request.url()).pathname;
        if (request.method() === 'POST' && name.startsWith('/v0/commands/') && name !== '/v0/commands/page.snapshot')
          writes.push(name);
      });
    }
    recordConsole(page, lines);
    await page.addInitScript(installPanelPixelProbe, {
      rectKey: 'sceneRect', tolerance: 1,
      submittedDraws: ['read-only', 'run-again'].includes(mode) || (session && ['programs', 'session'].includes(mode)),
    });
    if (linux && mode !== 'not-open') await page.addInitScript(installAdapterProbe);
    const stopped = waitForStoppedPage(page);
    const verify = (operation) => Promise.race([operation, stopped, crashed]);
    if (mode === 'session') await page.addInitScript(installDisplayTrace);
    // Register before navigation. By the first draw the page can already
    // have its one outstanding follow at the server, waiting for Run Again.
    const boundary = mode === 'run-again' ? runAgainBoundary() : null;
    if (boundary) await page.route(boundary.pattern, boundary.route);
    step('open the page');
    const response = await verify(page.goto(url, { timeout: 0 }));
    if (!response?.ok()) throw new Error('The browser could not load the instrument page');
    if (mode === 'run-again') {
      emit(await runAgain(page, boundary, instrument, original, messages, emit, verify, verifySession, captures));
      // Each message names an instrument and the window whose tab opens it. The other window follows. One message asks for
      // a stroke on the pad, and the last two name a run that the page starts and then stops.
      for (let next = (await verify(messages.next())).value; next !== 'end'; next = (await verify(messages.next())).value) {
        const { id, by, draw } = JSON.parse(next);
        if (draw) {
          result = await drawOnPad(page, verify, captures);
          emit(result);
          continue;
        }
        if (by === 'run') {
          emit({ started: id, card: await pressRun(page, id, verify, captures) });
          continue;
        }
        if (by === 'stop') {
          await pressStop(page, id, verify, captures);
          emit({ stopped: id });
          continue;
        }
        if (by === 'page') await pressTab(page, id);
        result = await readTab(page, id, verify);
        // The scripts of the pieces can write a state.
        result.session = await verify(verifySession(id, true, ['app.open_tab', 'state.set', 'stroke.input']));
        await page.screenshot({ path: path.join(captures, `browser-tab-${id}.png`), timeout: 0 });
        emit(result);
      }
      result = {};
    } else if (mode === 'read-only') {
      result = await readOnlyPad(page, instrument, captures, writes, verify);
    } else if (mode === 'not-open') {
      await verify(readNotOpen(page, out));
    } else {
      await verify(readPrograms(page, out, session, instrument));
      if (linux) out.adapter = await verify(readLinuxAdapter(page, project));
      if (verifySession) {
        step('check the browser session');
        out.session = await verify(verifySession(instrument, true));
      }
      if (mode === 'session') {
        step('wait for the connected page');
        await verify(page.waitForFunction(() => {
          const s = window.caliperBlueprint?.debugState();
          return s?.status === 'connected' && !s.page.covered && !document.querySelector('#drawing').inert;
        }, null, { timeout: 0 }));
        step('check the script policy of the page');
        await verify(checkScriptPolicy(page, lines));
        step('disconnect the page');
        await page.context().setOffline(true);
        await verify(page.getByText('Disconnected from Caliper server', { exact: true }).waitFor({ timeout: 0 }));
        if (!(await page.locator('#drawing').evaluate((element) => element.inert)))
          throw new Error('The disconnected display accepts input');
        await page.screenshot({ path: path.join(captures, 'browser-session-disconnected.png'), timeout: 0 });
        step('connect the page again');
        await page.context().setOffline(false);
        await verify(page.waitForFunction(() => {
          const s = window.caliperBlueprint?.debugState();
          return s?.status === 'connected' && !s.page.covered && !document.querySelector('#drawing').inert;
        }, null, { timeout: 0 }));
        await page.screenshot({ path: path.join(captures, 'browser-session-reconnected.png'), timeout: 0 });
        out.session = await verify(verifySession(instrument, true));
        const sameDocument = await beginDisplayTrace(page);
        emit({ ...out, console: lines.slice(-20) });
        result = { project, mode: 'replacement' };
        step('wait for the name of the replacement instrument');
        const replacement = (await verify(messages.next())).value;
        if (!replacement) return;
        step('press the tab of the replacement instrument');
        await pressTab(page, replacement);
        step('wait for the replacement instrument');
        await verify(page.waitForFunction((id) => {
          const s = window.caliperBlueprint?.debugState();
          return s?.page.instrument === id && s.answer === 'ok' && !s.page.covered &&
            [1, 2].includes(s.page.panels?.replacement?.phase) && !document.querySelector('#drawing').inert;
        }, replacement, { timeout: 0 }));
        step('check the change of the instrument');
        result.transition = await verify(checkDisplayTransition(page, sameDocument, instrument, replacement, 'instrument'));
        result.session = await verify(verifySession(replacement, true, ['app.open_tab']));
        if (captures) await page.screenshot({ path: path.join(captures, 'browser-instrument-replacement.png'), timeout: 0 });
        if (result.session.snapshots <= out.session.snapshots) {
          throw new Error('The pressed tab did not read another snapshot');
        }
        emit({ ...result, console: lines.slice(-20) });
        result = { project, mode: 'app window' };
        const followed = (await verify(messages.next())).value;
        if (!followed) return;
        result.shown = await readTab(page, followed, verify);
        result.session = await verify(verifySession(followed, true, ['app.open_tab']));
      }
    }
  } catch (e) {
    result.error = redactCredentials(String(e));
    result.state = await page?.evaluate(() => {
      const s = window.caliperBlueprint?.debugState();
      return s ? { status: s.status, state: s.state, notOpen: s.notOpen, requests: s.requests,
        programs: s.page.programs, panels: s.page.panels,
        submittedBaseline: window.caliperRunAgainTrace?.beforeEvidence } : null;
    }).catch((x) => redactCredentials(String(x)));
  } finally {
    input?.close();
    step('close the browser');
    await browser?.close();
  }
  if (uncaught) {
    result.error = [result.error, `uncaught ${uncaught}`].filter(Boolean).join('; then ');
    process.exitCode = 1;
  }
  emit({ ...result, console: lines.slice(-20) });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) await main();
