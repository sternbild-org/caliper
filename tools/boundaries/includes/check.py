"""Use Chromium's line interface so late includes and inline files count too."""

from collections import defaultdict
import copy
from pathlib import Path
import posixpath
import re
import sys

from tools.boundaries.check import sources
from tools.boundaries.git_base import tree_files
from tools.boundaries.includes.deps import generate

sys.path.insert(0, str(Path(".venv/checkdeps").resolve()))
from checkdeps import DepsChecker
from cpp_checker import CppChecker
from rules import MessageRule

FOLDERS = ("src", "sdk", "web", "examples")
INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*([<"])([^>"]+)[>"]')


def named_files(files, by_name, path, quote, target):
    """Return the files of the tree that an include can name, in the form that the rules use.

    The rules name a file by its path from src/, or from the root for a
    file outside src/. An include directory of a target can complete any
    other path, thus the text of the include alone does not name the folder.
    No result means a header outside the tree.
    """
    beside = posixpath.normpath((path.parent / target).as_posix())
    if quote == '"' and beside in files:
        found = [beside]
    elif "src/" + target in files:
        found = ["src/" + target]
    elif target in files:
        found = [target]
    elif quote == "<" and "/" not in target:
        # The compiler searches its system folders first for a bare name in angle brackets.
        found = []
    else:
        found = sorted(name for name in by_name[posixpath.basename(target)] if name.endswith("/" + target))
    return [name.removeprefix("src/") for name in found]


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
    files = set(tree_files(root))
    by_name = defaultdict(list)
    for name in files:
        by_name[posixpath.basename(name)].append(name)
    for path in sources(root, FOLDERS):
        folder = next(p for p in path.parents if p in policies)
        policy = policies[folder]
        # A test of a module uses the shared fixtures.
        if "tests" in path.parts:
            policy = copy.deepcopy(policy)
            policy.AddRule("+tests", str(folder), "the shared fixtures")
        for line in (root / path).read_text().splitlines():
            found = INCLUDE.match(line)
            if not found:
                continue
            # A name with more than one file meets the rule of each file. A
            # header outside the tree keeps its text, and Chromium accepts
            # that text as a quoted path from the source root.
            names = named_files(files, by_name, path, *found.groups()) or [found[2].removeprefix("src/")]
            for name in names:
                included, violation = cpp.CheckLine(policy, f'#include "{name}"', str(absolute / path))
                checked |= included
                # Chromium uses MessageRule for paths outside the explicit
                # layer rules, such as system and third-party headers.
                if violation and not isinstance(violation.violated_rule, MessageRule):
                    yield path.as_posix(), violation.include_path
    if not checked:
        raise ValueError("checkdeps found no includes")
