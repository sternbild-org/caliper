// Checks final replies and refusals in the browser checkpoint example.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import vm from 'node:vm';

// The package emits its Node tests in build/js/tests.
const root = fileURLToPath(new URL('../../../', import.meta.url));
const source = fs.readFileSync(path.join(root, 'examples/documentation/browser/checkpoint.js'), 'utf8');

test('the checkpoint example delivers the final reply and propagates a refusal', async () => {
  const save = vm.runInNewContext(`${source}\nsaveCheckpoint`);
  const controls = {
    async runAction(name: string) {
      assert.equal(name, 'save checkpoint');
      return { status: 'ok', message: 'saved' };
    },
  };
  assert.equal(await save(controls), 'saved');
  await assert.rejects(save({ runAction: async () => ({ status: 'error', error: { code: 'failed' } }) }), /failed/);
});
