// A complete suffix replaces the same coordinates in the chart and the replay.
import assert from 'node:assert/strict';
import test from 'node:test';
import { StepSamples } from '../series-samples.js';

test('a restart keeps the earlier prefix and a repeated step replaces the sample', () => {
  const line = new StepSamples();
  line.apply({ from: 0n, steps: BigInt64Array.of(0n, 7n, 10n) }, Float32Array.of(1, 2, 3));
  line.apply({ from: 4n, steps: BigInt64Array.of(4n, 12n) }, Float32Array.of(4, 5));
  assert.deepEqual(line.steps, [0n, 4n, 12n]);
  line.apply({ from: 4n, steps: BigInt64Array.of(4n) }, Float32Array.of(6));
  assert.deepEqual(line.steps, [0n, 4n]);
  assert.deepEqual(line.values, [1, 6]);
});

test('a partial replacement cannot clear a line or round adjacent 64-bit steps', () => {
  const line = new StepSamples();
  const high = (1n << 63n) - 1n;
  line.apply({ from: high - 1n, steps: BigInt64Array.of(high - 1n, high) }, Float32Array.of(1, 2));
  assert.equal(line.apply({ from: 1n, steps: BigInt64Array.of(1n) }, Float32Array.of(3, 4)), false);
  line.apply({ from: high, steps: BigInt64Array.of(high) }, Float32Array.of(5));
  assert.deepEqual(line.steps, [high - 1n, high]);
  assert.deepEqual(line.values, [1, 5]);
});

test('a split wire update keeps the old line until the last value arrives', () => {
  const line = new StepSamples();
  line.apply({ from: 2n, steps: BigInt64Array.of(2n, 17n) }, Float32Array.of(1, 2));
  const part = (start: number, step: bigint) => ({
    type: 'series' as const, sub: 1, view: 'loss', total: 4, stamp_ns: 0,
    start, values: Float32Array.of(start + 1), axis: { from: 9n, steps: BigInt64Array.of(step) },
  });
  assert.equal(line.receive(part(2, 9n)), false);
  assert.deepEqual(line.steps, [2n, 17n]);
  assert.deepEqual(line.values, [1, 2]);
  assert.equal(line.receive(part(3, 17n)), true);
  assert.deepEqual(line.steps, [2n, 9n, 17n]);
  assert.deepEqual(line.values, [1, 3, 4]);
});
