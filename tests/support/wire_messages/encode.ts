// Check message refusals or write the Caliper JS encoder's output at the original minor version.
import { throws } from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { decode, decodeFrame, encode, MessageError } from '../../../sdk/js/protocol/codec.js';

for (const name of readFileSync(0, 'utf8').trimEnd().split('\n')) {
  const bytes = readFileSync(name);
  if (process.argv[2] === '--reject') {
    throws(() => decode(bytes), (error: unknown) => error instanceof MessageError && error.code === 'bad_request', name);
    continue;
  }
  const message = decode(bytes);
  if (message.type === 'unknown') throw new Error(name);
  writeFileSync(join(process.argv[2], name), encode(message, decodeFrame(bytes).minor));
}
