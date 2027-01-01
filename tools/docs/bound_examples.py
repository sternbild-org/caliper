#!/usr/bin/env python3
"""Check fenced examples in docs/ against their sources and a Git base.

Each invocation reads its own pages and validators. A bad example raises
ValueError with its location. The checker never executes a page or an include.
"""

import argparse
import ast
import sys
import tomllib
from collections import Counter
from dataclasses import replace
from pathlib import Path

import yaml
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
        if target["start"]:
            raise ValueError("use a named section instead of line numbers")
        paths.add(Path(target["path"]))
    if paths and (inline or len(paths) != 1):
        raise ValueError("an include needs one file and no inline code")
    return next(iter(paths), None)


def collect_test_sources(root):
    """Read declared inputs without executing tests or inferring coverage from their bodies."""
    files = set(git_base.tree_files(root))
    sources = set()
    for name in files:
        path = Path(name)
        if "tests" not in path.parts or not path.name.startswith("test_"):
            continue
        if path.suffix in {".py", ".c", ".cpp", ".h", ".cmake"}:
            sources.add(path)
        if path.match("test_*_examples.py"):
            # Each collector uses its module-level EXAMPLES glob for discovery.
            for node in ast.parse((root / path).read_text(encoding="utf-8")).body:
                if isinstance(node, ast.Assign) and any(
                    isinstance(t, ast.Name) and t.id == "EXAMPLES" for t in node.targets
                ):
                    sources.update(p.relative_to(root) for p in root.glob(ast.literal_eval(node.value)))

    manifest = root / "tools/docs/example_sources.toml"
    if manifest.is_file():
        with manifest.open("rb") as stream:
            for owner, inputs in tomllib.load(stream).items():
                for name in (owner, *inputs):
                    if name not in files or not (root / name).is_file():
                        raise ValueError(f"{manifest.relative_to(root)}: missing file {name}")
                sources.update(map(Path, inputs))
    return sources


def workflow_sources(root):
    """Use Git glob pathspecs, as the scope job in queue.yml does."""
    for name in ("docs.yml", "pages.yml"):
        path = root / ".github/workflows" / name
        # BaseLoader keeps the workflow key "on" as text.
        workflow = yaml.load(path.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
        try:
            if name == "docs.yml":
                patterns = workflow["jobs"]["scope"]["with"]["filter"].split()
            else:
                patterns = workflow["on"]["push"]["paths"]
        except (KeyError, TypeError, AttributeError) as error:
            raise ValueError(f"{name}: missing workflow path filter") from error
        if not patterns or not isinstance(patterns, list):
            raise ValueError(f"{name}: expected a list of workflow paths")
        paths = git_base.git(root, "--glob-pathspecs", "ls-files", "-z", "--cached", "--others",
                             "--exclude-standard", "--", *patterns)
        yield name, set(paths.decode().split("\0"))


def scan(root, pages, checks, *, base=False):
    snippets = Markdown(
        extensions=["pymdownx.snippets"],
        extension_configs={"pymdownx.snippets": {"base_path": [str(root)], "check_paths": True}},
    ).preprocessors["snippet"]
    tests = set() if base else collect_test_sources(root)
    workflows = None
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
                        if (source.is_absolute() or ".." in source.parts
                                or source not in tests or not (root / source).is_file()):
                            raise ValueError(f"{source} is missing or has no test owner")
                        # Resolve each selection while the opening fence still has a page and line.
                        try:
                            lines = snippets.run(fence.body.splitlines())
                        except SnippetMissingError as error:
                            raise ValueError(f"{source}: {error}") from error
                        if fence.language == "mermaid":
                            # The site parses the selected lines, even for a partial include.
                            checks[fence.language](replace(fence, body="\n".join(lines)), root)
                        if workflows is None:
                            workflows = dict(workflow_sources(root))
                        for name, paths in workflows.items():
                            if source.as_posix() not in paths:
                                raise ValueError(f"{source} does not match the paths in {name}")
                elif fence.state == "recipe" and fence.language not in shell.LANGUAGES:
                    # A data validator can parse the body but cannot check commands.
                    raise ValueError("this language has no recipe validator")
                elif fence.language in checks and (
                    fence.state in {"no marker", "recipe"} or fence.language in {"json", "mermaid", "toml"}
                ):
                    try:
                        checked = checks[fence.language](fence, root)
                    except ValueError:
                        # A new validator can expose a fault in the old page.
                        if not base:
                            raise
                        checked = False
                    if fence.state == "recipe":
                        fence = replace(fence, unchecked_cli=not checked)
                    elif checked and fence.state == "no marker":
                        fence = replace(fence, state="checked")
            except (OSError, ValueError) as error:
                raise ValueError(f"{fence.location()}: {error}") from error
            yield fence


def check(root, base):
    def page(name):
        return name.startswith("docs/") and name.endswith(".md")

    commit = git_base.resolve(root, base, "--check")
    with validators() as checks:
        current = list(scan(root, git_base.tree_texts(root, page), checks))
        before = scan(root, git_base.base_texts(root, commit, page), checks, base=True)
        # Count across the tree. A move must not fail the check.
        previous = Counter((f.page, f.language, f.body) for f in before if f.state == "no marker")

    counts = Counter((f.language, f.state) for f in current)
    for language in sorted({f.language for f in current}):
        print(language + ": " + ", ".join(f"{s}: {counts[language, s]}" for s in STATES))

    print(f"recipes with unchecked Caliper CLI calls: {sum(f.unchecked_cli for f in current)}")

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
