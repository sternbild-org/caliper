"""Reject boundary violations and compare the remaining platform conditions."""

import argparse
from collections import Counter
from importlib import import_module
from pathlib import Path
import subprocess
import tarfile
from tempfile import TemporaryDirectory

from tools.move_layers import SOURCE_SUFFIXES

# Include inline and CUDA headers as well as the Move's translation units.
NATIVE = SOURCE_SUFFIXES | {".cuh", ".hxx", ".inl"}


def sources(root, folders):
    # Skip local build output and third-party packages, but check new files
    # before the contributor adds them to the index.
    if root == Path("."):
        names = git("ls-files", "-co", "--exclude-standard", "-z", "--", *folders)
        for name in names.decode().split("\0"):
            path = Path(name)
            if path.suffix in NATIVE and path.is_file():
                yield path
        return
    for folder in folders:
        for path in (root / folder).rglob("*"):
            if path.suffix in NATIVE and path.is_file():
                yield path.relative_to(root)


def compare(findings, baseline, previous=None, original=None):
    paths = sorted({path for path, detail in findings})
    if baseline != sorted(set(baseline)):
        yield "Baseline paths must be unique and sorted."
    for path in sorted(set(baseline) - set(paths)):
        yield f"{path}: remove stale baseline entry"
    if original is not None:
        for path in sorted(set(baseline) - set(original)):
            yield f"{path}: baseline addition"
    # A path is not a blanket exception. Keep multiplicity to catch a second
    # copy of an existing violation, even when a different one disappears.
    for (path, detail), count in sorted(findings.items()):
        if path not in baseline or (previous is not None and count > previous[path, detail]):
            yield f"{path}: {detail}"


def git(*args):
    return subprocess.check_output(["git", *args])


def moved_conditions(previous, findings, moves):
    # Git reports a copy when a test runner stays behind after its cases move.
    # Transfer a file's counts at most once, and only if none remain there.
    current = {path for path, _ in findings}
    destinations = {}
    for old, new in moves:
        if old not in current and new in current:
            destinations.setdefault(old, new)
    return Counter((destinations.get(path, path), detail) for path, detail in previous.elements())


def check(tool, baseline, base):
    findings = Counter(tool.scan(Path(".")))
    previous = original = None
    if base:
        # The first change introduces the list. Even then, compare the source
        # with the event base so a new violation cannot enter the initial list.
        if git("ls-tree", "--name-only", base, "--", baseline):
            original = git("show", f"{base}:{baseline}").decode().splitlines()
        with TemporaryDirectory() as folder:
            with subprocess.Popen(["git", "archive", base, *tool.FOLDERS],
                                  stdout=subprocess.PIPE) as archive:
                with tarfile.open(fileobj=archive.stdout, mode="r|") as tree:
                    tree.extractall(folder, filter="data")
                if archive.wait():
                    raise RuntimeError(f"Cannot read sources at {base}")
            previous = Counter(tool.scan(Path(folder)))
        if original is None:
            # Before the first list, compare moved tests with their source.
            # Once the list exists, compare exact paths without remapping.
            changes = git("diff", "-B", "-M", "--diff-filter=RC", "--name-status", "-z",
                          base, "--", *tool.FOLDERS).decode().split("\0")
            previous = moved_conditions(previous, findings, zip(changes[1::3], changes[2::3]))
    lines = baseline.read_text().splitlines()
    errors = list(compare(findings, lines, previous, original))
    print(f"{baseline}: {findings.total()} violations in {len(lines)} listed files")
    if errors:
        raise SystemExit("\n".join(errors))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name", choices=["includes", "python", "web", "platform"])
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--base", help="compare with the pull request or merge group base")
    options.add_argument("--write", action="store_true", help="record current paths for migration")
    args = parser.parse_args()
    tool = import_module(f"tools.boundaries.{args.name}.check")
    # Includes and imports must pass without migration exceptions.
    if args.name != "platform":
        if args.base or args.write:
            parser.error(f"{args.name} has no baseline")
        findings = list(tool.scan(Path(".")))
        print(f"{args.name}: {len(findings)} violations")
        if findings:
            raise SystemExit("\n".join(f"{path}: {detail}" for path, detail in findings))
        return
    baseline = Path("tools/boundaries") / args.name / "baseline.txt"
    if args.write:
        paths = sorted({path for path, detail in tool.scan(Path("."))})
        baseline.write_text("".join(f"{path}\n" for path in paths))
    else:
        check(tool, baseline, args.base or "HEAD")


if __name__ == "__main__":
    main()
