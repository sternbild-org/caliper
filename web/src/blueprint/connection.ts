// The page's one connection to the app's session (Caliper API, src/app/api/api_server.h): every
// command of the page goes through it, and the person's own commands go in the order of the person's
// input. The page holds IDs and versions, never the session's state: a command's effect comes back in
// the next page.snapshot, as the app window reads it from its own session.

import { HTTP_API_PREFIX } from '../../../sdk/js/versions.gen.js';
import type { PageCredentials } from './page.js';

/** The interface context of a control that the person changed (CommandInvocation in src/core/commands/command.h). */
export interface ControlContext {
  source_panel?: string;
  parameter_drag?: boolean;
  control_attachment?: string;
  /** The instrument of the control. An ID of a panel, a control or a state is unique only inside one instrument. */
  instrument?: string;
}

interface Waiting {
  /** The value that the command sets (valueKey()). */
  key: string | null;
  name: string;
  body: string;
  context: ControlContext;
  /** The arguments of a pen input with points, which later points can join. They replace the body. */
  ink: InkInput | null;
  answers: ((answer: CommandAnswer) => void)[];
}

/** The arguments of stroke.input with the action ink. */
interface InkInput {
  window: string;
  gesture: number;
  action: string;
  erase: boolean;
  radius: number;
  points: [number, number][];
}

function inkInput(name: string, body: string): InkInput | null {
  if (name !== 'stroke.input') return null;
  const args = JSON.parse(body) as InkInput;
  return args.action === 'ink' ? args : null;
}

function sameGesture(a: InkInput, b: InkInput): boolean {
  return a.window === b.window && a.gesture === b.gesture && a.erase === b.erase && a.radius === b.radius;
}

/** The answer of one command of the person. */
export interface CommandAnswer {
  /** The command's envelope as JSON text, or '' when the command did not reach the app. */
  envelope: string;
  /** The place of the command in the order of the completed commands, or 0. A page includes it when its `completed` is not smaller. */
  completed: number;
}

const NO_ANSWER: CommandAnswer = { envelope: '', completed: 0 };

/**
 * The value that a command sets, or null for a command that does more than set a value. A cursor.set with other
 * arguments sets another part of the cursor.
 */
function valueKey(name: string, body: string, context: ControlContext): string | null {
  const { instrument, source_panel: panel } = context;
  if (context.parameter_drag) return JSON.stringify([name, instrument, panel]);
  if (name !== 'cursor.set' && name !== 'state.set') return null;
  const args = JSON.parse(body) as Record<string, unknown>;
  return JSON.stringify([name, instrument, panel, name === 'state.set' ? args.id : Object.keys(args).sort()]);
}

/** The answer of a request that the server refused before the command layer, in the form of a command's envelope. */
export function refusalEnvelope(status: number, body: string): string {
  let message = '';
  try {
    const parsed = JSON.parse(body) as { error?: unknown };
    if (typeof parsed.error === 'string') message = parsed.error;
  } catch {
    message = '';
  }
  // The page names a refusal of the HTTP interface by its status, as it does for page.snapshot.
  return JSON.stringify({ id: '', ok: false, error: { code: `http.${status}`, message, where: '' } });
}

function reply(command: Waiting, answer: CommandAnswer): void {
  for (const give of command.answers) give(answer);
}

export class SessionConnection {
  private readonly waiting: Waiting[] = [];
  private sending = false;

  constructor(private readonly base: URL, private readonly credentials: PageCredentials,
              private readonly signal: () => AbortSignal, private readonly send: typeof fetch = fetch.bind(globalThis)) {}

  /** One command, as the page reads with it. The caller reads the response. */
  post(name: string, body: string, context: ControlContext = {}): Promise<Response> {
    const headers: Record<string, string> = {
      'Authorization': `Bearer ${this.credentials.token}`,
      'Content-Type': 'application/json',
      'X-Caliper-Origin': this.credentials.origin,
    };
    // The server takes these from the person's own window only (api_server.h, THE COMMAND LAYER).
    if (context.source_panel) headers['X-Caliper-Source-Panel'] = encodeURIComponent(context.source_panel);
    if (context.parameter_drag) headers['X-Caliper-Parameter-Drag'] = '1';
    if (context.control_attachment !== undefined)
      headers['X-Caliper-Control-Attachment'] = encodeURIComponent(context.control_attachment);
    return this.send(new URL(`/${HTTP_API_PREFIX}/commands/${name}`, this.base), {
      method: 'POST', headers, body, cache: 'no-store', signal: this.signal(),
    });
  }

  /**
   * A command of the person's control. Commands go one at a time, in the order of the person's input,
   * because two requests on separate connections can reach the app in either order: a drag value that
   * came after the release would stay on the run. A waiting value gives way to a newer one of the same
   * parameter drag, cursor or state, because only the last value counts, and it gets no answer. It stays
   * when a command that sets no such value came after it, because that command can read it. Each point of a
   * pen gesture counts, thus new points join the last waiting command of the same gesture, and both get its answer.
   */
  submit(name: string, body: string, context: ControlContext): Promise<CommandAnswer> {
    return new Promise((answer) => {
      const key = valueKey(name, body, context);
      const older = key === null ? -1 : this.waiting.findLastIndex((w) => w.key === key || w.key === null);
      if (this.waiting[older]?.key === key) reply(this.waiting.splice(older, 1)[0], NO_ANSWER);
      const ink = inkInput(name, body);
      const last = this.waiting.at(-1);
      if (ink && last?.ink && sameGesture(last.ink, ink)) {
        last.ink.points.push(...ink.points);
        last.answers.push(answer);
        return;
      }
      this.waiting.push({ key, name, body, context, ink, answers: [answer] });
      void this.pump();
    });
  }

  private async pump(): Promise<void> {
    if (this.sending) return;
    this.sending = true;
    try {
      for (let next = this.waiting.shift(); next; next = this.waiting.shift()) {
        if (this.signal().aborted) {
          reply(next, NO_ANSWER);
          continue;
        }
        reply(next, await this.answer(next));
      }
    } finally {
      this.sending = false;
    }
  }

  private async answer(command: Waiting): Promise<CommandAnswer> {
    try {
      const body = command.ink ? JSON.stringify(command.ink) : command.body;
      const response = await this.post(command.name, body, command.context);
      const text = await response.text();
      return {
        envelope: response.ok ? text : refusalEnvelope(response.status, text),
        completed: Number(response.headers.get('X-Caliper-Completed') ?? 0),
      };
    } catch {
      // No answer: the next read of page.snapshot shows the page offline.
      return NO_ANSWER;
    }
  }
}
