// Exercise Node's package resolver without the DOM or a browser bundler.
import assert from 'node:assert/strict';
import test from 'node:test';
import { connect, hasAdapter, hasAudioQueryFlag, LOADER_FILE } from '@caliper/view/client';
import { CATEGORICAL } from '@caliper/view/colors';
import { kindName } from '@caliper/view/protocol';

test('The package entry points work in Node without a DOM', async () => {
  assert.equal(typeof document, 'undefined');
  assert.equal(typeof connect, 'function');
  assert.equal(hasAudioQueryFlag('?audio=1'), true);
  assert.ok(CATEGORICAL.length);
  assert.equal(typeof hasAdapter, 'function');
  assert.equal(typeof LOADER_FILE, 'string');
  assert.equal(typeof kindName, 'function');
  const root = await import('@caliper/view');
  assert.deepEqual(Object.keys(root), ['CaliperControls', 'CaliperView', 'ReplaySource', 'connect', 'parseRecording']);
});
