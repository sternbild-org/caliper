import assert from 'node:assert/strict';
import test from 'node:test';
import { refusalEnvelope, SessionConnection, type CommandAnswer } from '../src/blueprint/connection.js';
import type { PageCredentials } from '../src/blueprint/page.js';

// A server that the test answers by hand: each request waits for its answer.
class HeldServer {
  requests: { name: string; headers: Record<string, string>; body: string; answer(status: number, body: string, completed?: number): void }[] = [];
  private waiters: { count: number; resolve(): void }[] = [];
  readonly fetch = (url: URL | RequestInfo, init?: RequestInit): Promise<Response> => new Promise((resolve, reject) => {
    const name = String(url).split('/commands/')[1] ?? '';
    init?.signal?.addEventListener('abort', () => reject(new DOMException('aborted', 'AbortError')));
    this.requests.push({
      name, headers: { ...(init?.headers as Record<string, string>) }, body: String(init?.body ?? ''),
      answer: (status, body, completed) => resolve(new Response(body, {
        status, headers: completed === undefined ? {} : { 'X-Caliper-Completed': String(completed) },
      })),
    });
    for (const w of this.waiters.filter((w) => this.requests.length >= w.count)) w.resolve();
    this.waiters = this.waiters.filter((w) => this.requests.length < w.count);
  });
  /** Resolves when `count` requests have come. */
  arrived(count: number): Promise<void> {
    if (this.requests.length >= count) return Promise.resolve();
    return new Promise((resolve) => this.waiters.push({ count, resolve }));
  }
}

const credentials: PageCredentials = { token: 'session-token', assetToken: 'asset', origin: 'ui', audio: false };
const base = new URL('http://127.0.0.1:7341/v0/blueprint');

test('The person\'s commands reach the app one at a time, in the order of the input', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const first = connection.submit('run.set_param', '{"name":"lr","value":0.2}', { source_panel: 'lr', parameter_drag: true });
  const release = connection.submit('run.set_param', '{"name":"lr","value":0.3}', { source_panel: 'lr' });
  await server.arrived(1);
  // The release waits until the drag value has its answer.
  assert.equal(server.requests.length, 1);
  server.requests[0].answer(200, '{"id":"api-1","ok":true,"result":{}}', 7);
  // The number places the command in the order of the completed commands.
  assert.deepEqual(await first, { envelope: '{"id":"api-1","ok":true,"result":{}}', completed: 7 });
  await server.arrived(2);
  assert.equal(server.requests[1].body, '{"name":"lr","value":0.3}');
  server.requests[1].answer(200, '{"id":"api-2","ok":true,"result":{}}');
  assert.deepEqual(await release, { envelope: '{"id":"api-2","ok":true,"result":{}}', completed: 0 });
});

test('A waiting drag value gives way to a newer one of the same control, and the release keeps its place', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const sent = connection.submit('run.action', '{"name":"save"}', { source_panel: 'save' });
  const old = connection.submit('run.set_param', '{"name":"lr","value":0.2}', { source_panel: 'lr', parameter_drag: true });
  const other = connection.submit('run.set_param', '{"name":"wd","value":0.1}', { source_panel: 'wd', parameter_drag: true });
  const newer = connection.submit('run.set_param', '{"name":"lr","value":0.25}', { source_panel: 'lr', parameter_drag: true });
  const release = connection.submit('run.set_param', '{"name":"lr","value":0.3}', { source_panel: 'lr' });
  assert.deepEqual(await old, { envelope: '', completed: 0 });
  for (let i = 0; i < 4; i++) {
    await server.arrived(i + 1);
    server.requests[i].answer(200, '{"id":"api","ok":true,"result":{}}');
  }
  await Promise.all([sent, other, newer, release]);
  assert.deepEqual(server.requests.map((r) => r.body), [
    '{"name":"save"}', '{"name":"wd","value":0.1}', '{"name":"lr","value":0.25}', '{"name":"lr","value":0.3}',
  ]);
});

test('While an answer is late, a cursor and a state keep one waiting value, and a press between two values keeps both', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const sent: Promise<CommandAnswer>[] = [];
  const send = (name: string, args: object, panel = 'axis') =>
    sent.push(connection.submit(name, JSON.stringify(args), { source_panel: panel }));
  const drag = (from: number, to: number) => {
    for (let step = from; step <= to; step++) {
      send('cursor.set', { step, playing: false });
      send('state.set', { id: 'shown', value: step });
    }
  };
  send('state.set', { id: 'first', value: 0 });
  await server.arrived(1);
  send('cursor.set', { speed: 2 });
  send('state.set', { id: 'other', value: 1 });
  send('state.set', { id: 'shown', value: 1 }, 'panel');
  drag(1, 40);
  send('run.action', { name: 'save' });
  drag(41, 80);
  const expected = [
    ['state.set', { id: 'first', value: 0 }],
    ['cursor.set', { speed: 2 }],
    ['state.set', { id: 'other', value: 1 }],
    ['state.set', { id: 'shown', value: 1 }],
    ['cursor.set', { step: 40, playing: false }],
    ['state.set', { id: 'shown', value: 40 }],
    ['run.action', { name: 'save' }],
    ['cursor.set', { step: 80, playing: false }],
    ['state.set', { id: 'shown', value: 80 }],
  ];
  const answered = Promise.all(sent);
  for (let i = 0; ; i++) {
    await Promise.race([server.arrived(i + 1), answered]);
    if (server.requests.length === i) break;
    server.requests[i].answer(200, `{"id":"api-${i}","ok":true,"result":{}}`);
  }
  assert.deepEqual(server.requests.map((r) => [r.name, JSON.parse(r.body)]), expected);
  assert.equal((await answered).filter((answer) => answer.envelope !== '').length, expected.length);
});

test('Values of two instruments with the same IDs do not replace each other', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const sent: Promise<unknown>[] = [];
  const drag = (instrument: string, value: number) => sent.push(connection.submit('run.set_param',
    JSON.stringify({ name: instrument, value }), { source_panel: 'gain', parameter_drag: true, instrument }));
  const state = (instrument: string, value: number) => sent.push(connection.submit('state.set',
    JSON.stringify({ id: 'shown', value, instrument }), { source_panel: 'axis', instrument }));
  drag('a', 0);
  await server.arrived(1);
  drag('a', 1);
  drag('a', 2);
  state('a', 3);
  drag('b', 4);
  state('b', 5);
  const expected = [['a', 0], ['a', 2], ['a', 3], ['b', 4], ['b', 5]];
  const answered = Promise.all(sent);
  for (let i = 0; ; i++) {
    await Promise.race([server.arrived(i + 1), answered]);
    if (server.requests.length === i) break;
    server.requests[i].answer(200, `{"id":"api-${i}","ok":true,"result":{}}`);
  }
  assert.deepEqual(server.requests.map(({ body }) => {
    const args = JSON.parse(body) as { name?: string; instrument?: string; value: number };
    return [args.instrument ?? args.name, args.value];
  }), expected);
});

test('A command carries the context of its control, and a refused request answers as a command', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const answer = connection.submit('run.set_param', '{}', {
    source_panel: 'lr slider', parameter_drag: true, control_attachment: 'train.py/17/42/1/2',
  });
  await server.arrived(1);
  const headers = server.requests[0].headers;
  assert.equal(headers['Authorization'], 'Bearer session-token');
  assert.equal(headers['X-Caliper-Source-Panel'], 'lr%20slider');
  assert.equal(headers['X-Caliper-Parameter-Drag'], '1');
  assert.equal(headers['X-Caliper-Control-Attachment'], 'train.py%2F17%2F42%2F1%2F2');
  server.requests[0].answer(400, '{"error":"Send the x-caliper-source-panel header only once."}');
  assert.deepEqual(JSON.parse((await answer).envelope), JSON.parse(refusalEnvelope(400, '{"error":"Send the x-caliper-source-panel header only once."}')));
  assert.equal(JSON.parse((await answer).envelope).error.code, 'http.400');

  // A command without a drag sends no drag header, and one without an attachment sends none.
  const plain = connection.submit('run.action', '{}', { source_panel: 'save' });
  await server.arrived(2);
  assert.equal(server.requests[1].headers['X-Caliper-Parameter-Drag'], undefined);
  assert.equal(server.requests[1].headers['X-Caliper-Control-Attachment'], undefined);
  server.requests[1].answer(200, '{"id":"api-3","ok":true,"result":{}}');
  await plain;
});

test('A command without an answer gives an empty answer, and a stopped page sends nothing more', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const lost = connection.submit('run.action', '{}', { source_panel: 'save' });
  const after = connection.submit('run.action', '{}', { source_panel: 'save' });
  await server.arrived(1);
  reads.abort();
  assert.deepEqual(await lost, { envelope: '', completed: 0 });
  assert.deepEqual(await after, { envelope: '', completed: 0 });
  assert.equal(server.requests.length, 1);
});

test('Points of a pen gesture join the waiting ones, and each command gets the answer of the one that carried it', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const sent: Promise<CommandAnswer>[] = [];
  const send = (args: object) => sent.push(connection.submit('stroke.input', JSON.stringify(
    { window: 'page-a', panel: 'draw_pad', ...args }), { source_panel: 'draw_pad' }));
  const ink = (gesture: number, point: [number, number], radius = 1.95) =>
    send({ gesture, action: 'ink', erase: false, radius, points: [point] });
  ink(1, [1, 2]);
  await server.arrived(1);
  ink(1, [2, 2]);
  ink(1, [3, 2.5]);
  ink(1, [4, 2]);
  send({ gesture: 1, action: 'release' });
  ink(2, [5, 5]);
  ink(2, [6, 5], 2.5);
  ink(3, [7, 5], 2.5);
  send({ gesture: 4, action: 'clear' });
  send({ gesture: 5, action: 'clear' });
  const expected = [
    [1, 'ink', [[1, 2]]], [1, 'ink', [[2, 2], [3, 2.5], [4, 2]]], [1, 'release', undefined], [2, 'ink', [[5, 5]]],
    [2, 'ink', [[6, 5]]], [3, 'ink', [[7, 5]]], [4, 'clear', undefined], [5, 'clear', undefined],
  ];
  const answered = Promise.all(sent);
  for (let i = 0; ; i++) {
    await Promise.race([server.arrived(i + 1), answered]);
    if (server.requests.length === i) break;
    server.requests[i].answer(200, `{"id":"api-${i}","ok":true,"result":{}}`);
  }
  assert.deepEqual(server.requests.map(({ body }) => {
    const args = JSON.parse(body) as { gesture: number; action: string; points?: number[][] };
    return [args.gesture, args.action, args.points];
  }), expected);
  const ids = (await answered).map((answer) => (JSON.parse(answer.envelope) as { id: string }).id);
  assert.deepEqual(ids.slice(0, 5), ['api-0', 'api-1', 'api-1', 'api-1', 'api-2']);
});
