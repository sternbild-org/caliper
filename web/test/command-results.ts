// The command answers that the mock app gives. blueprint-commands.node.ts checks each one
// against the result schema in the command table.

import type { CommandEvent, Commands } from '../../sdk/js/commands.gen.js';

export type Json = Record<string, any>;

/** The receipt and completed job of an instrument scan that finishes before the first snapshot. */
export function instrumentList(titles: Record<string, string>, origin: 'viewer' | 'ui') {
  const instruments: Commands['instrument.list']['value']['instruments'] = Object.keys(titles).sort().map(id => ({
    id, title: titles[id], path: `instruments/${id}`, updated_at: null, origin: 'user', read_only: false, dirty: false,
  }));
  const receipt = { id: 'api-1', ok: true, result: { job: 1 } satisfies Commands['instrument.list']['result'] };
  const event = {
    seq: 1, time: '2026-01-01T00:00:00.000Z', kind: 'job', panel: null, view: null, origin,
    job: receipt.result.job, command: 'instrument.list', label: 'instrument.list', state: 'done',
    progress: 1, message: '', reason: '', end: 'normal', result: { instruments } satisfies Commands['instrument.list']['value'],
  } satisfies CommandEvent;
  const events = { id: 'api-2', ok: true, result: { session: 'fixture-session', cursor: event.seq, lost: 0, more: false, events: [event] } satisfies Commands['events.wait']['result'] };
  return { receipt, events };
}

/** The answer of `page.snapshot` for an instrument that a window shows. */
export function snapshot(instrument: string, blueprint: Json | string, overrides: Json = {}): Json {
  const { frame, ...result } = overrides;
  return { id: 'api-1', ok: true, result: {
    instrument,
    displayed: true,
    blueprint_version: 'b1',
    frame_version: 'f1',
    completed: 0,
    blueprint: { text: typeof blueprint === 'string' ? blueprint : JSON.stringify(blueprint), pieces: [] },
    ...result,
    frame: frame === undefined && 'frame' in overrides ? undefined : {
      catalog_revision: 1, panels: [], states: {}, controls: {}, picks: {}, run: '',
      cursor: { step: 0, first: 0, latest: 0, live: true, playing: false, speed: 1 },
      kept_steps: [], resources: [], kept_values: [], run_state: null, progress: null,
      load: { state: 'ready', shaders: null }, notices: {}, program_entities: {},
      ...frame,
    },
  } satisfies Commands['page.snapshot']['result'] };
}
