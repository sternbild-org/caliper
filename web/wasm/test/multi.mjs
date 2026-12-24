// Several Caliper view mounts on one page (test/pages/multi.html), through the
// loader, each inside a shadow root as the <caliper-view> element mounts it.
//
//   node multi.mjs --build <build dir> --out <shot.png> [--adapter swiftshader|metal]
//                  [--views a:kind,b:kind] [--destroy I] [--python PYTHON]
//
// Starts the synthetic producer (stream_server.py), opens the page in headless
// Chromium and waits for a snapshot at every mount. With --destroy it destroys mount I and checks that
// the others keep drawing. Saves a screenshot. Headless only.
import { spawn } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';

const here = path.dirname(fileURLToPath(import.meta.url));
const opt = { adapter: 'swiftshader', python: process.env.CALIPER_PYTHON || 'python3',
              views: 'activations:heatmap,loss:series,histogram:histogram' };
for (let i = 2; i < process.argv.length; i += 2) opt[process.argv[i].replace(/^--/, '')] = process.argv[i + 1];
const FLAGS = {
  swiftshader: ['--enable-unsafe-webgpu', '--enable-features=Vulkan,WebGPU', '--use-angle=swiftshader'],
  metal: ['--enable-unsafe-webgpu', '--use-angle=metal'],
};

const server = spawn(opt.python, [path.join(here, 'stream_server.py'), '--site', opt.build],
                     { stdio: ['ignore', 'pipe', 'inherit'] });
const ready = new Promise((resolve, reject) => {
  let buf = '';
  server.stdout.on('data', (d) => {
    buf += d;
    const m = /READY (\d+) (\S+)\r?\n/.exec(buf);
    if (m) resolve({ port: Number(m[1]), token: m[2] });
  });
  server.on('exit', (c) => reject(new Error(`stream_server.py exited with ${c}`)));
});

let browser = null;
let failed = true;
try {
  const { port, token } = await ready;
  browser = await chromium.launch({ headless: true, args: FLAGS[opt.adapter], timeout: 0 });
  const page = await browser.newPage({ viewport: { width: 640, height: 820 } });
  page.setDefaultTimeout(0);
  const log = [];
  page.on('console', (m) => log.push(`[${m.type()}] ${m.text()}`));
  page.on('pageerror', (e) => log.push(`[pageerror] ${e.message}`));
  await page.goto(`http://127.0.0.1:${port}/multi.html?${new URLSearchParams({ token, views: opt.views })}`);
  await page.waitForFunction(() => globalThis.caliperMulti?.done &&
    globalThis.caliperMulti.handles.every((h) => {
      if (h.stats.error) throw new Error(h.stats.error);
      return h.stats.updates > 0;
    }));
  const report = await page.evaluate(() => ({
    preloadMs: Math.round(globalThis.caliperMulti.preloadMs),
    mounts: globalThis.caliperMulti.mounts.map((m, i) => {
      const s = globalThis.caliperMulti.handles[i].stats;
      return { view: m.view, mountMs: Math.round(m.mountMs), firstFrameMs: Math.round(m.firstFrameMs),
               frames: s.frames, updates: s.updates, heapMB: +(s.heapSize / 1e6).toFixed(1),
               heapUsedMB: +(s.heapUsed / 1e6).toFixed(1), dataViews: m.dataViews.length };
    }),
  }));
  if (opt.destroy !== undefined) {
    const d = Number(opt.destroy);
    const counts = async () => page.evaluate(() => globalThis.caliperMulti.handles.map((h) => h.stats.frames));
    // destroy() cancels the module main loop and ends its pending readbacks before it returns
    // (caliper_views_destroy), so the frame count read right after it is the last that mount publishes.
    const atDestroy = await page.evaluate((i) => {
      const h = globalThis.caliperMulti.handles[i];
      h.destroy();
      return globalThis.caliperMulti.handles.map((mount) => mount.stats.frames);
    }, d);
    // Each survivor must publish a new frame after destruction.
    await page.waitForFunction(([last, destroyed]) => globalThis.caliperMulti.handles.every((h, i) => {
      if (i === destroyed) return true;
      if (h.stats.error) throw new Error(h.stats.error);
      return h.stats.frames > last[i];
    }), [atDestroy, d]);
    const c1 = await counts();
    report.afterDestroy = {
      canvases: await page.evaluate(() => globalThis.caliperMulti.handles.filter((h) => h.canvas.isConnected).length),
      framesAtDestroy: atDestroy, framesAfter: c1,
      othersDrawing: c1.every((n, i) => i === d || n > atDestroy[i]),
      destroyedStopped: c1[d] === atDestroy[d],
    };
  }
  await page.screenshot({ path: opt.out, fullPage: true });
  console.log('report:', JSON.stringify(report, null, 2));
  console.log('console:\n' + [...new Set(log)].slice(0, 30).join('\n'));
  failed = report.mounts.length !== opt.views.split(',').length ||
           report.mounts.some((m) => !m.updates) ||
           (report.afterDestroy && (report.afterDestroy.canvases !== report.mounts.length - 1 ||
             !report.afterDestroy.othersDrawing || !report.afterDestroy.destroyedStopped));
} catch (e) {
  console.log('error:', String(e));
} finally {
  if (browser) await browser.close();
  server.kill('SIGTERM');
}
process.exit(failed ? 1 : 0);
