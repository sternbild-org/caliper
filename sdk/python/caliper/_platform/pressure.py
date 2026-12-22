"""Memory pressure levels and their public labels."""
from enum import IntEnum

class PressureLevel(IntEnum):
    """Cross-platform memory-pressure severity."""

    NORMAL = 0
    WARNING = 1
    CRITICAL = 2

    @property
    def label(self) -> str:
        return _LEVEL_LABELS[self]


_LEVEL_LABELS: dict[PressureLevel, str] = {
    PressureLevel.NORMAL: "normal",
    PressureLevel.WARNING: "warning",
    PressureLevel.CRITICAL: "critical",
}
_LABEL_TO_LEVEL: dict[str, PressureLevel] = {v: k for k, v in _LEVEL_LABELS.items()}


def parse_pressure_level(value: PressureLevel | str) -> PressureLevel:
    """Convert a ``PressureLevel`` or ``'normal'|'warning'|'critical'`` string."""
    if isinstance(value, PressureLevel):
        return value
    if isinstance(value, str):
        key = value.strip().lower()
        level = _LABEL_TO_LEVEL.get(key)
        if level is not None:
            return level
    raise ValueError(f"invalid memory pressure level: {value!r}")
