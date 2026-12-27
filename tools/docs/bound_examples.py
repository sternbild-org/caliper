#!/usr/bin/env python3
"""Check fenced examples in docs/ against their sources and a Git base.

Each invocation reads its own pages and validators. A bad example raises
ValueError with its location. The checker never executes a page or an include.
"""

import argparse
import ast
import re
import sys
from collections import Counter
from dataclasses import replace
from pathlib import Path

from markdown import Markdown
from pymdownx.snippets import SnippetMissingError

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.boundaries import git_base
from tools.docs.check_doc_references import FENCE_RE
from tools.docs.example_checks import Fence, shell, validators
from tools.docs.markers import blocks, single

KINDS = {"recipe", "fragment", "output"}
STATES = ("included", "checked", "recipe", "fragment", "output", "no marker")


def fences(page, text):
    """Read physical fences before Snippets expands them. Keep literal table markers inside."""
    lines = text.splitlines()
    outside = {}
    examples = {}
    numbered = iter(enumerate(lines, 1))
    for number, line in numbered:
        # SuperFences accepts fences nested in lists and admonitions.
        content = line.lstrip()
        opening = FENCE_RE.match(content)
        if not opening:
            outside[number] = line
            continue
        delimiter = opening[1]
        indent = line[:len(line) - len(content)]
        if indent and number - 1 in outside:
            outside[number - 1] = outside[number - 1].removeprefix(indent)
        info = content[opening.end():].split()
        language = info[0] if info else "none"
        for end, body_line in numbered:
            closing = FENCE_RE.fullmatch(body_line.strip())
            if closing and closing[1].startswith(delimiter):
                break
            if single(body_line, end, KINDS):
                raise ValueError(f"{number}: {language} has an example marker inside the fence at line {end}")
        else:
            raise ValueError(f"{number}: {language} has no closing fence")
        body = "\n".join(row.removeprefix(indent) for row in lines[number:end - 1])
        examples[number] = Fence(page, number, language, body, "no marker")

    for span in blocks(outside, {"checked", "generated"} | KINDS):
        if span.state in KINDS:
            raise ValueError(f"{span.start}: {span.state} needs a single marker")
        for start in examples:
            if span.start < start < span.end:
                raise ValueError(f"{start}: {examples[start].language} fence inside a {span.state} table")
    for number, line in outside.items():
        fence = examples.get(number + 1)
        try:
            marker = single(line, number, KINDS)
        except ValueError as error:
            if fence:
                raise ValueError(f"{fence.line}: {fence.language} {error}") from error
            raise
        if not marker:
            continue
        kind, reason = marker
        if not fence:
            raise ValueError(f"{number}: {kind} must be directly above a fence")
        if kind == "recipe" and reason:
            raise ValueError(f"{fence.line}: {fence.language} recipe takes no reason")
        if kind != "recipe" and not reason:
            raise ValueError(f"{fence.line}: {fence.language} {kind} needs a reason")
        examples[number + 1] = replace(fence, state=kind)
    return examples.values()


def included_source(body, snippets):
    """Several selectors can show parts of one tested source in one fence."""
    paths = set()
    inline = False
    for line in body.splitlines():
        if not line.strip():
            continue
        match = snippets.RE_ALL_SNIPPETS.fullmatch(line)
        if not match or match["escape"]:
            inline = True
            continue
        if not match["inline_marker"]:
            raise ValueError("use a quoted Snippets directive for each selection")
        target = snippets.parse_snippet_target(match["snippet"][1:-1])
        if not target:
            raise ValueError("empty Snippets path")
        paths.add(Path(target["path"]))
    if paths and (inline or len(paths) != 1):
        raise ValueError("an include needs one file and no inline code")
    return next(iter(paths), None)


def copied_projects(text):
    """A package test can configure a private copy of an example directory."""
    for folder, destination in re.findall(
        r'file\(COPY "\$\{CALIPER_SOURCE_DIR\}/(examples/[^/"]+)/" DESTINATION "([^"]+)"\)', text
    ):
        if f'-S "{destination}"' in text:
            yield Path(folder)


def collect_test_sources(root):
    """Read test inputs, public header includes and package examples from their owners."""
    def is_test_input(name):
        path = Path(name)
        return (("tests" in path.parts and path.suffix in {".py", ".cpp", ".h", ".cmake", ".txt"})
                or name.startswith(".github/workflows/") and name.endswith(".yml"))

    tests = set()
    for name, text in git_base.tree_texts(root, is_test_input):
        if name.startswith(".github/"):
            for module in re.findall(r"-m (caliper\.examples\.[\w.]+)", text):
                tests.add(Path("sdk/python", *module.split(".")).with_suffix(".py"))
            continue
        path = Path(name)
        if path.name.startswith("test_"):
            tests.add(path)
        # Read the collector's own glob without importing a test or its runtime.
        if path.match("test_*_examples.py"):
            for node in ast.parse(text).body:
                if isinstance(node, ast.Assign) and any(
                    isinstance(t, ast.Name) and t.id == "EXAMPLES" for t in node.targets
                ):
                    tests.update(p.relative_to(root) for p in root.glob(ast.literal_eval(node.value)))
        for header in re.findall(r'^\s*#include\s+[<"](caliper/[^">]+)[">]', text, re.M):
            tests.update(p.relative_to(root) for p in root.glob(f"sdk/*/include/{header}"))
        for source in re.findall(r'["\'](?:\$\{CMAKE_SOURCE_DIR\}/)?((?:tests|examples)/[^"\'\n]+)["\']', text):
            tests.add(Path(source))
        # Acceptance fixtures name instrument files relative to the example workspace.
        for folder in re.findall(r'ROOT / "examples" / "([^"/]+)"', text):
            for fixture in re.findall(r'"(instruments/[^"\n]+)"', text):
                tests.add(Path("examples", folder, fixture))
        if path.suffix == ".cmake":
            tests.update(project / "CMakeLists.txt" for project in copied_projects(text))
            for project in re.findall(r'/share/caliper-sdk/(examples/[^/"]+)"', text):
                tests.add(Path(project))
    return tests


def owned(root, source, tests):
    if source.is_absolute() or ".." in source.parts or not (root / source).is_file():
        return False
    if source in tests:
        return True
    if len(source.parts) < 3 or source.parts[0] != "examples":
        return False
    folder = source.parts[1]
    # The SDK install probes configure whole example projects, including their fixtures.
    project = Path("examples", folder)
    build = root / project / "CMakeLists.txt"
    if not build.is_file():
        return False
    config = build.read_text(encoding="utf-8")
    if project not in tests and "add_test(" not in config:
        return False
    relative = source.relative_to(project).as_posix()
    return (relative == "CMakeLists.txt" or relative in config
            or any(f'#include "{relative}"' in cpp.read_text(encoding="utf-8")
                   for cpp in build.parent.glob("*.cpp")))


def scan(root, pages, checks, *, base=False):
    snippets = Markdown(
        extensions=["pymdownx.snippets"],
        extension_configs={"pymdownx.snippets": {"base_path": [str(root)], "check_paths": True}},
    ).preprocessors["snippet"]
    tests = set() if base else collect_test_sources(root)
    for page, text in pages:
        try:
            examples = fences(page, text)
        except ValueError as error:
            raise ValueError(f"{page}:{error}") from error
        for fence in examples:
            try:
                source = included_source(fence.body, snippets)
                if source:
                    if fence.state != "no marker":
                        raise ValueError(f"an included file cannot have a {fence.state} marker")
                    fence = replace(fence, state="included")
                    if not base:
                        if not owned(root, source, tests):
                            raise ValueError(f"{source} is missing or has no test owner")
                        # Resolve each selection while the opening fence still has a page and line.
                        try:
                            snippets.run(fence.body.splitlines())
                        except SnippetMissingError as error:
                            raise ValueError(f"{source}: {error}") from error
                elif fence.state == "recipe" and fence.language not in shell.LANGUAGES:
                    # A data validator can parse the body but cannot check commands.
                    raise ValueError("this language has no recipe validator")
                elif fence.language in checks and fence.state in {"no marker", "recipe"}:
                    try:
                        checked = checks[fence.language](fence, root)
                    except ValueError:
                        # A new validator can expose a fault in the old page.
                        if not base:
                            raise
                        checked = False
                    if fence.state == "recipe":
                        fence = replace(fence, unchecked_cli=not checked)
                    elif checked:
                        fence = replace(fence, state="checked")
            except (OSError, ValueError) as error:
                raise ValueError(f"{fence.location()}: {error}") from error
            yield fence


def check(root, base):
    def page(name):
        return name.startswith("docs/") and name.endswith(".md")

    checks = validators()
    current = list(scan(root, git_base.tree_texts(root, page), checks))
    counts = Counter((f.language, f.state) for f in current)
    for language in sorted({f.language for f in current}):
        print(language + ": " + ", ".join(f"{s}: {counts[language, s]}" for s in STATES))

    print(f"recipes with unchecked Caliper CLI calls: {sum(f.unchecked_cli for f in current)}")

    commit = git_base.resolve(root, base, "--check")
    before = scan(root, git_base.base_texts(root, commit, page), checks, base=True)
    # Count across the tree. A move must not fail the check.
    previous = Counter((f.page, f.language, f.body) for f in before if f.state == "no marker")
    unmarked = [f for f in current if f.state == "no marker"]
    print(f"no marker: {previous.total()} at {commit}, {len(unmarked)} in docs/")
    if len(unmarked) > previous.total():
        added = []
        for fence in unmarked:
            key = fence.page, fence.language, fence.body
            previous[key] -= 1
            if previous[key] < 0:
                added.append(fence.location())
        raise ValueError("more fences with no marker:\n" + "\n".join(added))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", required=True)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--base", help="commit for the count (default: merge base with origin/main)")
    args = parser.parse_args(argv)
    try:
        check(args.root.resolve(), args.base)
    except (ValueError, OSError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
