"""JSON checkpoint format shared by managed runs and hosted inference."""
import json
import math

from ._controls_types import NAME_MAX
from ._interpret_protocol import MAX_DEPTH, MAX_FIELDS, MAX_STRING
from ._intervention_protocol import MAX_VECTOR

# Readers must accept the same records that writers publish. The byte cap
# bounds the file read and the value cap bounds work on decoded JSON.
CHECKPOINT_FORMAT = "caliper.inference"
# In version 1 the step of a kept file was the step that came next, and the step of a finished file was the last
# update. In version 2 each file has the step of its state. A reader cannot tell the two old meanings apart in each
# case, thus it refuses version 1.
CHECKPOINT_VERSION = 2
CHECKPOINT_BYTES = 4 * 1024 * 1024
CHECKPOINT_VALUES = 262144


def check_version(extra: dict, path) -> None:
    """Refuse a checkpoint file of another version, before any of its state loads.

    Raises:
        ValueError: When the version of ``extra`` is not ``CHECKPOINT_VERSION``.
    """
    version = extra.get("version")
    if type(version) is not int or version != CHECKPOINT_VERSION:
        raise ValueError(f"The checkpoint {path} has version {version}, and this Caliper reads version "
                         f"{CHECKPOINT_VERSION}. Make the run again to get a checkpoint for a fork.")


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
