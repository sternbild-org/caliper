// Both clients use the same lists and expected session choices.
import { KIND_IDS, PROTOCOL_MINOR_3_2, type Message } from '../../../sdk/js/protocol/messages.js';

export const HUB_WELCOME: Message = { type: 'welcome', role: 'hub', capabilities: [], minor: PROTOCOL_MINOR_3_2, session: null };
export const POINT_VIEW = { id: 1, name: 'cloud', kind: KIND_IDS.points, sources: [] };

type Entry = Extract<Message, { type: 'sessions' }>['sessions'][number];

const session = (id: string, start_unix_ms: number, state: Entry['state'] = 'live'): Entry =>
  ({ id, script: `${id}.py`, pid: 1, start_unix_ms, state, views: 1 });

/** A null attach means that the client leaves the choice to the server. */
export const SESSION_LISTS: { name: string; requested?: string; sessions: Entry[]; attach: string | null }[] = [
  { name: 'no session', sessions: [], attach: null },
  { name: 'one live run', sessions: [session('old', 1000, 'ended'), session('new', 2000)], attach: null },
  { name: 'two live runs', sessions: [session('new', 2000), session('old', 1000)], attach: 'new' },
  { name: 'a newer session that ended', sessions: [session('a', 1000), session('b', 2000), session('c', 3000, 'ended')], attach: 'b' },
  { name: 'two live runs with the same start time', sessions: [session('a', 1000), session('b', 1000)], attach: 'a' },
  { name: 'a requested live run', requested: 'old', sessions: [session('old', 1000), session('new', 2000)], attach: 'old' },
  { name: 'a requested session that ended', requested: 'old', sessions: [session('old', 1000, 'ended'), session('new', 2000)], attach: 'old' },
  { name: 'an absent requested session', requested: 'other', sessions: [session('old', 1000), session('new', 2000)], attach: 'new' },
];

/** The chosen session stays on the list, then only the new session remains. */
export function afterAttach(id: string, sessions: Entry[]): Message[] {
  const other = session('later', 4000);
  return [
    { type: 'views', session: id, views: [] },
    { type: 'sessions', sessions: [...sessions, other] },
    { type: 'sessions', sessions: [other] },
  ];
}
