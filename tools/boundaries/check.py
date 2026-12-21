"""Reject boundary violations and compare the remaining migration lists."""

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


def compare(findings, baseline, previous):
    paths = {path for path, detail in findings}
    if baseline != sorted(set(baseline)):
        yield "Baseline paths must be unique and sorted."
    for path in sorted(set(baseline) - paths):
        yield f"{path}: remove stale baseline entry"
    # A split can spread the same work over more files. Count occurrences
    # across the check, including repeated violations within one file.
    if findings.total() > previous.total():
        yield f"Violation count grew from {previous.total()} to {findings.total()}."
        for path, detail in sorted(findings - previous):
            yield f"{path}: {detail}"
    else:
        for path in sorted(paths - set(baseline)):
            yield f"{path}: missing baseline entry"


def git(*args):
    return subprocess.check_output(["git", *args])


def base_findings(tool, baseline, base):
    # A check without a list has no exceptions to transfer.
    if not git("ls-tree", "--name-only", base, "--", baseline):
        return Counter()
    listed = set(git("show", f"{base}:{baseline}").decode().splitlines())
    with TemporaryDirectory() as folder:
        with subprocess.Popen(["git", "archive", base, *tool.FOLDERS],
                              stdout=subprocess.PIPE) as archive:
            with tarfile.open(fileobj=archive.stdout, mode="r|") as tree:
                tree.extractall(folder, filter="data")
            if archive.wait():
                raise RuntimeError(f"Cannot read sources at {base}")
        return Counter((path, detail) for path, detail in tool.scan(Path(folder)) if path in listed)


def check(tool, baseline, base):
    findings = Counter(tool.scan(Path(".")))
    if not baseline.is_file():
        print(f"{baseline.parent.name}: {findings.total()} violations")
        if findings:
            raise SystemExit("\n".join(f"{path}: {detail}" for path, detail in findings))
        return
    previous = base_findings(tool, baseline, base)
    lines = baseline.read_text().splitlines()
    errors = list(compare(findings, lines, previous))
    print(f"{baseline}: {findings.total()} violations in {len(lines)} listed files")
    if errors:
        raise SystemExit("\n".join(errors))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    folder = Path("tools/boundaries")
    parser.add_argument("name", choices=sorted(p.parent.name for p in folder.glob("*/check.py")))
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--base", help="compare with the pull request or merge group base")
    options.add_argument("--write", action="store_true", help="record current paths for migration")
    args = parser.parse_args()
    tool = import_module(f"tools.boundaries.{args.name}.check")
    baseline = folder / args.name / "baseline.txt"
    if args.write:
        if not baseline.is_file():
            parser.error(f"{args.name} has no baseline")
        paths = sorted({path for path, detail in tool.scan(Path("."))})
        baseline.write_text("".join(f"{path}\n" for path in paths))
    else:
        check(tool, baseline, args.base or "HEAD")


if __name__ == "__main__":
    main()
