"""The Mac verifies a new Torch binary on first launch."""
from __future__ import annotations

import importlib.util
import json
import os
import sys
from pathlib import Path

CALIPER_DATA_DIR = "CALIPER_DATA_DIR"

_STAMP_VERSION = 1
_STAMP_FILENAME_DATA_DIR = "torch-verified.json"
_STAMP_FILENAME_PREFIX = ".caliper-torch-verified.json"


def applies(platform=None):
    return (sys.platform if platform is None else platform) == "darwin"


def after_import(platform, stamp_path):
    if applies(platform):
        mark_torch_verified(stamp_path=stamp_path)


def resolve_torch_stamp_path(stamp_path: str | os.PathLike[str] | None = None) -> Path:
    """Return the verification stamp JSON path under ``CALIPER_DATA_DIR`` or ``sys.prefix``."""
    if stamp_path is not None:
        return Path(stamp_path)
    data_dir = os.environ.get(CALIPER_DATA_DIR, "")
    if data_dir:
        return Path(data_dir) / _STAMP_FILENAME_DATA_DIR
    return Path(sys.prefix) / _STAMP_FILENAME_PREFIX


def _candidate_torch_binaries(spec) -> list[Path]:
    candidates: list[Path] = []
    locations = spec.submodule_search_locations
    if locations:
        for raw_loc in locations:
            root = Path(raw_loc)
            lib_dir = root / "lib"
            candidates.append(lib_dir / "libtorch_cpu.dylib")
            candidates.append(lib_dir / "libtorch.dylib")
            candidates.append(lib_dir / "libtorch_cpu.so")
            candidates.append(lib_dir / "libtorch.so")
            try:
                candidates.extend(sorted(root.glob("_C*.so")))
                candidates.extend(sorted(root.glob("_C*.pyd")))
            except OSError:
                pass
            candidates.append(root / "__init__.py")
    origin = getattr(spec, "origin", None)
    if origin and origin not in ("built-in", "frozen"):
        candidates.append(Path(origin))
    return candidates


def probe_torch_binary_identity() -> dict[str, int] | None:
    """Stat the primary PyTorch binary without importing or loading ``torch``."""
    try:
        spec = importlib.util.find_spec("torch")
    except (ImportError, ValueError, AttributeError):
        return None
    if spec is None:
        return None

    for candidate in _candidate_torch_binaries(spec):
        try:
            st = os.stat(candidate)
        except OSError:
            continue
        return {
            "dev": int(st.st_dev),
            "ino": int(st.st_ino),
            "size": int(st.st_size),
            "mtime_ns": int(st.st_mtime_ns),
        }
    return None


def _read_stamp_file(path: Path) -> dict[str, object]:
    try:
        raw = path.read_text(encoding="utf-8")
        data = json.loads(raw)
    except (OSError, ValueError):
        return {"version": _STAMP_VERSION, "entries": {}}
    if not isinstance(data, dict):
        return {"version": _STAMP_VERSION, "entries": {}}
    entries = data.get("entries")
    if not isinstance(entries, dict):
        return {"version": _STAMP_VERSION, "entries": {}}
    return {"version": _STAMP_VERSION, "entries": dict(entries)}


def _identity_matches(entry: object, identity: dict[str, int]) -> bool:
    if not isinstance(entry, dict):
        return False
    if entry.get("ino") != identity["ino"]:
        return False
    if entry.get("size") != identity["size"]:
        return False
    if entry.get("mtime_ns") != identity["mtime_ns"]:
        return False
    if "dev" in entry and entry.get("dev") is not None and entry.get("dev") != identity["dev"]:
        return False
    return True


def check_torch_first_launch(
    platform_override: str | None = None,
    stamp_path: str | os.PathLike[str] | None = None,
) -> bool:
    """Return True iff macOS has not yet verified the active environment's PyTorch inode."""
    if not applies(platform_override):
        return False

    identity = probe_torch_binary_identity()
    if identity is None:
        return False

    stamp = resolve_torch_stamp_path(stamp_path)
    data = _read_stamp_file(stamp)
    entries = data["entries"]
    assert isinstance(entries, dict)
    return not _identity_matches(entries.get(sys.prefix), identity)


is_torch_first_launch = check_torch_first_launch


def mark_torch_verified(stamp_path: str | os.PathLike[str] | None = None) -> bool:
    """Atomically record the current environment's PyTorch binary inode as verified."""
    identity = probe_torch_binary_identity()
    if identity is None:
        return False

    dest = resolve_torch_stamp_path(stamp_path)
    data = _read_stamp_file(dest)
    entries = data["entries"]
    assert isinstance(entries, dict)
    entries[sys.prefix] = identity

    try:
        # The launcher loads this file by path before it imports the package.
        path = Path(__file__).parents[1] / "_whole_file.py"
        spec = importlib.util.spec_from_file_location("_caliper_whole_file", path)
        writer = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(writer)
        dest.parent.mkdir(parents=True, exist_ok=True)
        with writer.whole_file(dest, encoding="utf-8") as output:
            output.write(json.dumps(data, indent=2, sort_keys=True) + "\n")
        return True
    except OSError:
        return False
