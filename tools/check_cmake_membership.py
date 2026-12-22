"""Check native sources against CMake targets across all platform builds.

Each configure job exports paths relative to the checkout. The final job checks
their union. The script reads the CMake File API and tracked files only. It
prints missing paths and fails on a missing source or an invalid reply.

The include search reads every include line, also one in a false #if branch.
A header that only such a branch names passes, thus the check errs toward
passing.

A .cu file is outside the check. No target compiles the kernel source: a
developer translates it by hand with the command in its header, and the build
embeds the PTX file.
"""
import argparse
import json
import os
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
UNITS = {".c", ".cc", ".cpp", ".cxx", ".m", ".mm"}
HEADERS = {".h", ".hh", ".hpp", ".hxx", ".cuh", ".inc", ".inl"}
INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*["<]([^">]+)[">]', re.MULTILINE)


def members(build):
    build = build.resolve()
    reply = build / ".cmake/api/v1/reply"
    index = json.loads(max(reply.glob("index-*.json")).read_text())
    model = json.loads((reply / index["reply"]["codemodel-v2"]["jsonFile"]).read_text())
    source = Path(model["paths"]["source"])
    for config in model["configurations"]:
        for ref in config["targets"]:
            target = json.loads((reply / ref["jsonFile"]).read_text())
            for item in target.get("sources", []):
                file = Path(os.path.normpath(source / item["path"]))
                if file.is_relative_to(ROOT) and not file.is_relative_to(build):
                    yield file.relative_to(ROOT)
            # A compile definition can supply an include name to a dependency.
            for group in target.get("compileGroups", []):
                for define in group.get("defines", []):
                    name = define["define"].partition("=")[2].strip('"')
                    if Path(name).suffix in HEADERS:
                        for folder in group.get("includes", []):
                            file = Path(folder["path"]) / name
                            if file.is_relative_to(ROOT / "src") and file.is_file():
                                yield file.relative_to(ROOT)


def missing(roots, files, root=ROOT):
    # Follow includes only from target members. An isolated header cycle
    # cannot establish membership, and an include cannot own a translation unit.
    reached = roots & files
    pending = list(reached)
    while pending:
        file = pending.pop()
        if file.suffix not in UNITS | HEADERS:
            continue
        for name in INCLUDE.findall((root / file).read_text(encoding="utf-8")):
            for folder in (file.parent, Path("src"), Path("tests"), Path(".")):
                header = Path(os.path.normpath(folder / name))
                if header.suffix in HEADERS and header in files:
                    if header not in reached:
                        reached.add(header)
                        pending.append(header)
                    break
    return sorted(p for p in files - reached
                  if p.parts[0] == "src" and p.suffix in UNITS | HEADERS | {".comp"})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--build", type=Path, help="Print the paths of one configured build.")
    action.add_argument("--check", type=Path, nargs="+", help="Check the combined path lists.")
    args = parser.parse_args()
    if args.build:
        for file in sorted(set(members(args.build))):
            print(file.as_posix())
        return
    roots = {Path(line) for report in args.check for line in report.read_text().splitlines()}
    tracked = subprocess.check_output(["git", "ls-files", "-z", "src", "tests", "examples", "sdk", "web"],
                                      cwd=ROOT, text=True)
    absent = missing(roots, {Path(name) for name in tracked.split("\0") if name})
    if absent:
        for file in absent:
            print(f"{file.as_posix()} belongs to no CMake target")
        raise SystemExit(1)


if __name__ == "__main__":
    main()
