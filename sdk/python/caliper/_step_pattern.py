"""The pattern in the step times of a training loop: more work at each second step, for example.

The cadence of ``caliper._programs`` compares the steps after a pass with later steps, and a pattern
would count as the cost of a pass. This module finds the period of the pattern by phase dispersion
minimization: R. F. Stellingwerf, "Period Determination Using Phase Dispersion Minimization", The
Astrophysical Journal 224, 953 (1978). The sections and equations below are those of the paper. An
observation is the time of one step, its time coordinate is the step number, and a trial period is a
whole number of steps, thus each phase is one bin.
"""
from __future__ import annotations

import math
import time
from itertools import accumulate

import numpy as np

STEPS_PER_PHASE = 5         # accuracy is lost when a period has more bins than N / 5 (section II f)
PATTERN_PERIOD_MAX = 100    # the longest period in steps: many loops report the loss at each 100th step
SIGNIFICANCE = 0.01         # "rather well determined" (section II e)

_CLOCK_S = time.get_clock_info("perf_counter").resolution


class Pattern:
    """The mean curve of a period: a step takes ``curve[step % period]`` seconds more than the mean step."""

    def __init__(self, curve):
        self.period = len(curve)
        self._sums = list(accumulate([*curve, *curve], initial=0.0))

    def extra_s(self, first: int, last: int) -> float:
        """The seconds that the steps ``first`` to ``last`` take beyond as many mean steps. Whole
        periods add nothing, because the curve has the mean 0."""
        phase = first % self.period
        return self._sums[phase + (last - first + 1) % self.period] - self._sums[phase]


def find(steps, times, passes, present: Pattern | None = None) -> Pattern | None:
    """The most significant pattern in the ``times`` of the numbered ``steps``, or None.

    Two rules are not from the paper, because its observations do not depend on its result, and here
    the passes come at the distance N that the result gives.

    1. A new period has to repeat between two passes, whose steps ``passes`` gives for each step. The
       steps after each pass get their own bins in a second test, as section II c does for the
       observations of each year. Without this rule, a loop of equal steps that the GPU limits gets
       periods of 17 to 58 steps, because the marks after a pass are seen late. The period of the
       ``present`` pattern showed this before, thus only the first test decides if it stays.
    2. When N is near a period, the steps can miss some phases of it for a long time and cannot give
       its curve. The present pattern then stays as it is. Without this rule, N rises to 170 for
       a time in a loop with a slow step at each 32nd step, where the right N is 24.
    """
    n = len(times)
    periods = np.arange(2, min(PATTERN_PERIOD_MAX, n // STEPS_PER_PHASE) + 1)
    if not len(periods):
        return None
    phases = np.asarray(steps)[None, :] % periods[:, None]
    starts = np.cumsum(periods) - periods                               # one row of bins for each period
    bins = (phases + starts[:, None]).ravel()
    size = int(periods.sum())
    count = np.bincount(bins, minlength=size)
    complete = np.minimum.reduceat(count, starts) > 0
    if present is not None and present.period <= periods[-1] and complete[present.period - 2]:
        kept = None                                                     # the tests below decide about it
    else:
        kept = present
    x = np.asarray(times, dtype=np.float64)
    x = x - x.mean()
    if float(x @ x) <= (n - 1) * _CLOCK_S ** 2:
        return kept                                                     # the clock sees equal steps
    mean = np.bincount(bins, np.tile(x, len(periods)), size) / np.maximum(count, 1)
    within = float(x @ x) - np.add.reduceat(count * mean ** 2, starts)
    level = _deviate(within, n - np.add.reduceat(count > 0, starts, dtype=np.int64), float(x @ x), n - 1)
    stretch, length = np.unique(np.asarray(passes), return_inverse=True, return_counts=True)[1:]
    for i in np.argsort(-level):
        if math.erfc(level[i] / math.sqrt(2)) >= SIGNIFICANCE:
            return kept
        period = int(periods[i])
        if complete[i] and ((present is not None and present.period == period) or
                            (period < length.max() and _repeats(phases[i], x, stretch, period))):
            curve = mean[starts[i]:starts[i] + period]
            return Pattern((curve - curve.mean()).tolist())
    return kept


def _repeats(phase, x, stretch, period: int) -> bool:
    """Whether the ``period`` is significant in the steps between two passes alone. A step whose
    phase comes once after its pass says nothing about that, thus neither variance uses it."""
    bins = stretch * period + phase
    used = np.bincount(bins)[bins] > 1
    (within, m), (total, k) = (_squares(b[used], x[used]) for b in (bins, stretch))
    n = int(used.sum())
    level = _deviate(within, n - m, total, n - k)
    return math.erfc(level / math.sqrt(2)) < SIGNIFICANCE


def _squares(bins, x):
    """The sum of the squares of ``x`` about the means of its ``bins``, and the count of the bins."""
    count = np.bincount(bins)
    rest = x - (np.bincount(bins, x) / np.maximum(count, 1))[bins]
    return float(rest @ rest), int(np.count_nonzero(count))


def _deviate(within, freedom, total, free):
    """The statistic of the paper as a normal deviate, whose two-sided tail is the probability P. No
    variance is below what the clock can see, thus equal steps are never a period."""
    pooled = np.maximum(within / freedom, _CLOCK_S ** 2)                # s^2, equation 2
    theta = pooled / max(total / free, _CLOCK_S ** 2)                   # with sigma^2 (equation 1): equation 3
    # The F test of equation 4 with F = 1 / theta, by the approximation 26.6.15 of Abramowitz and
    # Stegun, whose section 26 the paper names.
    a, b, root = 2 / (9 * free), 2 / (9 * freedom), np.cbrt(theta)
    return ((1 - b) - (1 - a) * root) / np.sqrt(b + a * root ** 2)
