// The command answers that the mock app gives. blueprint-commands.node.ts checks each one
// against the result schema in the command table.

export type Json = Record<string, any>;

/** The answer of `instrument.list` for saved instruments, given as titles by ID. */
export function instrumentList(titles: Record<string, string>): Json {
  const instruments = Object.entries(titles).map(([id, title]) => ({
    id, title, path: `instruments/${id}`, updated_at: null, origin: 'user', read_only: false, dirty: false,
  }));
  return { id: 'api-1', ok: true, result: { instruments } };
}

/** The answer of `page.snapshot` for an instrument that is open in the app. */
export function snapshot(instrument: string, blueprint: Json | string, overrides: Json = {}): Json {
  const { frame, ...result } = overrides;
  return { id: 'api-1', ok: true, result: {
    instrument,
    open_in_app: true,
    blueprint_version: 'b1',
    frame_version: 'f1',
    blueprint: { text: typeof blueprint === 'string' ? blueprint : JSON.stringify(blueprint), pieces: [] },
    ...result,
    frame: frame === undefined && 'frame' in overrides ? undefined : {
      catalog_revision: 1, panels: [], states: {}, controls: {}, picks: {}, run: '',
      cursor: { step: 0, first: 0, latest: 0, live: true, playing: false, speed: 1 },
      kept_steps: [], resources: [], kept_values: [], run_state: null, progress: null,
      load: { state: 'ready', shaders: null }, notices: {},
      ...frame,
    },
  } };
}
