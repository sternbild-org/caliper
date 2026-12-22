"""Use Chromium's line interface so late includes and inline files count too."""

from pathlib import Path
import re
import sys

from tools.boundaries.check import sources
from tools.boundaries.includes.deps import generate

sys.path.insert(0, str(Path(".venv/checkdeps").resolve()))
from checkdeps import DepsChecker
from cpp_checker import CppChecker
from rules import MessageRule

FOLDERS = ("src", "sdk", "web", "examples")


def scan(root):
    # Only generated DEPS files may supply rules. Resolve them once from the
    # current tree so the same policy applies to both revisions.
    checker = DepsChecker(str(Path.cwd()))
    policies = {}
    for path, text in generate():
        if path.read_text() != text:
            raise ValueError(f"{path}: run python -m tools.boundaries.includes.deps")
        policies[path.parent] = checker.GetDirectoryRules(str(path.parent))
    cpp = CppChecker(verbose=False, resolve_dotdot=True, root_dir=str(root.resolve() / "src"))
    checked = False
    absolute = root.resolve()
    for path in sources(root, FOLDERS):
        policy = next(policies[p] for p in path.parents if p in policies)
        for line in (root / path).read_text().splitlines():
            if not line.lstrip().startswith("#"):
                continue
            # Chromium accepts quoted paths relative to the source root.
            # Normalize the repository prefix and angle brackets to that form.
            line = re.sub(r'^(\s*#\s*(?:include|import)\s*)[<"](?:src/)?([^>"]+)[>"]', r'\1"\2"', line)
            included, violation = cpp.CheckLine(policy, line, str(absolute / path))
            checked |= included
            # Chromium uses MessageRule for paths outside the explicit
            # layer rules, such as system and third-party headers.
            if violation and not isinstance(violation.violated_rule, MessageRule):
                yield path.as_posix(), violation.include_path
    if not checked:
        raise ValueError("checkdeps found no includes")
