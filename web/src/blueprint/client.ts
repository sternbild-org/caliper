// The browser session of Open in Browser (Caliper API, src/app/api/api_server.h,
// THE BROWSER SESSION). The link's token is a single-use launch code: the page
// exchanges it once at POST /v0/session for the session token and an asset
// token for the addresses of the views' files. The page keeps both in the
// session storage of its tab, never in an address, so that a reload keeps the
// session. The read-only preview's link carries the viewer token instead, for
// which /v0/session answers the viewer origin and the audio capability when
// available.

import { HTTP_API_PREFIX } from '../../../sdk/js/versions.gen.js';
import type { PageCredentials } from './page.js';

const sessionUrl = (base: URL) => new URL(`/${HTTP_API_PREFIX}/session`, base);

/**
 * The key of the session's credentials in the tab's session storage. The storage
 * belongs to the page's origin, http://127.0.0.1:<port>, thus to one app.
 */
export const SESSION_KEY = 'caliper.session';

interface Stored { token: string; asset_token: string; audio: boolean }

/**
 * The credentials of the tab's browser session, as the last exchange stored them, or null.
 * Session storage follows the default cache of MSAL.js and oidc-client-ts: the browser keeps
 * it across a reload of the tab and clears it when the tab closes, a page of another origin
 * cannot read it, and the browser never sends it by itself, as it sends a cookie.
 */
export function storedSession(storage: Storage | null = sessionStore()): PageCredentials | null {
  try {
    const value = JSON.parse(storage?.getItem(SESSION_KEY) ?? 'null') as Partial<Stored> | null;
    if (!value || typeof value.token !== 'string' || !value.token || typeof value.asset_token !== 'string' ||
        !value.asset_token) return null;
    return { token: value.token, assetToken: value.asset_token, origin: 'ui', audio: value.audio === true };
  } catch {
    return null;
  }
}

/** Forgets the tab's browser session, which the app refused: the next start needs a new link. */
export function forgetSession(storage: Storage | null = sessionStore()): void {
  try {
    storage?.removeItem(SESSION_KEY);
  } catch {
    // A browser without storage keeps nothing to forget.
  }
}

function sessionStore(): Storage | null {
  try {
    return globalThis.sessionStorage ?? null;
  } catch {
    // A browser that refuses storage to this page: the session lasts as long as the page.
    return null;
  }
}

/**
 * A link wins over stored credentials. The app identifies a viewer link.
 * An older app without this endpoint serves viewer links only. A failed
 * exchange must never put an unconfirmed launch code back in the address.
 * With no link, read the stored session of the tab.
 */
export async function exchangeLinkToken(base: URL, link: string, storage: Storage | null = sessionStore(),
                                        send: typeof fetch = fetch.bind(globalThis)): Promise<PageCredentials> {
  const viewer: PageCredentials = { token: link, assetToken: link, origin: 'viewer', audio: false };
  if (!link) return storedSession(storage) ?? viewer;
  const refused = { ...viewer, token: '', assetToken: '' };
  try {
    const res = await send(sessionUrl(base), { method: 'POST', headers: { 'Authorization': `Bearer ${link}` }, cache: 'no-store' });
    if (res.status === 404) return viewer;
    if (res.status !== 200) return refused;
    const body = (await res.json()) as { token?: string; asset_token?: string; audio?: boolean; origin?: string };
    const audio = body.audio === true;
    if (body.origin === 'viewer') return { ...viewer, audio };
    if (!body.token || !body.asset_token) return refused;
    const stored: Stored = { token: body.token, asset_token: body.asset_token, audio };
    try {
      storage?.setItem(SESSION_KEY, JSON.stringify(stored));
    } catch {
      // Without storage, a reload asks for a new link.
    }
    return { token: body.token, assetToken: body.asset_token, origin: 'ui', audio };
  } catch {
    return refused;
  }
}

/**
 * The launch code leaves the address before the exchange starts. The session lasts until the app
 * ends it: a new Open in Browser, a quit, or a second exchange of the same code. The page ends
 * nothing when it unloads, because at that moment it cannot tell a reload from a close, as
 * Jupyter Server and the VS Code server end nothing when a tab closes. A closed tab takes its
 * credentials with it, because the browser clears the tab's session storage.
 */
export function holdSession(): void {
  const address = new URL(location.href);
  if (!address.searchParams.has('token')) return;
  address.searchParams.delete('token');
  history.replaceState(history.state, '', address.href);
}
