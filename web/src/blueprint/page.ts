// The instrument page hosts one module instance and reads the app's snapshots.
import { MAX_ACTIONS_PER_FRAME, WebAudioPlayer, isBrowserAudioEnabled,
  type AudioAction, type AudioSourceMeta, type UiAudioInfo } from '../audio/player.js';
import { COMMAND_HANDLER_FAILED, COMMAND_QUEUE_FULL, COMMAND_SHUTDOWN,
  CONTROL_NOT_FOUND, INSTRUMENT_NOT_FOUND, PANEL_NOT_FOUND } from '../../../sdk/js/codes.gen.js';
import type { CommandEvent, Commands } from '../../../sdk/js/commands.gen.js';
import { PRODUCTS } from '../../../sdk/js/names.gen.js';
import { HTTP_API_PREFIX } from '../../../sdk/js/versions.gen.js';
import { hasAdapter, LOADER_FILE } from '../../../sdk/js/wasm.js';
import { SessionConnection, type ControlContext } from './connection.js';

export interface PageCredentials { token: string; assetToken: string; origin: 'viewer' | 'ui'; audio: boolean }

interface PageParts {
  drawing: HTMLElement;
  disconnect: HTMLElement;
  notice: HTMLElement;
  heading: HTMLElement;
  detail: HTMLElement;
  reload: HTMLButtonElement;
  attachment: HTMLElement;
  detach: HTMLButtonElement;
  attachmentState: HTMLElement;
  status: HTMLElement;
  list: HTMLElement;
}

interface PageError { code: string; message: string; where: string }
interface CloseResult { ok: boolean; error?: PageError }

type Connection = 'connecting' | 'connected' | 'offline';
type PageAction =
  | { kind: 'layout-lock'; locked: boolean }
  | { kind: 'close-panel' | 'close-control'; id: string };

interface PageInfo {
  answer: string;
  hasBlueprint: boolean;
  instrument: string;
  title: string;
  displayed: boolean;
  layoutLocked: boolean;
  panelCount: number;
  sourceCount: number;
  progress: unknown;
  audioSources?: Record<string, AudioSourceMeta>;
  audioStep?: number | null;
  audioRun?: string;
  snapshotPending?: boolean;
  workspaceGeneration?: string;
  replacing?: boolean;
  terminalCover?: boolean;
  run?: string;
  /** The CSS pixels of one unit of the draw. */
  unit: number;
}

interface SessionHandle {
  readonly canvas: HTMLCanvasElement;
  readonly ready: Promise<void>;
  readonly stats: Record<string, unknown>;
  snapshotRequest(): string;
  applySnapshot(text: string): boolean;
  pageInfo(): PageInfo | null;
  pageStats(): Record<string, unknown> | null;
  pageAction(action: PageAction): CloseResult;
  setPageConnection(state: Connection): void;
  setPageInputEnabled(enabled: boolean): void;
  pageReply(ticket: number, envelope: string, completed: number): void;
  feedUiAudio(info: UiAudioInfo): boolean;
  destroy(): void;
}

interface Loader {
  mountCaliperViews(container: HTMLElement, options: {
    feed: 'session';
    instrument: string;
    window?: string;
    assetBase: string;
    assetQuery: string;
    audio?: boolean;
    onUiAudio?(panel: string, actionsJson: string): void;
    onStopped(message: string): void;
    onPageDraw(covered: boolean, tabs: boolean): void;
    onPageSelect?(instrument: string): void;
    onPageCommand?(ticket: number, name: string, argsJson: string, contextJson: string): void;
  }): Promise<SessionHandle>;
}

const ENDED_DETAIL = 'This link or session has ended. Open the page again with Open in browser in Caliper App.';
const NOT_OPEN_BANNER = 'The app does not have this instrument open. It shows data when the instrument is open in the app.';
const STOPPED_DETAIL = 'The browser stopped this page\'s drawing after a graphics error. Reload the page to draw it again.';

export class BlueprintPage {
  private attachmentId = '';
  private reads = new AbortController();
  private disposed = false;
  private handle: SessionHandle | null = null;
  private lastStats: Record<string, unknown> = {};
  private info: PageInfo | null = null;
  private status: Connection = 'connecting';
  private state: string | null = null;
  private requests = 0;
  private frame = 0;
  private inFlight: Promise<void> | null = null;
  private audioPlayer: WebAudioPlayer | null = null;
  private audioFrame = 0;
  private clipsWait = false;
  private hasDrawn = false;
  private validAnswer = false;
  private publishInfo = false;
  private readonly connection: SessionConnection;
  /** The name of this window in page.snapshot. The app shows an instrument while a window of the person asks for it. */
  private readonly windowName = crypto.randomUUID();
  /** Ends the request that waits when this window selects another instrument. */
  private selection = new AbortController();

  /** `instrument` is the one of the address. A window of the person selects another one with its tabs. */
  constructor(private readonly parts: PageParts, private readonly base: URL, private readonly credentials: PageCredentials,
              private instrument: string) {
    this.connection = new SessionConnection(base, credentials, () => this.reads.signal);
    parts.detach.addEventListener('click', () => { void this.detach(); });
    parts.reload.addEventListener('click', () => { void this.reloadView(); });
  }

  /** The person's own window, which has the tabs of the project. A viewer link shows one instrument and only reads. */
  private get person(): boolean {
    return this.credentials.origin === 'ui';
  }

  start(): void {
    const signal = this.reads.signal;
    if (signal.aborted) return;
    if (this.person) void this.followAttachment(signal);
    if (!this.instrument && !this.person) {
      void this.listInstruments();
      return;
    }
    this.showNotice(`Connecting to ${PRODUCTS.app.title}`);
    const read = () => {
      this.frame = 0;
      void this.refresh().then(() => {
        if (!signal.aborted) this.frame = requestAnimationFrame(read);
      });
    };
    read();
  }

  stop(): void {
    this.reads.abort();
    this.parts.attachment.hidden = true;
    if (this.frame) cancelAnimationFrame(this.frame);
    this.frame = 0;
    this.disposeAudio();
  }

  dispose(): void {
    this.disposed = true;
    this.stop();
    this.releaseMount();
  }

  get stats(): Record<string, unknown> {
    return this.handle?.stats ?? this.lastStats;
  }

  debugState() {
    const info = this.handle?.pageInfo() ?? this.info;
    const notOpen = info?.hasBlueprint === true && !info.displayed;
    const lastPage = this.lastStats.page;
    const page = this.handle?.pageStats() ?? (typeof lastPage === 'string' ? JSON.parse(lastPage) as Record<string, unknown> : {});
    return {
      ...info,
      instrument: info?.instrument || this.instrument,
      title: info?.title ?? '',
      status: this.status,
      state: this.state,
      banner: notOpen && !this.state ? NOT_OPEN_BANNER : '',
      notOpen,
      requests: this.requests,
      disconnected: !this.parts.disconnect.hidden,
      page,
      audio: this.audioPlayer?.uiAudioInfo() ?? null,
    };
  }

  setLayoutLocked(locked: boolean): void {
    if (!this.parts.drawing.inert) this.handle?.pageAction({ kind: 'layout-lock', locked });
  }

  closePanel(id: string): CloseResult {
    return (!this.parts.drawing.inert && this.handle?.pageAction({ kind: 'close-panel', id })) || {
      ok: false, error: { code: PANEL_NOT_FOUND, message: `The blueprint has no panel ${id}.`, where: 'args.id' },
    };
  }

  closeControl(id: string): CloseResult {
    return (!this.parts.drawing.inert && this.handle?.pageAction({ kind: 'close-control', id })) || {
      ok: false, error: { code: CONTROL_NOT_FOUND, message: `The blueprint has no control ${id}.`, where: 'args.id' },
    };
  }

  /** A read in flight supplies the next version. An extra refresh shares that read. */
  refresh(): Promise<void> {
    if (this.reads.signal.aborted || !(this.instrument || this.person)) return Promise.resolve();
    this.inFlight ??= this.readSnapshot().finally(() => { this.inFlight = null; });
    return this.inFlight;
  }

  /** `args` is the JSON text of the arguments when the instrument build wrote it. */
  private command(name: 'page.snapshot', args: string, signal: AbortSignal): Promise<Response>;
  private command<N extends keyof Commands>(name: N, args: Commands[N]['args']): Promise<Response>;
  private command<N extends keyof Commands>(name: N, args: Commands[N]['args'] | string, signal?: AbortSignal): Promise<Response> {
    const body = typeof args === 'string' ? args : JSON.stringify(args);
    return this.connection.post(name, body, {}, signal);
  }

  /**
   * The module shows another instrument in this window: the person pressed its tab, or the window had none. The address
   * keeps it for a copy of the page, and the request that waits belongs to the instrument before.
   */
  private select(instrument: string): void {
    this.instrument = instrument;
    const url = new URL(location.href);
    url.searchParams.set('instrument', instrument);
    history.replaceState(history.state, '', url);
    this.selection.abort();
    this.selection = new AbortController();
  }

  /**
   * A command of the person's control in this window: the app's session runs it as it runs the same
   * control's command in the app's window, and the control shows the answer (a refusal and its reason).
   * Its effect comes back with the next page.snapshot.
   */
  private sendControlCommand(ticket: number, name: string, argsJson: string, contextJson: string): void {
    const handle = this.handle;
    let context: ControlContext = {};
    try {
      context = JSON.parse(contextJson) as ControlContext;
    } catch {
      context = {};
    }
    void this.connection.submit(name, argsJson, context).then(({ envelope, completed }) => {
      // A ticket belongs to the module that gave it.
      if (this.handle === handle) handle?.pageReply(ticket, envelope, completed);
    });
  }

  private async followAttachment(signal: AbortSignal): Promise<void> {
    let cursor: number | undefined;
    try {
      while (!signal.aborted) {
        const read = cursor === undefined ? { snapshot: true } : { cursor, follow: true };
        const response = await this.command('events.wait', { kinds: ['app'], ...read });
        if (!response.ok || signal.aborted) break;
        const page = await response.json();
        if (signal.aborted || !page.ok) break;
        cursor = page.result.lost ? undefined : page.result.cursor;
        for (const event of page.result.events) {
          if (event.kind !== 'app') continue;
          this.attachmentId = event.attached ? event.attachment : '';
          this.parts.attachment.hidden = !this.attachmentId;
          this.parts.attachmentState.textContent = this.attachmentId;
        }
      }
    } catch {
      // The page reports a lost connection. Discard the stale control.
    }
    if (!signal.aborted) this.parts.attachment.hidden = true;
  }

  private async detach(): Promise<void> {
    const { signal } = this.reads;
    const attachment = this.attachmentId;
    if (signal.aborted || !attachment || !this.person) return;
    this.parts.detach.disabled = true;
    try {
      const response = await this.command('app.detach', { attachment });
      const reply = await response.json();
      if (signal.aborted || this.attachmentId !== attachment) return;
      if (reply.ok) this.parts.attachment.hidden = true;
      else this.parts.attachmentState.textContent = reply.error.message;
    } catch {
      if (!signal.aborted) this.parts.attachmentState.textContent = 'No reply from Caliper App.';
    } finally {
      this.parts.detach.disabled = false;
    }
  }

  private async listInstruments(): Promise<void> {
    const { list } = this.parts;
    this.showNotice('Instruments');
    type Listing = Commands['instrument.list']['value'];
    let listing: Listing;
    try {
      const response = await this.command('instrument.list', {});
      if (this.reads.signal.aborted) return;
      if (!response.ok) {
        this.showCommandError(`http.${response.status}`);
        return;
      }
      const receipt = await response.json();
      if (!receipt.ok) {
        this.showCommandError(receipt.error?.code ?? 'error');
        return;
      }
      // A fast scan can finish before the browser receives the ID.
      const job = (receipt.result as Commands['instrument.list']['result']).job;
      let query: Commands['events.wait']['args'] = { job, snapshot: true };
      for (;;) {
        const read = await this.command('events.wait', query);
        if (this.reads.signal.aborted) return;
        if (!read.ok) {
          this.showCommandError(`http.${read.status}`);
          return;
        }
        const page = await read.json();
        if (!page.ok) {
          this.showCommandError(page.error?.code ?? 'error');
          return;
        }
        const wait = page.result as Commands['events.wait']['result'];
        if (wait.lost) {
          query = { job, snapshot: true };
          continue;
        }
        const events: CommandEvent[] = wait.events;
        // The owner of the job states its end one time. Only the owner's connection receives the result or error.
        const end = events.find(e => e.end);
        if (end?.end === 'normal' && end.result) {
          listing = end.result as unknown as Listing;
          break;
        }
        // A job that is not in the tray sends no more events.
        if (end || events.at(-1)?.state === 'removed' || !events.length) {
          this.showCommandError(end?.code ?? 'error');
          return;
        }
        query = { job, cursor: wait.cursor, follow: true };
      }
    } catch {
      if (!this.reads.signal.aborted) this.showOffline();
      return;
    }
    if (this.reads.signal.aborted) return;
    this.setStatus('connected');
    for (const instrument of listing.instruments) {
      const item = document.createElement('li');
      const link = document.createElement('a');
      const url = new URL(location.href);
      url.searchParams.set('instrument', instrument.id);
      link.href = url.href;
      link.textContent = instrument.title;
      const id = document.createElement('span');
      id.textContent = instrument.id;
      item.append(link, id);
      list.append(item);
    }
    list.hidden = false;
  }

  private async readSnapshot(): Promise<void> {
    // Validate access before the loader fetches assets.
    const signal = AbortSignal.any([this.reads.signal, this.selection.signal]);
    const request: Commands['page.snapshot']['args'] = {
      ...(this.instrument ? { instrument: this.instrument } : {}),
      ...(this.person ? { window: this.windowName } : {}),
    };
    const body = this.handle?.snapshotRequest() ?? JSON.stringify(request);
    let response: Response;
    try {
      this.requests++;
      response = await this.command('page.snapshot', body, signal);
    } catch {
      if (!signal.aborted) this.showOffline();
      return;
    }
    if (signal.aborted) return;
    if (!response.ok) {
      void response.body?.cancel().catch(() => {});
      if (this.hasDrawn && [404, 408, 409, 503, 504].includes(response.status)) this.showOffline();
      else this.showCommandError(`http.${response.status}`);
      return;
    }
    if (!this.handle && !(await hasAdapter())) {
      void response.body?.cancel().catch(() => {});
      if (!this.reads.signal.aborted) this.showWebGpuUnavailable();
      return;
    }
    let text: string;
    try {
      text = await response.text();
    } catch {
      if (!signal.aborted) this.showOffline();
      return;
    }
    if (signal.aborted) return;
    let handle = this.handle;
    if (!handle) {
      handle = await this.mount();
      if (this.reads.signal.aborted || !handle) return;
    }
    // The page can have moved its cursor since the request. The reply is still the newest complete data, with its own
    // step, and the next request asks for the new position.
    const took = handle.applySnapshot(text);
    const info = handle.pageInfo();
    if (!took || !info?.hasBlueprint) {
      const answer = info?.answer ?? '';
      if (answer === 'pending') {
        // The first of these answers ends a gesture that is held.
        if (this.validAnswer) this.enableInput(false);
        this.validAnswer = false;
        this.showDrawing();
      } else if (answer === 'empty') {
        this.setStatus('connected');
        this.disposeAudio();
        this.showNotice('No instruments', `${PRODUCTS.app.title} has no instruments to show.`);
      } else if (this.hasDrawn && [COMMAND_QUEUE_FULL, COMMAND_SHUTDOWN, COMMAND_HANDLER_FAILED, 'invalid'].includes(answer)) {
        this.showOffline();
      } else {
        this.showCommandError(answer === 'ok' ? '' : answer);
      }
      return;
    }
    this.validAnswer = true;
    this.publishInfo = true;
    const previous = this.info;
    if (info.replacing || !previous || previous.instrument !== info.instrument || previous.displayed !== info.displayed ||
        previous.workspaceGeneration !== info.workspaceGeneration || previous.run !== info.run)
      this.enableInput(false);
    this.showDrawing();
  }

  private showDrawing(): void {
    this.state = this.parts.disconnect.hidden ? null : 'Disconnected from Caliper server';
    this.parts.notice.hidden = true;
    this.parts.status.hidden = true;
    this.parts.drawing.classList.remove('quiet');
  }

  private enableInput(enabled: boolean): void {
    if (this.parts.drawing.inert === !enabled) return;
    this.handle?.setPageInputEnabled(enabled);
    this.parts.drawing.inert = !enabled;
  }

  private didDraw(covered: boolean, tabs: boolean): void {
    if (!this.handle || this.reads.signal.aborted || this.parts.drawing.classList.contains('quiet')) return;
    if (this.validAnswer) {
      const info = this.publishInfo || (covered && this.status === 'offline') ? this.handle.pageInfo() : null;
      if (!covered || info?.terminalCover) {
        this.setStatus('connected');
        this.parts.disconnect.hidden = true;
        this.state = null;
      }
      if (!covered) this.hasDrawn = true;
      if (info && !info.replacing) {
        this.publishInfo = false;
        const previous = this.info;
        this.info = info;
        this.syncAudio(info, previous);
        const title = `${info.title || this.instrument} · ${PRODUCTS.web.title}`;
        if (document.title !== title) document.title = title;
      }
    }
    // The person can press another tab while an instrument loads, as in the app window. The cover is a window of the module
    // above the panels, thus no input reaches them.
    this.enableInput(this.validAnswer && !covered || tabs && this.status !== 'offline');
  }

  private async mount(): Promise<SessionHandle | null> {
    const assetBase = new URL(`/${HTTP_API_PREFIX}/blueprint/`, this.base).href;
    const assetQuery = `?token=${encodeURIComponent(this.credentials.assetToken)}`;
    try {
      const loader = await import(/* @vite-ignore */ assetBase + LOADER_FILE + assetQuery) as Loader;
      if (this.reads.signal.aborted) return null;
      const handle = await loader.mountCaliperViews(this.parts.drawing, {
        feed: 'session', instrument: this.instrument, assetBase, assetQuery,
        ...(this.audioEnabled ? {
          audio: true,
          onUiAudio: (_panel: string, actionsJson: string) => this.applyAudioActions(actionsJson),
        } : {}),
        onStopped: (message) => this.showStopped(message),
        onPageDraw: (covered, tabs) => this.didDraw(covered, tabs),
        // The person's own window sends the commands of its controls. A viewer's page only reads.
        ...(this.person ? {
          window: this.windowName,
          onPageSelect: (instrument: string) => this.select(instrument),
          onPageCommand: (ticket: number, name: string, argsJson: string, contextJson: string) =>
            this.sendControlCommand(ticket, name, argsJson, contextJson),
        } : {}),
      });
      if (this.reads.signal.aborted) {
        handle.destroy();
        return null;
      }
      this.handle = handle;
      handle.canvas.id = 'canvas';
      await handle.ready;
      if (this.reads.signal.aborted) return null;
      handle.setPageConnection(this.status);
      handle.setPageInputEnabled(false);
      const drawn = handle.pageInfo();
      if (drawn) document.documentElement.style.setProperty('--caliper-unit', String(drawn.unit));
      return handle;
    } catch (error) {
      if (this.reads.signal.aborted) return null;
      if (error instanceof Error && error.name === 'CaliperViewsUnavailable') {
        this.showWebGpuUnavailable();
      } else {
        this.stop();
        this.releaseMount(true);
        this.showNotice('No blueprint', 'The instrument renderer did not start.');
      }
      return null;
    }
  }

  private get audioEnabled(): boolean {
    return isBrowserAudioEnabled(this.base.searchParams, this.credentials.audio);
  }

  private syncAudio(info: PageInfo, previous: PageInfo | null): void {
    if (!this.audioEnabled) return;
    if (previous && (info.instrument !== previous.instrument || info.audioRun !== previous.audioRun ||
        info.workspaceGeneration !== previous.workspaceGeneration)) {
      this.disposeAudio();
    }
    if (!this.audioPlayer) {
      this.audioPlayer = new WebAudioPlayer({
        base: this.base,
        token: () => this.credentials.token,
        apiPrefix: HTTP_API_PREFIX,
        sessionAudio: this.credentials.audio,
        search: this.base.searchParams,
        onChange: () => this.feedAudio(),
      });
      this.feedAudio();
    }
    this.followAudio(this.audioPlayer, info);
  }

  private followAudio(player: WebAudioPlayer, info: PageInfo): void {
    if (info.audioStep !== undefined) player.setStep(info.audioStep);
    // Until the snapshot for the cursor of the page arrives, the shown one can have the clip of another step.
    this.clipsWait = Boolean(info.snapshotPending) && player.playing();
    if (!this.clipsWait) void player.syncSources(info.audioSources);
  }

  private applyAudioActions(actionsJson: string): void {
    const player = this.audioPlayer;
    if (!player) return;
    let parsed: unknown;
    try {
      parsed = JSON.parse(actionsJson);
    } catch {
      return;
    }
    if (!Array.isArray(parsed)) return;
    const actions: AudioAction[] = [];
    for (const item of parsed.slice(0, MAX_ACTIONS_PER_FRAME)) {
      if (!item || typeof item !== 'object') continue;
      const { kind, source, seconds } = item as { kind?: unknown; source?: unknown; seconds?: unknown };
      if (kind !== 'play' && kind !== 'pause' && kind !== 'seek') continue;
      actions.push({
        kind,
        ...(typeof source === 'string' && source.length > 0 ? { source } : {}),
        ...(typeof seconds === 'number' && Number.isFinite(seconds) ? { seconds } : {}),
      });
    }
    player.applyActions(actions);
    this.feedAudio();
  }

  private feedAudio(): void {
    const player = this.audioPlayer;
    if (!player || !this.handle) return;
    this.handle.feedUiAudio(player.uiAudioInfo());
    if (player.playing()) {
      this.audioFrame ||= requestAnimationFrame(() => {
        this.audioFrame = 0;
        // The local cursor can move before the next snapshot arrives.
        const info = this.handle?.pageInfo();
        if (info && this.clipsWait) this.followAudio(player, info);
        else if (info?.audioStep !== undefined) player.setStep(info.audioStep);
        this.feedAudio();
      });
    } else if (this.audioFrame) {
      cancelAnimationFrame(this.audioFrame);
      this.audioFrame = 0;
    }
  }

  private disposeAudio(): void {
    if (this.audioFrame) cancelAnimationFrame(this.audioFrame);
    this.audioFrame = 0;
    const player = this.audioPlayer;
    this.audioPlayer = null;
    void player?.dispose();
  }

  private releaseMount(keepStats = false): void {
    const handle = this.handle;
    this.handle = null;
    this.info = null;
    this.hasDrawn = this.validAnswer = false;
    if (keepStats && handle) this.lastStats = handle.stats;
    handle?.destroy();
  }

  private showCommandError(code: string): void {
    this.setStatus('connected');
    this.disposeAudio();
    if (code === 'http.401' || code === 'http.403') {
      this.stop();
      this.releaseMount();
      this.showNotice('Access refused', ENDED_DETAIL);
    } else if (code === INSTRUMENT_NOT_FOUND) {
      this.showNotice('Missing instrument', this.instrument);
    } else if (code === 'http.404') {
      this.showNotice('No command layer', code);
    } else {
      this.showNotice('No blueprint', code);
    }
  }

  private showWebGpuUnavailable(): void {
    this.stop();
    this.releaseMount();
    this.showNotice('WebGPU unavailable', 'Caliper Web requires a browser with WebGPU, such as Chrome or Edge.');
  }

  private showStopped(message: string): void {
    this.stop();
    this.showNotice('View Stopped', STOPPED_DETAIL, true);
    this.releaseMount(true);
    this.lastStats = { ...this.lastStats, error: message };
  }

  private async reloadView(): Promise<void> {
    const button = this.parts.reload;
    if (this.state !== 'View Stopped' || button.disabled || this.disposed) return;
    if (this.credentials.origin === 'viewer') {
      location.reload();
      return;
    }
    // The launch code was already exchanged. Remount with this document's credentials.
    button.disabled = true;
    await this.inFlight?.catch(() => undefined);
    if (this.disposed) return;
    this.reads = new AbortController();
    this.lastStats = {};
    this.setStatus('connecting');
    this.start();
    button.disabled = false;
  }

  private showOffline(): void {
    this.setStatus('offline');
    this.validAnswer = false;
    if (this.hasDrawn && !this.parts.drawing.classList.contains('quiet')) {
      this.enableInput(false);
      this.parts.disconnect.hidden = false;
      this.showDrawing();
    } else {
      this.showNotice('Offline', this.instrument);
    }
  }

  private showNotice(label: string, detail = '', reload = false): void {
    this.state = label;
    const parts = this.parts;
    this.validAnswer = false;
    this.enableInput(false);
    parts.disconnect.hidden = true;
    parts.drawing.classList.add('quiet');
    parts.heading.textContent = label;
    parts.detail.textContent = detail;
    parts.detail.hidden = !detail;
    parts.reload.hidden = !reload;
    parts.status.hidden = this.reads.signal.aborted;
    parts.notice.hidden = false;
  }

  private setStatus(status: Connection): void {
    if (this.status === status) return;
    this.status = status;
    this.parts.status.textContent = status;
    this.parts.status.dataset.state = status;
    this.handle?.setPageConnection(status);
  }
}
