"""Generate the dispatch and buffer declarations of the bundled WGSL pieces."""

import re
import tomllib
from pathlib import Path

from tools.boundaries.native_source import strip_comments

# These versions use one-dimensional dispatches. A saved pin covers the complete
# shader text, so replace only the numeric fields of the existing declarations.
LIBRARY = Path("src/compute/programs/library/pieces")
COPIES = {
    "depth": "copy_depth",
    "image": "copy_pixels",
    "segmentation": "copy_classes",
    "mesh": "copy_texture",
}


def declarations(piece: dict, stage: str, width: int) -> tuple[dict, dict]:
    """Return the constants and entry widths that the manifest requires."""
    passes = piece[stage]["passes"]
    resources = {r["id"]: r["count"] for r in piece["resources"] if "count" in r}
    widths = {}

    def dispatch(entry, size=width, *, count=None):
        # All these kernels index only x. A second row would write the same elements.
        (groups,) = [p.get("workgroups", [1, 1, 1]) for p in passes if p.get("entry") == entry]
        if groups[1:] != [1, 1] or groups[0] <= 0:
            raise ValueError(f"{entry} requires a one-dimensional dispatch")
        widths[entry] = size
        actual = groups[0] * size
        if count is not None and actual != count:
            raise ValueError(f"{entry} dispatches {actual} invocations, expected {count}")
        return actual

    name = piece["name"]
    if name in COPIES:
        # Only depth writes one range per invocation for the placement pass.
        threads = dispatch(COPIES[name], count=resources["spans"] if name == "depth" else None)
        if name == "segmentation":
            dispatch("fill_palette", count=resources["palette"])
        key = "TEXTURE_THREADS" if name == "mesh" else "THREADS"
        return {key: threads}, widths
    if name == "boxes":
        # Both copies need the total box capacity to select the same label rows.
        dispatch("copy_boxes", count=resources["boxes"])
        dispatch("copy_names", count=resources["names"])
        return {"BOX_CAPACITY": resources["boxes"], "BOX_LABELS": resources["names"]}, widths
    if name == "surface":
        (fit,) = [b["count"] for b in piece["draw"]["buffers"] if b["id"] == "fit"]
        threads = dispatch("fit_threads")
        # One low and high vector per thread, per group result and for the final range.
        groups = fit // 2 - threads - 1
        if fit % 2 or not 0 < groups <= width:
            raise ValueError("fit must hold pairs of vectors and one workgroup of intermediate ranges")
        dispatch("fit_groups", groups, count=groups)
        dispatch("fit_total", 1, count=1)
        return {"THREADS": threads, "GROUPS": groups, "TOTAL": fit - 2}, widths

    scans = dispatch("scan_values")
    dispatch("finish_info", 1, count=1)
    # Every scan writes a high key, a low key and a flag word. Lines also store
    # one end per strip and one prefix per chunk before the three scan arrays.
    start = resources["scratch"] - 3 * scans
    values = {}
    if name == "lines":
        chunks = dispatch("sum_chunks")
        dispatch("end_strips", count=chunks)
        dispatch("start_chunks", 1, count=1)
        strips = start - chunks
        if strips <= 0:
            raise ValueError("scratch has no space for strip ends")
        values.update(STRIPS=strips, CHUNKS=chunks, ENDS=0, CHUNK=strips)
    elif start != 0:
        raise ValueError(f"scratch needs {3 * scans} words for scan_values")
    values.update(HI=start, LO=start + scans, FLAGS=start + 2 * scans, SCANS=scans)
    return values, widths


def generate(root: Path, write: bool) -> list[str]:
    """Check or replace file-scope declarations without edits to shader bodies."""
    # The bulk passes fill the largest workgroup that default WebGPU devices support.
    limits = tomllib.loads((root / "registry/limits.toml").read_text(encoding="utf-8"))
    width = limits["limit"]["wgsl_workgroup_invocations_max"]["value"]
    problems = []
    for name in (*COPIES, "boxes", "arrows", "lines", "surface"):
        folder = LIBRARY / name / "1"
        stage = "draw" if name == "surface" else "derive"
        shader = folder / f"{stage}.wgsl"
        manifest = folder / "piece.toml"
        try:
            piece = tomllib.loads((root / manifest).read_text(encoding="utf-8"))
            if (piece["name"], piece["version"]) != (name, 1):
                raise ValueError("piece name or version differs from its folder")
            values, widths = declarations(piece, stage, width)
            text = (root / shader).read_text(encoding="utf-8")
            source = strip_comments(text)
            fields = [(key, rf"^const {key}: u32 = (\d+)u;", value) for key, value in values.items()]
            fields += [(key, rf"^@compute @workgroup_size\((\d+)\)\nfn {key}\(", size)
                       for key, size in widths.items()]
            edits = []
            for key, pattern, value in fields:
                matches = list(re.finditer(pattern, source, re.M))
                if len(matches) != 1:
                    raise ValueError(f"{shader} needs one declaration for {key}")
                start, end = matches[0].span(1)
                if text[start:end] != str(value):
                    edits.append((start, end, str(value)))
                    if not write:
                        problems.append(f"{shader}: {key} must be {value} from {manifest}, got {text[start:end]}")
            if write and edits:
                for start, end, replacement in sorted(edits, reverse=True):
                    text = text[:start] + replacement + text[end:]
                (root / shader).write_text(text, encoding="utf-8")
        except (OSError, ValueError, KeyError) as exc:
            problems.append(f"{manifest}: {exc}")
    return problems
