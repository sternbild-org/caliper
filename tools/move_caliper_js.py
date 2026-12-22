"""Move Caliper JS sources and their references from the repository root."""

import os
from pathlib import Path
import re
import subprocess


def destination(source):
    # The entry points and their dependencies ship without a viewer page.
    # The Canvas heatmap uses plot coordinates and belongs with the views.
    relative = source.relative_to("web/src")
    if relative == Path("render/heatmap-2d.ts"):
        return Path("sdk/js/views/heatmap-2d.ts")
    if relative.parent == Path("render"):
        return Path("sdk/js/colors") / relative.name
    return Path("sdk/js") / relative


def main():
    # Use the index to exclude local build trees and installed packages.
    files = subprocess.check_output(["git", "ls-files", "-z"]).decode().split("\0")
    sources = [Path(name) for name in files if name.startswith("web/src/") and name.endswith(".ts")]
    moves = {src: destination(src) for src in sources
             if src.relative_to("web/src").parent.as_posix() in
             {".", "client", "controls", "protocol", "render", "views"}}
    if not moves or Path("sdk/js").exists():
        raise SystemExit("Run on the tree before the Caliper JS move.")

    paths = {str(src): str(dst) for src, dst in moves.items()}
    for folder in ("client", "controls", "protocol", "views", "render"):
        target = "colors" if folder == "render" else folder
        paths[f"web/src/{folder}"] = f"sdk/js/{target}"
    # Match files before directory prefixes to honor the heatmap move.
    refs = re.compile("|".join(map(re.escape, paths)))
    for name in files:
        src = Path(name)
        # The registry generator owns its reference pages. Boundary fixtures
        # describe independent source trees.
        if src.suffix not in {".ts", ".py", ".cpp", ".h", ".md", ".toml", ".yml"}:
            continue
        if name.startswith(("tools/boundaries/", "docs/reference/")) and not src.name.startswith("wire-"):
            continue
        if src.name in {"test_boundaries.py", "move_caliper_js.py"} or not src.is_file():
            continue
        dst = moves.get(src, src)
        original = src.read_text()
        text = refs.sub(lambda m: paths[m[0]], original)
        if src.suffix == ".ts":
            def replace(match):
                # TypeScript sources refer to the emitted .js paths.
                old = Path(os.path.normpath(src.parent / match[1])).with_suffix(".ts")
                if old not in moves and src == dst:
                    return match[0]
                target = moves.get(old, old).with_suffix(".js")
                spec = os.path.relpath(target, dst.parent).replace(os.sep, "/")
                return spec if spec.startswith(".") else "./" + spec

            text = re.sub(r"""(?<=['"])(\.{1,2}/[\w./-]+\.js)(?=['"])""", replace, text)
        if src != dst:
            dst.parent.mkdir(parents=True, exist_ok=True)
            src.rename(dst)
        if text != original:
            dst.write_text(text)


if __name__ == "__main__":
    main()
