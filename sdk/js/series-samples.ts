// Live and recorded series share the same rule for a complete replacement.
import type { SeriesMsg } from './protocol/messages.js';

/** Only the decoder can distinguish a step axis from incidental timeline stamps. */
export interface StepAxis {
  from: bigint;
  steps: BigInt64Array;
}

export type SeriesUpdate = SeriesMsg & { axis?: StepAxis };

export class StepSamples {
  readonly steps: bigint[] = [];
  readonly values: number[] = [];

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
