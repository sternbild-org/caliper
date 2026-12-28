// Check the archive in an empty project. Only the compiler and browser come from the workspace.
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';

const root = fileURLToPath(new URL('../../', import.meta.url));
const project = mkdtempSync(join(tmpdir(), 'caliper-js-'));

async function checkBrowser(entry) {
  const browser = await chromium.launch();
  try {
    const page = await browser.newPage();
    // Load the installed bundle without a server. Each constructor must belong to the page's registry.
    await page.evaluate(async url => {
      const { CaliperView, CaliperControls } = await import(url);
      for (const Element of [CaliperView, CaliperControls]) {
        const element = new Element();
        if (customElements.get(element.localName) !== Element) throw new Error('Unregistered element');
      }
    }, `data:text/javascript;base64,${readFileSync(entry, 'base64')}`);
    console.log('Chromium registered both installed elements.');
  } finally {
    await browser.close();
  }
}

try {
  const output = execFileSync('npm', [
    'pack', '-w', 'sdk/js', '--pack-destination', project, '--json', '--offline', '--ignore-scripts',
  ], { cwd: root, encoding: 'utf8' });
  const [archive] = JSON.parse(output);
  console.log(archive.id, archive.files.map(file => file.path));
  const options = { cwd: project, stdio: 'inherit' };
  writeFileSync(join(project, 'package.json'), '{"private":true,"type":"module"}\n');
  execFileSync('npm', [
    'install', '--offline', '--ignore-scripts', '--no-audit', '--no-fund', './' + archive.filename,
  ], options);

  // Node runs the same file that TypeScript checks. Named imports require actual runtime bindings.
  writeFileSync(join(project, 'consumer.mts'), `
    import { CaliperControls, CaliperView, connect, parseRecording, ReplaySource } from '@caliper/view';
    import type { Message, ParsedRecording, StreamClient } from '@caliper/view';
    console.log(import.meta.resolve('@caliper/view'));
  `);
  execFileSync(join(root, 'node_modules/.bin/tsc'), [
    '--noEmit', '--strict', '--skipLibCheck', 'false', '--module', 'NodeNext', '--target', 'ES2022', 'consumer.mts',
  ], options);
  console.log('TypeScript checked the installed declarations.');
  const url = execFileSync(process.execPath, ['consumer.mts'], { cwd: project, encoding: 'utf8' });
  const entry = fileURLToPath(url.trim());
  console.log('Node imported', relative(project, entry));
  if (process.argv.includes('--browser')) await checkBrowser(entry);
} finally {
  rmSync(project, { recursive: true, force: true });
}
