"""JSON checkpoint format shared by managed runs and hosted inference."""
import json
import math

from . import _limits_gen as _limits
from ._controls_types import NAME_MAX
from ._interpret_protocol import MAX_DEPTH, MAX_FIELDS, MAX_STRING
from ._intervention_protocol import MAX_VECTOR

# Readers must accept the same records that writers publish. The byte cap
# bounds the file read and the value cap bounds work on decoded JSON.
CHECKPOINT_FORMAT = "caliper.inference"
CHECKPOINT_BYTES = _limits.PY_INFERENCE_CHECKPOINT_BYTES
CHECKPOINT_VALUES = _limits.PY_INFERENCE_CHECKPOINT_VALUES


def checkpoint_metadata(value) -> bool:
    """Validate bounded JSON checkpoint metadata."""
    count = 0

    def valid(item, depth=0):
        nonlocal count
        count += 1
        # The checkpoint stores interpretation metadata, parameter names
        # and complete intervention vectors for the next run.
        if depth > MAX_DEPTH or count > CHECKPOINT_VALUES:
            return False
        if item is None or type(item) is bool:
            return True
        # RFC 8259 section 6 excludes nonfinite numbers and gives the
        # interoperable integer range for binary64 readers.
        if type(item) is int:
            return abs(item) < 2**53
        if type(item) is float:
            return math.isfinite(item)
        if type(item) is str:
            return len(item.encode("utf-8")) <= MAX_STRING
        if type(item) is list:
            return len(item) <= MAX_VECTOR and all(valid(v, depth + 1) for v in item)
        if type(item) is dict:
            return len(item) <= MAX_FIELDS and all(
                type(k) is str and len(k.encode("utf-8")) <= NAME_MAX and valid(v, depth + 1)
                for k, v in item.items()
            )
        return False

    try:
        # The managed run writes an object as UTF-8, with no ASCII escapes.
        if type(value) is dict and valid(value):
            raw = json.dumps(value, ensure_ascii=False, allow_nan=False).encode("utf-8")
            return len(raw) <= CHECKPOINT_BYTES
    except (ValueError, UnicodeError):
        pass
    return False
