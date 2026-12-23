// Headless check of Caliper's views in the browser (web/wasm/README.md).
//
//   node check.mjs --build <build dir> --out <shot.png> [--adapter swiftshader|metal]
//                  [--view NAME] [--kind KIND] [--frames N] [--heat WxH]
//                  [--viewport WxH] [--scale S] [--hover X,Y] [--page demo.html]
//                  [--python PYTHON] [--seconds S] [--dataview JSON]
//                  [--resize WxH] [--input X,Y] [--sample S] [--points N] [--dims 2|3]
//                  [--orbit S] [--rate HZ] [--compat 1]
//
// Starts the synthetic producer (stream_server.py) on 127.0.0.1, which serves
// the build directory over HTTP and the stream on /v3/stream on one port, as
// caliper.serve() does. Opens the page in headless Chromium with WebGPU, waits
// until the module draws N frames, applies snapshots and completes each
// texture or labeled points comparison, prints the module's report
// (module.caliperStats) as JSON and saves a screenshot. With --hover it then
// moves the mouse there and saves <shot>-hover.png. It exits with 1 when the
// module reports an error or any of its texture or points checks found a
// difference. With --dataview it asks
// for that data view (VIEW_REQUEST) before the screenshot and reports the
// data views the producer resolved. With --resize it then changes the page's
// viewport and saves <shot>-resized.png. With --input it clicks at X,Y, turns
// the wheel and presses keys there, and reports what reached ImGui. With
// --seconds S it keeps streaming S seconds before the report, and with
// --sample T it records the module's heap and counters every T seconds of
// that time (report.samples). With --orbit S it drags across the middle of
// the canvas for S seconds (a points view orbits and redraws every frame) and
// reports the frames the module drew per second meanwhile (report.orbit).
// --compat 1 asks for a compatibility-mode WebGPU device.
// A producer exit or page failure ends the check, including during capture.
// The check stops both processes before it exits. It runs headless only.
//
// Adapters. Playwright's headless Chromium (chromium-headless-shell) gives
// WebGPU a SwiftShader adapter by default but cannot present a WebGPU canvas
// with its default flags: getCurrentTexture() returns an invalid texture and
// the device is lost. Two flag sets work:
//   swiftshader  --use-angle=swiftshader (+ Vulkan,WebGPU features): software
//                rasteriser, the CI-like case.
//   metal        --use-angle=metal: the machine's GPU through Metal.
import { spawn } from 'node:child_process';
import path from 'node:path';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';

const here = path.dirname(fileURLToPath(import.meta.url));
const opt = { adapter: 'swiftshader', frames: '300', viewport: '1280x800', scale: '1', page: 'demo.html',
              python: process.env.CALIPER_PYTHON || 'python3', seconds: '0' };
for (let i = 2; i < process.argv.length; i += 2) opt[process.argv[i].replace(/^--/, '')] = process.argv[i + 1];
if (!opt.build || !opt.out) {
  console.error('usage: node check.mjs --build <build dir> --out <shot.png> [options]');
  process.exit(2);
}

export const ADAPTER_FLAGS = {
  swiftshader: ['--enable-unsafe-webgpu', '--enable-features=Vulkan,WebGPU', '--use-angle=swiftshader'],
  metal: ['--enable-unsafe-webgpu', '--use-angle=metal'],
};

// The producer: wait for its READY line.
const serverArgs = [path.join(here, 'stream_server.py'), '--site', opt.build];
if (opt.heat) serverArgs.push('--heat', opt.heat);
if (opt.points) serverArgs.push('--points', opt.points);
if (opt.dims) serverArgs.push('--dims', opt.dims);
if (opt.rate) serverArgs.push('--rate', opt.rate);
const server = spawn(opt.python, serverArgs, { stdio: ['ignore', 'pipe', 'inherit'] });
const ready = new Promise((resolve) => {
  createInterface({ input: server.stdout }).on('line', (line) => {
    const m = /^READY (\d+) (\S+)/.exec(line);
    if (m) resolve({ port: Number(m[1]), token: m[2] });
  });
});
// READY settles once. A later exit can still cut off a snapshot or a data view reply.
const serverFailed = new Promise((_, reject) => {
  server.once('error', reject);
  server.once('exit', (code, signal) => reject(new Error(`stream_server.py exited with ${signal ?? code}`)));
});

// The first publication can describe a frame already in progress. The next
// publication includes a full draw after the change.
async function framesPass(page) {
  const f0 = await page.evaluate(() => globalThis.caliperViews.caliperStats.frames);
  const f1 = await (await page.waitForFunction((f) => {
    const n = globalThis.caliperViews.caliperStats.frames;
    return n > f && n;
  }, f0)).jsonValue();
  await page.waitForFunction((f) => globalThis.caliperViews.caliperStats.frames > f, f1);
}

function readReport(page) {
  return page.evaluate(() => ({ ...globalThis.caliperViews?.caliperStats, dataViews: globalThis.caliperDataViews }));
}

async function check(page, vw, vh) {
  await page.waitForFunction((n) => {
    const s = globalThis.caliperViews?.caliperStats;
    if (!s) return false;
    // live.h assigns 1, 2 and 3 to heatmaps, images and points. The
    // synthetic producer supplies categorical labels for every points view.
    if (s.frames < n || !s.updates || !s.viewInfo) return false;
    const views = s.viewInfo.split(';').filter((v) => /:kind=[123],/.test(v));
    if (!views.length) return true;
    // A draw can precede the first readback. Require a result for each view.
    const checked = new Set(s.checks.split(';').map((c) => c.split(':')[0]));
    return s.checkState === 2 && views.every((v) => checked.has(v.split(':')[0]));
  }, Number(opt.frames));
  let error = null;
  if (opt.dataview) {
    const replies = await page.evaluate(() => globalThis.caliperDataViews.length);
    const sent = await page.evaluate((json) => {
      const m = globalThis.caliperViews;
      const p = m.stringToNewUTF8(json);
      const ok = m._caliper_views_set_data_view(p);
      m._free(p);
      return ok;
    }, opt.dataview);
    if (!sent) error = 'set_data_view refused';
    // Wait for the producer's reply before the draw that uses it.
    else {
      await page.waitForFunction((n) => globalThis.caliperDataViews.length > n, replies);
      await framesPass(page);
    }
  }
  if (opt.input) {
    const [ix, iy] = opt.input.split(',').map(Number);
    await page.mouse.click(ix, iy);
    await page.mouse.wheel(0, 240);
    await page.keyboard.press('KeyF');
    await page.keyboard.type('ab');
    await framesPass(page);
  }
  if (opt.orbit) {
    const frames = () => page.evaluate(() => globalThis.caliperViews.caliperStats.frames);
    const [vw2, vh2] = [vw / 2, vh / 2];
    await page.mouse.move(vw2, vh2);
    await page.mouse.down();
    const f0 = await frames();
    const t0 = Date.now();
    const end = t0 + Number(opt.orbit) * 1000;
    // A measurement over the given time: each move is sent once the page has handled the last.
    for (let k = 0; Date.now() < end; ++k) {
      await page.mouse.move(vw2 + 120 * Math.sin(k / 20), vh2 + 60 * Math.cos(k / 27));
    }
    const f1 = await frames();
    const secs = (Date.now() - t0) / 1000;
    await page.mouse.up();
    globalThis.orbitReport = { seconds: +secs.toFixed(2), frames: f1 - f0, fps: +((f1 - f0) / secs).toFixed(1) };
  }
  const samples = [];
  // A soak: the counters sampled over the given time, which is what it measures.
  if (Number(opt.seconds) > 0) {
    const end = Date.now() + Number(opt.seconds) * 1000;
    const every = Number(opt.sample || 0) * 1000;
    while (every > 0 && Date.now() + every <= end) {
      await page.waitForTimeout(every);
      samples.push(await page.evaluate(() => {
        const s = globalThis.caliperViews.caliperStats;
        return { t: Math.round(performance.now() / 1000), frames: s.frames, updates: s.updates,
                 messages: s.messages, mbytes: Math.round(s.bytes / 1e6), heapSize: s.heapSize,
                 heapUsed: s.heapUsed, fps: Math.round(s.fps * 10) / 10 };
      }));
    }
    await page.waitForTimeout(Math.max(0, end - Date.now()));
  }
  const report = await readReport(page);
  if (samples.length) report.samples = samples;
  if (globalThis.orbitReport) report.orbit = globalThis.orbitReport;
  await page.screenshot({ path: opt.out });
  if (opt.resize) {
    const [rw, rh] = opt.resize.split('x').map(Number);
    const was = await page.evaluate(() => [globalThis.caliperViews.caliperStats.cssW, globalThis.caliperViews.caliperStats.cssH]);
    await page.setViewportSize({ width: rw, height: rh });
    // The module publishes the new canvas size after the viewport changes.
    await page.waitForFunction(([w, h]) => {
      const s = globalThis.caliperViews.caliperStats;
      return s.cssW !== w || s.cssH !== h;
    }, was);
    await framesPass(page);
    await page.screenshot({ path: opt.out.replace(/\.png$/, '') + '-resized.png' });
    report.resized = await page.evaluate(() => {
      const s = globalThis.caliperViews.caliperStats;
      return { cssW: s.cssW, cssH: s.cssH, fbW: s.fbW, fbH: s.fbH };
    });
  }
  if (opt.hover) {
    const [hx, hy] = opt.hover.split(',').map(Number);
    await page.mouse.move(hx, hy);
    await framesPass(page);
    await page.screenshot({ path: opt.out.replace(/\.png$/, '') + '-hover.png' });
  }
  return { report, error };
}

// Both the page and the stream carry the producer token in their URLs.
function diagnostic(message) {
  return String(message).replace(/\b(?:https?|wss?):\/\/\S*\btoken=\S+/g, '[session URL]');
}

let browser = null;
let failed = true;
try {
  const { port, token } = await Promise.race([ready, serverFailed]);
  const [vw, vh] = opt.viewport.split('x').map(Number);
  // Playwright uses zero to disable its deadlines. SwiftShader can still be
  // busy after fonts load. Wait for Chromium to return each screenshot.
  browser = await chromium.launch({ headless: true, args: ADAPTER_FLAGS[opt.adapter], timeout: 0 });
  const page = await browser.newPage({ viewport: { width: vw, height: vh }, deviceScaleFactor: Number(opt.scale) });
  page.setDefaultTimeout(0);
  const log = [];
  page.on('console', (m) => log.push(`[${m.type()}] ${diagnostic(m.text())}`));
  // A failed script or a closed stream can leave the page open without any more updates.
  const pageFailed = new Promise((_, reject) => {
    page.once('pageerror', reject);
    page.on('requestfailed', (r) => reject(new Error(r.failure().errorText)));
    page.on('response', (r) => {
      if (!r.ok()) reject(new Error(`HTTP ${r.status()} for ${new URL(r.url()).pathname}`));
    });
    page.on('websocket', (socket) => {
      socket.once('socketerror', (message) => reject(new Error(message)));
      socket.once('close', () => reject(new Error('The stream closed before the check finished')));
    });
  });
  const q = new URLSearchParams({ token });
  if (opt.view) q.set('view', opt.view);
  if (opt.kind) q.set('kind', opt.kind);
  if (opt.compat) q.set('compat', '1');
  await Promise.race([page.goto(`http://127.0.0.1:${port}/${opt.page}?${q}`), serverFailed, pageFailed]);
  // A module error can stop frame publication even after the initial checks.
  const moduleFailed = page.waitForFunction(() => globalThis.caliperViews?.caliperStats?.error)
    .then(async () => ({ report: await readReport(page) }));
  const { report, error } = await Promise.race([check(page, vw, vh), moduleFailed, serverFailed, pageFailed]);
  console.log('report:', JSON.stringify(report, null, 2));
  if (error) console.log('error:', error);
  console.log('console:\n' + [...new Set(log)].slice(0, 40).join('\n'));
  // Every texture and points check must have found nothing different.
  const bad = String(report?.checks ?? '').split(';').filter(Boolean)
    .filter((c) => Number(c.split(':')[2]) !== 0);
  if (bad.length) console.log('checks that found differences:', bad.join(' '));
  failed = !!error || !report || !!report.error || bad.length > 0;
} catch (e) {
  console.log('error:', diagnostic(e));
} finally {
  server.kill('SIGTERM');
  if (browser) await browser.close();
}
process.exitCode = failed ? 1 : 0;
