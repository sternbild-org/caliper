// Live and recorded series share the same rule for a complete replacement.
import { LIMITS, type SeriesMsg } from './protocol/messages.js';

type StepAxis = NonNullable<SeriesMsg['axis']>;

export class StepSamples {
  readonly steps: bigint[] = [];
  readonly values: number[] = [];
  private pending?: { sub: number; total: number; next: number; from: bigint; line: StepSamples };

  /** A rewind becomes visible only after the last contiguous part arrives. */
  receive(msg: SeriesMsg, capacity: number = LIMITS.seriesRetainMin): boolean {
    const { axis, start, total, sub, values } = msg;
    const part = this.pending;
    this.pending = undefined;
    const next = start + values.length;
    if (!axis || next > total) return false;
    if (part && (sub !== part.sub || total !== part.total || start !== part.next ||
        axis.from !== part.from || axis.steps[0] <= part.line.steps[part.line.steps.length - 1])) return false;
    if (!part && next === total) return this.apply(axis, values, capacity);
    const line = part?.line ?? new StepSamples();
    if (!line.apply({ from: axis.steps[0], steps: axis.steps }, values, capacity)) return false;
    if (next < total) {
      this.pending = { sub, next, total, from: axis.from, line };
      return false;
    }
    return this.apply({ from: axis.from, steps: BigInt64Array.from(line.steps) },
      Float32Array.from(line.values), capacity);
  }

  /** Validate the whole suffix before changing either array. */
  apply(axis: StepAxis, values: Float32Array, capacity = Infinity): boolean {
    const { from, steps } = axis;
    if (!steps.length || steps.length !== values.length || from < 0n || steps[0] < from) return false;
    for (let i = 1; i < steps.length; i++) if (steps[i] <= steps[i - 1]) return false;
    let keep = this.steps.length;
    while (keep && this.steps[keep - 1] >= from) keep--;
    this.steps.length = this.values.length = keep;
    for (let i = 0; i < steps.length; i++) {
      this.steps.push(steps[i]);
      this.values.push(values[i]);
    }
    const cut = this.steps.length - capacity;
    if (cut > 0) {
      this.steps.splice(0, cut);
      this.values.splice(0, cut);
    }
    return true;
  }
}
