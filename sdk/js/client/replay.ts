// A StreamClient that replays a static recording file (.calrec: concatenated
// wire protocol v3 binary frames) with no server and no WebSocket. It drives
// both Canvas 2D <caliper-view> subscriptions and WebAssembly views running
// with feed "frames", and exposes a shared step timeline for time scrubbing.

import { decode, decodeFrame, encode, HEADER_BYTES, MAGIC } from '../protocol/codec.js';
import {
  KIND_IDS, LIMITS, PROTOCOL_MINOR_3_2, STAMP_ABSENT, type DataView as DataViewSpec, type Message,
  type SessionIdentity, type SnapshotMsg, type ViewEntry, type ViewerEvent,
} from '../protocol/messages.js';
import { StepSamples, type SeriesUpdate } from '../series-samples.js';
import { emit, type ConnectionState, type StreamClient, type StreamListener } from './stream.js';

export interface ReplayOptions {
  /** Which step to show first once loaded: 'last' (default), 'first', or a step number. */
  initialStep?: 'first' | 'last' | number;
  /** Preloaded recording bytes (skips fetch when provided). */
  bytes?: Uint8Array | ArrayBuffer;
  /** Called as recording bytes download; total is null when Content-Length is absent. */
  onProgress?: (loaded: number, total: number | null) => void;
}

export interface RecordedSnapshot {
  step: number;
  msg: SnapshotMsg;
}

export interface RecordedSeries {
  /** Absolute index of each sample, in increasing order. An index without a sample is a gap. */
  indices: Float64Array;
  values: Float32Array;
  /** Training step at which the replay shows each sample: its own, or for a sample without one that of the sample before it. */
  steps: Float64Array;
  coordinates?: BigInt64Array;
  stamp_ns: number;
}

export interface ParsedRecording {
  session: SessionIdentity;
  views: ViewEntry[];
  steps: number[];
  snapshots: Map<string, RecordedSnapshot[]>;
  series: Map<string, RecordedSeries>;
}

interface Sub {
  view: string;
  dataView?: DataViewSpec;
  seq: number;
}

interface FramePeer {
  send: (bytes: Uint8Array) => void;
  greeted: boolean;
  sentViews: boolean;
  subs: Map<number, { view: string; dataView?: DataViewSpec }>;
  nextSeq: number;
}

interface FramePeerHandle {
  receive(bytes: Uint8Array): void;
  detach(): void;
}

/** True when src names a live WebSocket stream rather than a static recording file. */
export function isStreamUrl(src: string): boolean {
  return /^wss?:\/\//i.test(src.trim());
}

/** Resolves a possibly relative URL against document.baseURI or location.href. */
export function resolvePageUrl(raw: string, base?: string): string {
  const origin = base ?? (typeof document !== 'undefined' && document.baseURI ? document.baseURI
    : typeof location !== 'undefined' ? location.href : 'http://localhost/');
  return new URL(raw, origin).href;
}

function defaultScriptName(src: string): string {
  try {
    const u = new URL(src, 'http://localhost/');
    const seg = u.pathname.split('/').filter(Boolean).pop();
    return seg || 'recording';
  } catch {
    return src || 'recording';
  }
}

/** The training step of a stamp, or undefined without a stamp or with one that is absent on the step timeline. */
function recordedStep(stamps: BigInt64Array | undefined, at = 0): number | undefined {
  const step = stamps?.[at];
  return step === undefined || step === STAMP_ABSENT ? undefined : Number(step);
}

/** Parses concatenated wire protocol v3 binary frames into an indexed replayable run. */
export function parseRecording(input: Uint8Array | ArrayBuffer, fallbackScript = 'recording'): ParsedRecording {
  const bytes = input instanceof Uint8Array ? input : new Uint8Array(input);
  let session: SessionIdentity | null = null;
  let views: ViewEntry[] = [];
  const snapshots = new Map<string, RecordedSnapshot[]>();
  // The samples of each series by absolute index. A later message replaces the sample at an index, as in a viewer.
  const byStep = new Map<string, StepSamples>();
  const seriesSamples = new Map<string, { samples: Map<number, { value: number; step?: number }>; stamp_ns: number }>();

  // The timeline is every recorded step of any view. At a step where a view has no data,
  // the view holds its latest value at or before that step.
  const stepSet = new Set<number>();

  let pos = 0;
  let frameIndex = 0;
  while (pos < bytes.byteLength) {
    if (bytes.byteLength - pos < HEADER_BYTES) {
      throw new Error(`recording truncated at byte ${pos} (frame ${frameIndex})`);
    }
    const dv = new DataView(bytes.buffer, bytes.byteOffset + pos, HEADER_BYTES);
    const magic = dv.getUint32(0, true);
    if (magic !== MAGIC) {
      throw new Error(`recording has invalid frame magic 0x${magic.toString(16)} at byte ${pos}`);
    }
    const frameLen = dv.getUint32(12, true);
    if (frameLen < HEADER_BYTES || pos + frameLen > bytes.byteLength) {
      throw new Error(`recording frame ${frameIndex} length ${frameLen} exceeds buffer at byte ${pos}`);
    }
    const slice = bytes.subarray(pos, pos + frameLen);
    // Validate framing and decode the protocol message.
    decodeFrame(slice);
    const msg = decode(slice);
    pos += frameLen;
    frameIndex++;

    if (msg.type === 'welcome' && msg.session) {
      session = { ...msg.session };
    } else if (msg.type === 'sessions' && msg.sessions.length > 0 && !session) {
      session = { ...msg.sessions[0] };
    } else if (msg.type === 'views') {
      views = msg.views;
    } else if (msg.type === 'snapshot') {
      const step = recordedStep(msg.stamp) ?? msg.seq;
      let list = snapshots.get(msg.view);
      if (!list) {
        list = [];
        snapshots.set(msg.view, list);
      }
      list.push({ step, msg });
      stepSet.add(step);
    } else if (msg.type === 'series') {
      let recorded = seriesSamples.get(msg.view);
      if (!recorded) {
        recorded = { samples: new Map(), stamp_ns: 0 };
        seriesSamples.set(msg.view, recorded);
      }
      recorded.stamp_ns = Math.max(recorded.stamp_ns, msg.stamp_ns);
      const axis = (msg as SeriesUpdate).axis;
      if (axis) {
        const line = byStep.get(msg.view) ?? new StepSamples();
        if (line.apply(axis, msg.values)) byStep.set(msg.view, line);
        continue;
      }
      for (const [i, value] of msg.values.entries()) {
        const index = msg.indices ? Number(msg.indices[i]) : msg.start + i;
        const step = msg.stamps ? recordedStep(msg.stamps, i * msg.stamps_t!) : recordedStep(msg.stamp);
        recorded.samples.set(index, { value, step });
        if (step !== undefined) stepSet.add(step);
      }
    }
  }

  const series = new Map<string, RecordedSeries>();
  for (const [view, { samples, stamp_ns }] of seriesSamples) {
    const line = byStep.get(view);
    if (line) {
      const steps = Float64Array.from(line.steps, Number);
      for (const step of steps) stepSet.add(step);
      series.set(view, { indices: steps.map((_, i) => i), values: Float32Array.from(line.values),
        steps, coordinates: BigInt64Array.from(line.steps), stamp_ns });
      continue;
    }
    const sorted = [...samples].sort(([a], [b]) => a - b);
    const indices = Float64Array.from(sorted, ([index]) => index);
    let steps = indices;
    if (sorted.some(([, s]) => s.step !== undefined)) {
      let last = -Infinity;
      steps = Float64Array.from(sorted, ([, s]) => (last = s.step ?? last));
    } else {
      // A series without a recorded step has its sample indices as steps.
      for (const index of indices) stepSet.add(index);
    }
    series.set(view, { indices, values: Float32Array.from(sorted, ([, s]) => s.value), steps, stamp_ns });
  }

  // Synthesize missing view entries if a recording omitted VIEWS (defensive).
  if (!views.length) {
    let nextId = 1;
    for (const [name, list] of snapshots) {
      if (list.length) views.push({ id: nextId++, name, kind: list[0].msg.kind, sources: [] });
    }
    for (const name of series.keys()) {
      views.push({ id: nextId++, name, kind: KIND_IDS.series, sources: [] });
    }
  }

  // Sort each view's snapshots by step while preserving frame order on ties.
  for (const list of snapshots.values()) {
    list.sort((a, b) => a.step - b.step);
  }

  // A points view fits its camera once, to the first bounding box it gets (stats[2..7]). A replay
  // knows the whole run, so each points snapshot carries the bounding box of all of them: the
  // fit at the first step then frames every later step, and the axes box stays still.
  for (const list of snapshots.values()) {
    if (!list.length || list[0].msg.kind !== KIND_IDS.points || list.some((s) => s.msg.stats.length < 8)) continue;
    const box = [Infinity, -Infinity, Infinity, -Infinity, Infinity, -Infinity];
    for (const { msg } of list) {
      for (let a = 0; a < 6; a += 2) {
        box[a] = Math.min(box[a], msg.stats[2 + a]);
        box[a + 1] = Math.max(box[a + 1], msg.stats[3 + a]);
      }
    }
    if (!box.every(Number.isFinite)) continue;
    for (const s of list) s.msg = { ...s.msg, stats: [s.msg.stats[0], s.msg.stats[1], ...box, ...s.msg.stats.slice(8)] };
  }

  const steps = [...stepSet].sort((a, b) => a - b);

  const id: SessionIdentity = session ?? {
    id: 'recording',
    script: fallbackScript,
    pid: 0,
    start_unix_ms: 0,
    state: 'ended',
    views: views.length,
  };
  return { session: id, views, steps, snapshots, series };
}

/** Find the last snapshot at or before the cursor, or none if all snapshots follow it. */
function lastAtOrBefore(items: readonly RecordedSnapshot[], target: number): SnapshotMsg | undefined {
  let lo = 0;
  let hi = items.length;
  while (lo < hi) {
    const mid = (lo + hi) >>> 1;
    if (items[mid].step <= target) lo = mid + 1;
    else hi = mid;
  }
  return lo === 0 ? undefined : items[lo - 1].msg;
}

/** Count of prefix samples whose step is <= target, clamped to at least 1 when non-empty. */
function seriesCountAt(steps: Float64Array, target: number): number {
  const n = steps.length;
  if (!n) return 0;
  let count = 0;
  for (let i = 0; i < n; i++) {
    if (steps[i] <= target) count = i + 1;
  }
  return Math.max(1, count);
}

/**
 * What a series view shows at a step: each sample at its absolute index, and NaN in a gap. One message carries at
 * most LIMITS.seriesMaxValues values, more than a viewer holds, thus a longer series sends its newest values.
 */
function seriesAt(s: RecordedSeries, step: number): Pick<SeriesUpdate, 'start' | 'total' | 'stamp_ns' | 'values' | 'axis'> {
  const count = seriesCountAt(s.steps, step);
  const total = s.indices[count - 1] + 1;
  const start = Math.max(0, total - LIMITS.seriesMaxValues);
  if (s.coordinates) {
    return { start, total, stamp_ns: s.stamp_ns, values: s.values.slice(start, total),
      axis: { from: 0n, steps: s.coordinates.slice(start, total) } };
  }
  const values = new Float32Array(total - start).fill(NaN);
  for (let i = count - 1; i >= 0 && s.indices[i] >= start; i--) values[s.indices[i] - start] = s.values[i];
  return { start, total, stamp_ns: s.stamp_ns, values };
}

export class ReplaySource implements StreamClient {
  state: ConnectionState = 'connecting';
  session: SessionIdentity | null = null;
  views: readonly ViewEntry[] = [];
  readonly capabilities: readonly string[] = [];
  readonly controls = null;
  readonly selections = new Map<string, never>();

  private recording: ParsedRecording | null = null;
  private error_: string | null = null;
  private stepIndex_ = 0;
  private seekGen = 1;
  private playing_ = false;
  private playFrame: number | null = null;
  private started = false;
  private closed = false;
  private readonly listeners = new Set<StreamListener>();
  private readonly timelineListeners = new Set<() => void>();
  private readonly subs = new Map<number, Sub>();
  private readonly peers = new Set<FramePeer>();
  private nextSub = 1;
  private nextReq = 1;
  private readonly initialStep: 'first' | 'last' | number;
  private readonly preloaded?: Uint8Array | ArrayBuffer;
  private readonly onProgress?: (loaded: number, total: number | null) => void;
  private resolveReady!: () => void;
  readonly ready: Promise<void>;

  constructor(readonly src: string, opts: ReplayOptions = {}) {
    this.initialStep = opts.initialStep ?? 'last';
    this.preloaded = opts.bytes;
    this.onProgress = opts.onProgress;
    this.ready = new Promise<void>((resolve) => { this.resolveReady = resolve; });
  }

  get steps(): readonly number[] {
    return this.recording?.steps ?? [];
  }

  get stepIndex(): number {
    return this.stepIndex_;
  }

  get currentStep(): number {
    const s = this.steps;
    return s.length ? s[Math.min(this.stepIndex_, s.length - 1)] : 0;
  }

  /** A backward seek can leave a later snapshot in the renderer. */
  beforeFirstSnapshot(view: string): boolean {
    const snaps = this.recording?.snapshots.get(view);
    return !!snaps && !lastAtOrBefore(snaps, this.currentStep);
  }

  /**
   * True when a WebAssembly view asked for `view` and the cursor is before its first snapshot. The view
   * subscribes after its WebGPU device starts, thus it can draw, but no frame is due that makes it ready.
   */
  subscribedBeforeFirstSnapshot(view: string): boolean {
    return this.beforeFirstSnapshot(view)
      && [...this.peers].some((peer) => [...peer.subs.values()].some((sub) => sub.view === view));
  }

  get playing(): boolean {
    return this.playing_;
  }

  get error(): string | null {
    return this.error_;
  }

  connect(): void {
    if (this.started || this.closed) return;
    this.started = true;
    if (this.preloaded) {
      const len = this.preloaded.byteLength;
      this.onProgress?.(len, len);
      this.loadBytes(this.preloaded);
      return;
    }
    void this.fetchAndLoad();
  }

  close(): void {
    if (this.closed) return;
    this.closed = true;
    this.pause();
    this.state = 'ended';
    emit(this.listeners, 'onStatus', 'ended');
    this.notifyTimeline();
  }

  listen(listener: StreamListener): () => void {
    this.listeners.add(listener);
    return () => this.listeners.delete(listener);
  }

  onTimeline(cb: () => void): () => void {
    this.timelineListeners.add(cb);
    return () => this.timelineListeners.delete(cb);
  }

  subscribe(view: string, dataView?: DataViewSpec): number {
    const sub = this.nextSub++;
    this.subs.set(sub, { view, dataView, seq: 0 });
    if (this.state === 'open') {
      queueMicrotask(() => {
        if (!this.closed && this.subs.has(sub)) this.deliverSub(sub, true);
      });
    }
    return sub;
  }

  unsubscribe(sub: number): void {
    this.subs.delete(sub);
  }

  requestDataView(sub: number, dataView: DataViewSpec): number {
    const id = this.nextReq++;
    const s = this.subs.get(sub);
    if (!s) return id;
    s.dataView = dataView;
    const resolved = this.resolvedDataView(s.view, dataView);
    queueMicrotask(() => {
      if (this.closed || !this.subs.has(sub)) return;
      emit(this.listeners, 'onReply', { type: 'view_reply', request_id: id, sub, view: s.view, data_view: resolved });
      this.deliverSub(sub, false);
    });
    return id;
  }

  sendEvent(_event: ViewerEvent, _sub?: number, _seq?: number, _dataView?: DataViewSpec): void {
    /* static recordings are read-only */
  }

  // --- timeline controls ----------------------------------------------------

  seekIndex(index: number): void {
    const s = this.steps;
    if (!s.length) return;
    const clamped = Math.max(0, Math.min(s.length - 1, Math.trunc(index)));
    if (clamped === this.stepIndex_ && this.seekGen > 1) return;
    this.stepIndex_ = clamped;
    this.seekGen++;
    this.deliverAll();
    this.notifyTimeline();
  }

  seekStep(step: number): void {
    const s = this.steps;
    if (!s.length) return;
    let best = 0;
    for (let i = 0; i < s.length; i++) {
      if (s[i] <= step) best = i;
      else break;
    }
    this.seekIndex(best);
  }

  /** Plays forward one recorded step per display frame and stops at the last step. */
  play(): void {
    const s = this.steps;
    if (s.length <= 1 || this.playing_ || this.closed) return;
    if (this.stepIndex_ >= s.length - 1) this.seekIndex(0);
    this.playing_ = true;
    this.notifyTimeline();
    const tick = () => {
      this.playFrame = null;
      if (this.closed || !this.playing_) return;
      this.seekIndex(this.stepIndex_ + 1);
      if (this.stepIndex_ + 1 >= this.steps.length) this.pause();
      else this.playFrame = requestAnimationFrame(tick);
    };
    this.playFrame = requestAnimationFrame(tick);
  }

  pause(): void {
    if (this.playFrame !== null) cancelAnimationFrame(this.playFrame);
    this.playFrame = null;
    if (!this.playing_) return;
    this.playing_ = false;
    this.notifyTimeline();
  }

  togglePlay(): void {
    if (this.playing_) this.pause();
    else this.play();
  }

  /**
   * Pauses and returns to the first step. Every view gets its first-step data
   * again with a new cursor, so series views drop the values they accumulated.
   */
  reset(): void {
    this.pause();
    if (!this.steps.length || this.closed) return;
    this.stepIndex_ = 0;
    this.seekGen++;
    this.deliverAll();
    this.notifyTimeline();
  }

  // --- WASM feed:"frames" bridge --------------------------------------------

  /**
   * Connects a WebAssembly view instance running with feed "frames": incoming
   * wire v3 frames (HELLO, SUBSCRIBE, VIEW_REQUEST, PING) are answered over
   * `send`, and every seek pushes updated SNAPSHOT and SERIES frames.
   */
  attachFramePeer(send: (bytes: Uint8Array) => void): FramePeerHandle {
    const peer: FramePeer = { send, greeted: false, sentViews: false, subs: new Map(), nextSeq: 0 };
    this.peers.add(peer);
    return {
      receive: (bytes: Uint8Array) => this.onPeerFrame(peer, bytes),
      detach: () => { this.peers.delete(peer); },
    };
  }

  private onPeerFrame(peer: FramePeer, bytes: Uint8Array): void {
    if (this.closed || !this.peers.has(peer)) return;
    let msg: Message | { type: 'unknown' };
    try {
      msg = decode(bytes);
    } catch {
      return;
    }
    switch (msg.type) {
      case 'hello':
        peer.greeted = true;
        if (this.recording) this.sendPeerHandshake(peer);
        break;
      case 'subscribe':
        peer.subs.set(msg.sub, { view: msg.view, dataView: msg.data_view });
        this.sendPeerFrame(peer, {
          type: 'view_reply',
          request_id: msg.request_id,
          sub: msg.sub,
          view: msg.view,
          data_view: this.resolvedDataView(msg.view, msg.data_view),
        });
        this.deliverPeerSub(peer, msg.sub, msg.view);
        break;
      case 'unsubscribe':
        peer.subs.delete(msg.sub);
        break;
      case 'view_request': {
        const entry = peer.subs.get(msg.sub);
        if (entry) entry.dataView = msg.data_view;
        this.sendPeerFrame(peer, {
          type: 'view_reply',
          request_id: msg.request_id,
          sub: msg.sub,
          view: msg.view,
          data_view: this.resolvedDataView(msg.view, msg.data_view),
        });
        this.deliverPeerSub(peer, msg.sub, msg.view);
        break;
      }
      case 'ping':
        this.sendPeerFrame(peer, { type: 'pong', nonce: msg.nonce });
        break;
      default:
        break;
    }
  }

  private sendPeerHandshake(peer: FramePeer): void {
    if (!this.recording || peer.sentViews) return;
    peer.sentViews = true;
    const sess: SessionIdentity = {
      id: this.recording.session.id,
      script: this.recording.session.script,
      pid: this.recording.session.pid,
      start_unix_ms: this.recording.session.start_unix_ms,
      // Keep "live" on the internal peer so caliper-views does not draw a "session ended" pill over the plot.
      state: 'live',
      views: this.recording.views.length,
    };
    this.sendPeerFrame(peer, { type: 'welcome', role: 'producer', capabilities: [], session: sess, minor: PROTOCOL_MINOR_3_2 });
    this.sendPeerFrame(peer, { type: 'sessions', sessions: [sess] });
    this.sendPeerFrame(peer, { type: 'views', session: sess.id, views: this.recording.views });
  }

  private sendPeerFrame(peer: FramePeer, msg: Message): void {
    if (this.closed || !this.peers.has(peer)) return;
    peer.send(encode(msg, PROTOCOL_MINOR_3_2));
  }

  private deliverPeerSub(peer: FramePeer, sub: number, view: string): void {
    if (!this.recording) return;
    const step = this.currentStep;
    const snaps = this.recording.snapshots.get(view);
    if (snaps) {
      const base = lastAtOrBefore(snaps, step);
      if (!base) return;
      const out: SnapshotMsg = {
        ...base,
        sub,
        seq: ++peer.nextSeq,
        cursor: this.seekGen,
      };
      this.sendPeerFrame(peer, out);
      return;
    }
    const ser = this.recording.series.get(view);
    if (ser && ser.values.length) {
      this.sendPeerFrame(peer, { type: 'series', sub, view, ...seriesAt(ser, step), cursor: this.seekGen });
    }
  }

  // --- loading and Canvas 2D delivery ---------------------------------------

  private async fetchAndLoad(): Promise<void> {
    try {
      const res = await fetch(this.src, { mode: 'cors', credentials: 'omit' });
      if (!res.ok) throw new Error(`HTTP ${res.status} loading ${this.src}`);
      let bytes: Uint8Array | ArrayBuffer;
      if (this.onProgress && res.body && typeof res.body.getReader === 'function') {
        const rawLen = Number(res.headers.get('content-length'));
        const total = Number.isFinite(rawLen) && rawLen > 0 ? rawLen : null;
        const reader = res.body.getReader();
        const chunks: Uint8Array[] = [];
        let loaded = 0;
        for (;;) {
          const { done, value } = await reader.read();
          if (this.closed) {
            void reader.cancel().catch(() => {});
            return;
          }
          if (done) break;
          if (value && value.byteLength) {
            chunks.push(value);
            loaded += value.byteLength;
            this.onProgress(loaded, total);
          }
        }
        const out = new Uint8Array(loaded);
        let off = 0;
        for (const c of chunks) {
          out.set(c, off);
          off += c.byteLength;
        }
        this.onProgress(loaded, total ?? loaded);
        bytes = out;
      } else {
        const buf = await res.arrayBuffer();
        if (this.closed) return;
        this.onProgress?.(buf.byteLength, buf.byteLength);
        bytes = buf;
      }
      if (this.closed) return;
      this.loadBytes(bytes);
    } catch (e) {
      if (this.closed) return;
      this.error_ = e instanceof Error ? e.message : String(e);
      this.state = 'ended';
      emit(this.listeners, 'onStatus', 'ended');
      emit(this.listeners, 'onError', { type: 'error', code: 'recording_load', message: this.error_, fatal: true });
      this.notifyTimeline();
      this.resolveReady();
    }
  }

  private loadBytes(buf: Uint8Array | ArrayBuffer): void {
    try {
      const rec = parseRecording(buf, defaultScriptName(this.src));
      this.recording = rec;
      this.session = rec.session;
      this.views = rec.views;
      if (rec.steps.length) {
        if (this.initialStep === 'first') this.stepIndex_ = 0;
        else if (typeof this.initialStep === 'number') {
          let best = 0;
          for (let i = 0; i < rec.steps.length; i++) if (rec.steps[i] <= this.initialStep) best = i;
          this.stepIndex_ = best;
        } else {
          this.stepIndex_ = rec.steps.length - 1;
        }
      } else {
        this.stepIndex_ = 0;
      }
      this.state = 'open';
      emit(this.listeners, 'onStatus', 'open');
      emit(this.listeners, 'onSession', this.session);
      emit(this.listeners, 'onViews', this.views);
      for (const sub of this.subs.keys()) this.deliverSub(sub, true);
      for (const peer of this.peers) {
        if (peer.greeted && !peer.sentViews) this.sendPeerHandshake(peer);
      }
      this.notifyTimeline();
      this.resolveReady();
    } catch (e) {
      this.error_ = e instanceof Error ? e.message : String(e);
      this.state = 'ended';
      emit(this.listeners, 'onStatus', 'ended');
      emit(this.listeners, 'onError', { type: 'error', code: 'bad_recording', message: this.error_, fatal: true });
      this.notifyTimeline();
      this.resolveReady();
    }
  }

  private resolvedDataView(view: string, requested?: DataViewSpec): DataViewSpec {
    const entry = this.views.find((v) => v.name === view);
    return { ...(entry?.default ?? {}), ...(requested ?? {}) };
  }

  private deliverSub(sub: number, withReply: boolean): void {
    const s = this.subs.get(sub);
    if (!s || !this.recording) return;
    if (withReply) {
      emit(this.listeners, 'onReply', {
        type: 'view_reply',
        request_id: this.nextReq++,
        sub,
        view: s.view,
        data_view: this.resolvedDataView(s.view, s.dataView),
      });
    }
    const step = this.currentStep;
    const snaps = this.recording.snapshots.get(s.view);
    if (snaps) {
      const base = lastAtOrBefore(snaps, step);
      if (!base) return;
      emit(this.listeners, 'onSnapshot', { ...base, sub, seq: ++s.seq, cursor: this.seekGen });
      return;
    }
    const ser = this.recording.series.get(s.view);
    if (ser && ser.values.length) {
      emit(this.listeners, 'onSeries', { type: 'series', sub, view: s.view, ...seriesAt(ser, step), cursor: this.seekGen });
    }
  }

  private deliverAll(): void {
    for (const sub of this.subs.keys()) this.deliverSub(sub, false);
    for (const peer of this.peers) {
      for (const [sub, info] of peer.subs) this.deliverPeerSub(peer, sub, info.view);
    }
  }

  private notifyTimeline(): void {
    for (const cb of this.timelineListeners) {
      try {
        cb();
      } catch (e) {
        console.error('caliper-replay timeline listener', e);
      }
    }
  }
}
