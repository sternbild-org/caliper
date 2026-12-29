// Write the Caliper JS encoder's output at the minor version of each example.
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { decode, decodeFrame, encode } from '../../../sdk/js/protocol/codec.js';

for (const name of readFileSync(0, 'utf8').trimEnd().split('\n')) {
  const bytes = readFileSync(name);
  const message = decode(bytes);
  if (message.type === 'unknown') throw new Error(name);
  writeFileSync(join(process.argv[2], name), encode(message, decodeFrame(bytes).minor));
}
