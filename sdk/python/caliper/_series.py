"""Axis selection and host coordinates for local series samples."""
from __future__ import annotations

from collections import deque
from threading import Lock

# A viewer can leave and return during the same run. Keep the axis across view removal.
_axes: dict[str, bool] = {}
_lock = Lock()


def check_axis(name: str, value, step: int | None) -> None:
    if step is not None:
        # SERIES steps sections hold signed 64-bit integers. Never read a step from a device.
        if type(step) is not int or not 0 <= step < 1 << 63:
            raise ValueError(f"series {name!r} needs a nonnegative signed 64-bit integer step")
        if not isinstance(value, (int, float)) or isinstance(value, bool):
            import torch  # A plain number needs no tensor library.
            if not isinstance(value, torch.Tensor) or value.numel() != 1:
                raise ValueError(f"series {name!r} with a step needs one number or one tensor value")
    with _lock:
        if _axes.setdefault(name, step is not None) != (step is not None):
            raise ValueError(f"series {name!r} cannot mix samples by index and samples by step")


class StepWindow:
    """One host step per retained value. The values use the same circular positions."""

    def __init__(self, capacity: int):
        self.capacity = capacity
        self.steps: deque[int] = deque()
        self.start = 0

    def append(self, step: int) -> int:
        while self.steps and self.steps[-1] >= step:
            self.steps.pop()
        if len(self.steps) == self.capacity:
            self.steps.popleft()
            self.start = (self.start + 1) % self.capacity
        index = (self.start + len(self.steps)) % self.capacity
        self.steps.append(step)
        return index
