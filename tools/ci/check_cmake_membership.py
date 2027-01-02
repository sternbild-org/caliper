"""Check native sources against CMake targets across all platform builds.

Each configure job requests the CMake codemodel and exports paths relative
to the checkout. The final job checks their union against tracked files.
It prints missing paths and fails on a missing source or an invalid reply.
"""
import argparse
import json
import os
import re
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CODEMODEL = "codemodel-v2"  # CMake File API v2 supplies target sources and compile groups.
UNITS = {".c", ".cc", ".cpp", ".cxx", ".m", ".mm", ".cu"}
HEADERS = {".h", ".hh", ".hpp", ".hxx", ".cuh", ".inc", ".inl"}
INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*["<]([^">]+)[">]', re.MULTILINE)


def members(build):
    build = build.resolve()
    reply = build / ".cmake/api/v1/reply"
    index = json.loads(max(reply.glob("index-*.json")).read_text())
    model = json.loads((reply / index["reply"][CODEMODEL]["jsonFile"]).read_text())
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
    action.add_argument("--query", type=Path, help="Request the codemodel before CMake configures this build.")
    action.add_argument("--build", type=Path, help="Print the paths of one configured build.")
    action.add_argument("--check", type=Path, nargs="+", help="Check the combined path lists.")
    args = parser.parse_args()
    if args.query:
        query = args.query / ".cmake/api/v1/query"
        query.mkdir(parents=True, exist_ok=True)
        (query / CODEMODEL).touch()
        return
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
