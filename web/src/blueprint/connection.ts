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
}

interface Waiting {
  name: string;
  body: string;
  context: ControlContext;
  answer(envelope: string): void;
}

export interface SessionEvent {
  kind: string;
  [field: string]: unknown;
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

export class SessionConnection {
  private readonly waiting: Waiting[] = [];
  private sending = false;

  constructor(private readonly base: URL, private readonly credentials: PageCredentials,
              private readonly signal: () => AbortSignal, private readonly send: typeof fetch = fetch.bind(globalThis)) {}

  /** The ring publishes the snapshot and its cursor together. A gap invalidates the whole batch.
   * This read can wait without a deadline. It never takes a place in the command queue below. */
  async follow(accept: (events: SessionEvent[], snapshot: boolean) => void | Promise<void>): Promise<string> {
    const signal = this.signal();
    let cursor: number | undefined;
    while (this.credentials.origin === 'ui' && !signal.aborted) {
      const snapshot = cursor === undefined;
      const request = snapshot ? { snapshot: true } : { cursor, follow: true };
      const response = await this.post('events.wait', JSON.stringify(request));
      if (!response.ok) return `http.${response.status}`;
      const envelope = await response.json();
      if (signal.aborted) break;
      if (!envelope.ok) return envelope.error.code;
      const batch = envelope.result;
      if (batch.lost > 0) {
        cursor = undefined;
        continue;
      }
      await accept(batch.events, snapshot);
      cursor = batch.cursor;
    }
    return '';
  }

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
   * A command of the person's control. The answer is the command's envelope as JSON text, or '' when
   * the command did not reach the app. Commands go one at a time, in the order of the person's input,
   * because two requests on separate connections can reach the app in either order: a drag value that
   * came after the release would stay on the run. A drag value that waits behind another command gives
   * way to a newer drag value of the same control, because only the last preview counts, and its own
   * answer is ''.
   */
  submit(name: string, body: string, context: ControlContext): Promise<string> {
    return new Promise((answer) => {
      if (context.parameter_drag) {
        const older = this.waiting.findIndex((w) => w.context.parameter_drag && w.name === name &&
          w.context.source_panel === context.source_panel);
        if (older >= 0) this.waiting.splice(older, 1)[0].answer('');
      }
      this.waiting.push({ name, body, context, answer });
      void this.pump();
    });
  }

  private async pump(): Promise<void> {
    if (this.sending) return;
    this.sending = true;
    try {
      for (let next = this.waiting.shift(); next; next = this.waiting.shift()) {
        if (this.signal().aborted) {
          next.answer('');
          continue;
        }
        next.answer(await this.answer(next));
      }
    } finally {
      this.sending = false;
    }
  }

  private async answer(command: Waiting): Promise<string> {
    try {
      const response = await this.post(command.name, command.body, command.context);
      const text = await response.text();
      return response.ok ? text : refusalEnvelope(response.status, text);
    } catch {
      // No answer: the next read of page.snapshot shows the page offline.
      return '';
    }
  }
}
