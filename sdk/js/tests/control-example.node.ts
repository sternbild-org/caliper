// Checks that the live page example waits for the final control reply.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { runInNewContext } from 'node:vm';
import type { StreamClient } from '../client/stream.js';
import { sendControl } from '../controls/run.js';
import type { ControlReplyMsg } from '../protocol/messages.js';

test('Live Page Example Waits for the Final Action Reply', async () => {
  const source = readFileSync(new URL('../../../examples/documentation/browser/checkpoint.js', import.meta.url), 'utf8');
  const example = source.match(/^(async function saveCheckpoint\b[^]*)$/);
  assert.ok(example, 'The live page needs an executable checkpoint example.');
  const saveCheckpoint = runInNewContext(`(${example[1]})`);

  // Use the same final-reply promise as the controls element.
  function run(...replies: ControlReplyMsg[]) {
    const client = {
      control(request, notify) {
        assert.equal(request.name, 'save checkpoint');
        for (const reply of replies) notify?.(reply);
        return replies[0]?.request_id ?? null;
      },
    } as StreamClient;
    return saveCheckpoint({ runAction: (name: string) => sendControl(client, { op: 'run', name }) });
  }

  const queued: ControlReplyMsg = { type: 'control_reply', op: 'run', request_id: 1, status: 'queued' };
  assert.equal(await run(), null);
  assert.equal(await run(queued, { ...queued, status: 'ok', message: 'saved' }), 'saved');
  await assert.rejects(run(queued, { ...queued, status: 'error', error: { code: 'not_attached', message: 'closed' } }),
    { message: 'closed' });
});
