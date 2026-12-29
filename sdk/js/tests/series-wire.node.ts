import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import { decode, decodeFrame, encode, encodeFrame, MessageError } from '../protocol/codec.js';

const fixture = (name: string) =>
  new Uint8Array(readFileSync(new URL('../../../tests/support/fixtures/wire_v3/' + name + '.bin', import.meta.url)));

test('SERIES keeps exact steps and leaves index frames unchanged', () => {
  for (const name of ['series_steps/rewind', 'series_steps/maximum', 'v3_2/series_stamps', 'series']) {
    const bytes = fixture(name);
    const msg = decode(bytes);
    assert.equal(msg.type, 'series');
    if (name === 'series_steps/rewind') {
      assert.deepEqual(msg.axis, { from: 5n, steps: BigInt64Array.of(9n, 17n) });
    } else if (name === 'series_steps/maximum') {
      const max = (1n << 63n) - 1n;
      assert.deepEqual(msg.axis, { from: max, steps: BigInt64Array.of(max) });
    } else {
      assert.equal(msg.axis, undefined);
    }
    assert.deepEqual(encode(msg, decodeFrame(bytes).minor), bytes);
  }
});

test('SERIES refuses a mismatched, negative, duplicate or decreasing step', () => {
  const frame = decodeFrame(fixture('series_steps/rewind'));
  for (const steps of [[9n], [-1n, 9n], [9n, 9n], [17n, 9n]]) {
    const section = { ...frame.sections[1], shape: [steps.length], bytes: new Uint8Array(BigInt64Array.from(steps).buffer) };
    const bytes = encodeFrame(frame.type, { ...frame.meta, replace_from: 0 }, [frame.sections[0], section]);
    assert.throws(() => decode(bytes), (e) => e instanceof MessageError && e.code === 'bad_request');
  }
});
