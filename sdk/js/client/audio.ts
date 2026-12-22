/** The socket and the page must agree on the user's audio opt-in before
 * the host sends audio. Only the audio=1 query parameter opts in. */
export function hasAudioQueryFlag(search?: string | URL | URLSearchParams): boolean {
  let params: URLSearchParams;
  if (search instanceof URLSearchParams) {
    params = search;
  } else if (search instanceof URL) {
    params = search.searchParams;
  } else if (typeof search === 'string') {
    // Callers supply a query or a full URL. A fragment is never a query.
    const hash = search.indexOf('#');
    const clean = hash >= 0 ? search.slice(0, hash) : search;
    const q = clean.indexOf('?');
    params = new URLSearchParams(q >= 0 ? clean.slice(q + 1) : clean);
  } else if (typeof location !== 'undefined' && typeof location.search === 'string') {
    params = new URLSearchParams(location.search);
  } else {
    // A client outside a page has no implicit URL.
    return false;
  }
  return params.get('audio') === '1';
}
