"""Use Chromium's line interface so late includes and inline files count too."""

import copy
import os
from pathlib import Path
import re
import sys

from tools.boundaries.check import sources
from tools.boundaries.includes.deps import NO_PRODUCT, generate

sys.path.insert(0, str(Path(".venv/checkdeps").resolve()))
from checkdeps import DepsChecker
from cpp_checker import CppChecker
from rules import MessageRule

FOLDERS = ("src", "sdk", "web", "examples")


def outside(root, source, name):
    """Return the path from the root for a header in a folder that product code does not use.

    A file reaches it with a relative path, or its target has the folder as an include folder.
    """
    near = os.path.normpath(source.parent / name)
    for folder in NO_PRODUCT:
        if near.startswith(folder + "/"):
            return near
        if (root / folder / name).is_file():
            return f"{folder}/{name}"
    return name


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
        folder = next(p for p in path.parents if p in policies)
        policy = policies[folder]
        # A test of a module uses the shared fixtures.
        if "tests" in path.parts:
            policy = copy.deepcopy(policy)
            policy.AddRule("+tests", str(folder), "the shared fixtures")
        for line in (root / path).read_text().splitlines():
            if not line.lstrip().startswith("#"):
                continue
            # Chromium accepts quoted paths relative to the source root.
            # Normalize the repository prefix and angle brackets to that form.
            line = re.sub(r'^(\s*#\s*(?:include|import)\s*)[<"](?:src/)?([^>"]+)[>"]', r'\1"\2"', line)
            line = re.sub(r'(?<=")[^"]+(?=")', lambda name: outside(root, path, name[0]), line)
            included, violation = cpp.CheckLine(policy, line, str(absolute / path))
            checked |= included
            # Chromium uses MessageRule for paths outside the explicit
            # layer rules, such as system and third-party headers.
            if violation and not isinstance(violation.violated_rule, MessageRule):
                yield path.as_posix(), violation.include_path
    if not checked:
        raise ValueError("checkdeps found no includes")
