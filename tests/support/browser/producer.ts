// The mock producer (mock_server.py) for the browser tests of both packages,
// with the WebAssembly views' files served beside the page: started per test
// with its own options, its stdout read for the URL and for every EVENT and
// CONTROL it receives.

import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import readline from 'node:readline';
import { fileURLToPath } from 'node:url';
import { CALIPER_PYTHON, CALIPER_WASM_DIR } from '../../../sdk/js/env.gen.js';
import { STREAM_PATH } from '../../../sdk/js/protocol/messages.js';
import { BLANK_PAGE, JS_DIST, REPO, wireModule } from './util.js';

const SERVER = fileURLToPath(new URL('./mock_server.py', import.meta.url));
const PYTHON = process.env[CALIPER_PYTHON] ?? path.join(REPO, '.venv', 'bin', 'python');
// The WebAssembly views' three files: CALIPER_WASM_DIR, else the package's
// _web folder, where tools/package/build_wasm.py and tools/package/fetch_wasm.py put them.
export const WASM = process.env[CALIPER_WASM_DIR] ?? path.join(REPO, 'sdk', 'python', 'caliper', '_web');
export const HAVE_PYTHON = fs.existsSync(PYTHON);

export interface ProducerEvent { view: string; type: string; detail: Record<string, unknown>; sub?: number; seq?: number }
export interface Producer {
  /** The address of the page index.html, with the session token. */
  url: string;
  origin: string;
  /** The address of the stream, with the session token. */
  ws: string;
  events: ProducerEvent[];
  controls: Record<string, unknown>[];
  /** Every other line of JSON it printed, such as --edges' values. */
  printed: Record<string, unknown>[];
  releaseSave(): void;
  stop(): void;
}

/**
 * Starts mock_server.py with these options. It serves the folder dist with its
 * page, or the bundles of Caliper JS with the blank page, and the WebAssembly
 * views of the folder wasm. With wasm null it answers 404 for them.
 */
export async function startProducer(args: string[] = [],
                                    { dist, wasm = WASM }: { dist?: string; wasm?: string | null } = {}): Promise<Producer> {
  const pages = dist ? ['--dist', dist] : ['--dist', JS_DIST, '--page', BLANK_PAGE];
  const views = wasm === null ? [] : ['--wasm', wasm];
  const input = args.includes('--hold-save') ? 'pipe' : 'ignore';
  const proc = spawn(PYTHON, [SERVER, '--wire', wireModule(), ...pages, ...views, ...args], { stdio: [input, 'pipe', 'inherit'] });
  const lines = readline.createInterface({ input: proc.stdout! });
  const events: ProducerEvent[] = [];
  const controls: Record<string, unknown>[] = [];
  const printed: Record<string, unknown>[] = [];
  const url = await new Promise<string>((ok, fail) => {
    proc.once('exit', (code) => fail(new Error(`mock_server.py exited with ${code}`)));
    lines.on('line', (line) => {
      if (line.startsWith('http://')) ok(line.trim());
      else if (line.startsWith('{')) {
        const j = JSON.parse(line) as { event?: ProducerEvent; control?: Record<string, unknown> };
        if (j.event) events.push(j.event);
        else if (j.control) controls.push(j.control);
        else printed.push(j);
      }
    });
  });
  const { origin, host, search } = new URL(url);
  return { url, origin, ws: `ws://${host}${STREAM_PATH}${search}`, events, controls, printed,
    releaseSave: () => { proc.stdin!.end(); }, stop: () => { proc.kill(); } };
}
