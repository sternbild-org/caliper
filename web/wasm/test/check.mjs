// Headless check of Caliper's views in the browser (web/wasm/README.md).
//
//   node check.mjs --build <build dir> --out <shot.png> [--adapter swiftshader|metal]
//                  [--view NAME] [--kind KIND] [--heat WxH]
//                  [--viewport WxH] [--scale S] [--page demo.html]
//                  [--python PYTHON] [--dataview JSON]
//                  [--points N] [--dims 2|3]
//                  [--compat 1]
//
// Starts the synthetic producer (stream_server.py) on 127.0.0.1, which serves
// the build directory over HTTP and the stream on /v3/stream on one port, as
// caliper.serve() does. Opens the page in headless Chromium with WebGPU, waits
// until the module applies the requested snapshots and completes each
// texture or labeled points comparison, prints the module's report
// (module.caliperStats) as JSON and saves a screenshot. It exits with 1 when the
// module reports an error or any of its texture or points checks found a
// difference. With --dataview it asks
// for that data view (VIEW_REQUEST) before the screenshot and reports the
// data views the producer resolved.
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
const opt = { adapter: 'swiftshader', viewport: '1280x800', scale: '1', page: 'demo.html',
              python: process.env.CALIPER_PYTHON || 'python3' };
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

async function check(page) {
  await page.waitForFunction((view) => {
    const s = globalThis.caliperViews?.caliperStats;
    if (!s) return false;
    // live.h assigns 1, 2 and 3 to heatmaps, images and points. The
    // synthetic producer supplies categorical labels for every points view.
    if (!s.updates || !s.viewInfo) return false;
    const names = s.viewInfo.split(';').map((v) => v.split(':')[0]);
    // The producer announces these views. A named mount subscribes to just one of them.
    const expected = view ? [view] : ['activations', 'loss', 'histogram', 'image', 'edges', 'embedding'];
    if (!expected.every((name) => names.includes(name))) return false;
    const views = s.viewInfo.split(';').filter((v) => /:kind=[123],/.test(v));
    if (!views.length) return true;
    // A draw can precede the first readback. Require a result for each view.
    const checked = new Set(s.checks.split(';').map((c) => c.split(':')[0]));
    return s.checkState === 2 && views.every((v) => checked.has(v.split(':')[0]));
  }, opt.view);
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
  const report = await readReport(page);
  await page.screenshot({ path: opt.out });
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
  const { report, error } = await Promise.race([check(page), moduleFailed, serverFailed, pageFailed]);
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
