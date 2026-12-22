import assert from 'node:assert/strict';
import test from 'node:test';
import { refusalEnvelope, SessionConnection } from '../src/blueprint/connection.js';
import type { PageCredentials } from '../src/blueprint/page.js';

// A server that the test answers by hand: each request waits for its answer.
class HeldServer {
  requests: { name: string; headers: Record<string, string>; body: string; answer(status: number, body: string): void }[] = [];
  private waiters: { count: number; resolve(): void }[] = [];
  readonly fetch = (url: URL | RequestInfo, init?: RequestInit): Promise<Response> => new Promise((resolve, reject) => {
    const name = String(url).split('/commands/')[1] ?? '';
    init?.signal?.addEventListener('abort', () => reject(new DOMException('aborted', 'AbortError')));
    this.requests.push({
      name, headers: { ...(init?.headers as Record<string, string>) }, body: String(init?.body ?? ''),
      answer: (status, body) => resolve(new Response(body, { status })),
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
  server.requests[0].answer(200, '{"id":"api-1","ok":true,"result":{}}');
  assert.equal(await first, '{"id":"api-1","ok":true,"result":{}}');
  await server.arrived(2);
  assert.equal(server.requests[1].body, '{"name":"lr","value":0.3}');
  server.requests[1].answer(200, '{"id":"api-2","ok":true,"result":{}}');
  assert.equal(await release, '{"id":"api-2","ok":true,"result":{}}');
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
  assert.equal(await old, '');
  for (let i = 0; i < 4; i++) {
    await server.arrived(i + 1);
    server.requests[i].answer(200, '{"id":"api","ok":true,"result":{}}');
  }
  await Promise.all([sent, other, newer, release]);
  assert.deepEqual(server.requests.map((r) => r.body), [
    '{"name":"save"}', '{"name":"wd","value":0.1}', '{"name":"lr","value":0.25}', '{"name":"lr","value":0.3}',
  ]);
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
  server.requests[0].answer(400, '{"error":"the x-caliper-source-panel header is repeated"}');
  assert.deepEqual(JSON.parse(await answer), JSON.parse(refusalEnvelope(400, '{"error":"the x-caliper-source-panel header is repeated"}')));
  assert.equal(JSON.parse(await answer).error.code, 'http.400');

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
  assert.equal(await lost, '');
  assert.equal(await after, '');
  assert.equal(server.requests.length, 1);
});

test('The event cursor follows a snapshot, discards a gap and leaves the command path free', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const connection = new SessionConnection(base, credentials, () => reads.signal, server.fetch);
  const updates: unknown[] = [];
  const watch = connection.follow((events, snapshot) => { updates.push([events, snapshot]); });
  const answer = (index: number, cursor: number, lost = 0) => server.requests[index].answer(200,
    JSON.stringify({ ok: true, result: { cursor, lost, events: [{ kind: 'chat', stamp: cursor }] } }));
  assert.equal(server.requests[0].name, 'events.wait');
  assert.deepEqual(JSON.parse(server.requests[0].body), { snapshot: true });
  answer(0, 7);
  await server.arrived(2);
  assert.deepEqual(JSON.parse(server.requests[1].body), { cursor: 7, follow: true });
  const pause = connection.submit('run.pause', '{"op":"pause"}', {});
  await server.arrived(3);
  assert.equal(server.requests[2].name, 'run.pause');
  server.requests[2].answer(200, '{"ok":true}');
  assert.equal(await pause, '{"ok":true}');
  answer(1, 8);
  await server.arrived(4);
  assert.deepEqual(JSON.parse(server.requests[3].body), { cursor: 8, follow: true });
  answer(3, 12, 3);
  await server.arrived(5);
  assert.deepEqual(JSON.parse(server.requests[4].body), { snapshot: true });
  answer(4, 15);
  await server.arrived(6);
  assert.deepEqual(JSON.parse(server.requests[5].body), { cursor: 15, follow: true });
  assert.deepEqual(updates, [
    [[{ kind: 'chat', stamp: 7 }], true], [[{ kind: 'chat', stamp: 8 }], false], [[{ kind: 'chat', stamp: 15 }], true],
  ]);
  reads.abort();
  await assert.rejects(watch, { name: 'AbortError' });
  assert.equal(server.requests.length, 6);
});

test('Only the person follows the session and a refused credential ends the watch', async () => {
  const server = new HeldServer();
  const reads = new AbortController();
  const viewer = new SessionConnection(base, { ...credentials, origin: 'viewer' }, () => reads.signal, server.fetch);
  await viewer.follow(() => assert.fail());
  assert.equal(server.requests.length, 0);
  const watch = new SessionConnection(base, credentials, () => reads.signal, server.fetch).follow(() => assert.fail());
  server.requests[0].answer(401, '{}');
  assert.equal(await watch, 'http.401');
  assert.equal(server.requests.length, 1);
});
