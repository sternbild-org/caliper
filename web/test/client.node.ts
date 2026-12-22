import assert from 'node:assert/strict';
import test from 'node:test';
import { exchangeLinkToken, forgetSession, SESSION_KEY, storedSession } from '../src/blueprint/client.js';

// The session storage of one tab.
class TabStorage implements Storage {
  private items = new Map<string, string>();
  get length(): number { return this.items.size; }
  clear(): void { this.items.clear(); }
  getItem(key: string): string | null { return this.items.get(key) ?? null; }
  key(index: number): string | null { return [...this.items.keys()][index] ?? null; }
  removeItem(key: string): void { this.items.delete(key); }
  setItem(key: string, value: string): void { this.items.set(key, value); }
}

const base = new URL('http://127.0.0.1:7341/v0/blueprint');

// The app's /v0/session: it exchanges the launch code once.
function app(code: string) {
  const exchanged: string[] = [];
  const send = async (_url: URL | RequestInfo, init?: RequestInit): Promise<Response> => {
    const token = String((init?.headers as Record<string, string>)['Authorization']).slice('Bearer '.length);
    exchanged.push(token);
    if (token !== code || exchanged.length > 1) return new Response('{"error":"the launch code is used or expired"}', { status: 401 });
    return Response.json({ token: 'session-token', asset_token: 'asset-token', audio: true });
  };
  return { send, exchanged };
}

test('A reload of the tab keeps the browser session that the launch code gave', async () => {
  const tab = new TabStorage();
  const server = app('launch-code');
  const first = await exchangeLinkToken(base, 'launch-code', tab, server.send);
  assert.deepEqual(first, { token: 'session-token', assetToken: 'asset-token', origin: 'ui', audio: true });
  // The reloaded page has no code in its address, and it exchanges nothing.
  const reloaded = await exchangeLinkToken(base, '', tab, server.send);
  assert.deepEqual(reloaded, first);
  assert.deepEqual(server.exchanged, ['launch-code']);
});

test('A token in the link wins over the stored session, and a viewer link stores nothing', async () => {
  const tab = new TabStorage();
  tab.setItem(SESSION_KEY, JSON.stringify({ token: 'old-session', asset_token: 'old-asset', audio: false }));
  const viewer = async () => Response.json({ origin: 'viewer' });
  const read = await exchangeLinkToken(base, 'viewer-token', tab, viewer);
  assert.deepEqual(read, { token: 'viewer-token', assetToken: 'viewer-token', origin: 'viewer', audio: false });
  assert.equal(storedSession(tab)?.token, 'old-session');

  const server = app('new-code');
  assert.equal((await exchangeLinkToken(base, 'new-code', tab, server.send)).token, 'session-token');
  assert.equal(storedSession(tab)?.token, 'session-token');
});

test('A refused session leaves the tab, and a tab without one reads as a refused viewer', async () => {
  const tab = new TabStorage();
  tab.setItem(SESSION_KEY, JSON.stringify({ token: 'session-token', asset_token: 'asset-token', audio: false }));
  forgetSession(tab);
  assert.equal(storedSession(tab), null);
  const none = await exchangeLinkToken(base, '', tab, async () => { throw new Error('no request expected'); });
  assert.deepEqual(none, { token: '', assetToken: '', origin: 'viewer', audio: false });
  // A damaged entry reads as none.
  tab.setItem(SESSION_KEY, '{"token": 7}');
  assert.equal(storedSession(tab), null);
});

test('A refused launch code cannot become a viewer credential', async () => {
  const tab = new TabStorage();
  const server = app('launch');
  await exchangeLinkToken(base, 'launch', tab, server.send);
  const replay = await exchangeLinkToken(base, 'launch', tab, server.send);
  assert.equal(replay.token, '');
  assert.equal(replay.assetToken, '');
});

test('A lost exchange leaves the launch code out of the viewer link', async () => {
  const credentials = await exchangeLinkToken(base, 'launch', new TabStorage(), async () => {
    throw new TypeError('offline');
  });
  assert.equal(credentials.token, '');
  assert.equal(credentials.assetToken, '');
});
