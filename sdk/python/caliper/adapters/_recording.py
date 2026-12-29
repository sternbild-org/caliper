"""Collect one checkpoint before the script advances to its next step."""

import caliper

from ._arrow import Recorder


def record_step(recorder: Recorder, tensors, evaluations=()):
    """Submit the host values of the current step after its evaluations complete."""
    recorder.submit(caliper._CTL.n, tensors, evaluations)
