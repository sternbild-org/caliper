// Exercise Node's package resolver without the DOM or a browser bundler.
import assert from 'node:assert/strict';
import test from 'node:test';
import { connect, hasAudioQueryFlag, type StreamClient } from '@caliper/view/client';
import { CATEGORICAL } from '@caliper/view/colors';
import { kindName } from '@caliper/view/protocol';
import { emit, StaticSource } from '@caliper/view/testing';

test('The package entry points work in Node without a DOM', async () => {
  assert.equal(typeof document, 'undefined');
  assert.equal(typeof connect, 'function');
  assert.equal(hasAudioQueryFlag('?audio=1'), true);
  assert.ok(CATEGORICAL.length);
  const source = new StaticSource();
  const client: StreamClient = source;
  source.addView('sample', 'image');
  assert.equal(kindName(client.views[0].kind), 'image');
  const states: string[] = [];
  emit([{ onStatus: state => states.push(state) }], 'onStatus', client.state);
  assert.deepEqual(states, [client.state]);
  const root = await import('@caliper/view');
  assert.deepEqual(Object.keys(root), ['CaliperControls', 'CaliperView', 'ReplaySource', 'connect', 'parseRecording']);
});
