// Check the archive in an empty project. Only the compiler and browser come from the workspace.
import { execFileSync } from 'node:child_process';
import { mkdtempSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { checkBrowser } from '../../tests/install/js-package.mjs';

const root = fileURLToPath(new URL('../../', import.meta.url));
const project = mkdtempSync(join(tmpdir(), 'caliper-js-'));

try {
  const output = execFileSync('npm', [
    'pack', '-w', 'sdk/js', '--pack-destination', project, '--json', '--offline',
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
    import { connect as open, hasAudioQueryFlag } from '@caliper/view/client';
    import { colormapLut } from '@caliper/view/colors';
    import { decode, type Commands } from '@caliper/view/protocol';
    import { emit, StaticSource } from '@caliper/view/testing';
    console.log(import.meta.resolve('@caliper/view'));
  `);
  execFileSync(join(root, 'node_modules/.bin/tsc'), [
    '--noEmit', '--strict', '--skipLibCheck', 'false', '--module', 'NodeNext', '--target', 'ES2022', 'consumer.mts',
  ], options);
  console.log('TypeScript checked the installed declarations.');
  const url = execFileSync(process.execPath, ['consumer.mts'], { cwd: project, encoding: 'utf8' });
  const entry = fileURLToPath(url.trim());
  // Node resolves symlinks in the entry. Resolve them in the server root too,
  // or a symlink in the temporary path puts host directories in the import map.
  const path = relative(realpathSync(project), entry).replaceAll('\\', '/');
  console.log('Node imported', path);
  if (process.argv.includes('--browser')) {
    await checkBrowser(entry);
    // The import map points the static page at the same installed file that Node resolved.
    writeFileSync(join(project, 'index.html'), `<script type="importmap">
      {"imports":{"@caliper/view":"./${path}"}}
    </script><body></body>`);
    execFileSync(join(root, 'node_modules/.bin/playwright'), [
      'test', '--config', join(root, 'tests/install'), '--project=swiftshader',
      '--output', join(project, 'results'), 'js-scene.spec.ts',
    ], options);
  }
} finally {
  rmSync(project, { recursive: true, force: true });
}
