"""Read one Module Map table from the source folder named in its marker."""

import ast
import re
from collections import Counter, defaultdict
from collections.abc import Collection
from pathlib import Path

from tools.boundaries import check_layout, git_base
from tools.docs.readers import Table
from tools.navigation.code_lookup import CPP_HEADERS
from tools.registry.registry_markdown import md_code

# Layout also checks CMake drivers. The map describes source components only.
SOURCES = (check_layout.SOURCES - {".cmake"}) | {".wgsl", ".luau", ".html", ".comp"}
OS_SUFFIXES = {"mac", "win", "linux", "posix", "web"}


def module_files(module: Path, root: Path):
    """Keep the tests and platform implementations with their module."""
    for name in git_base.tree_files(root):
        if not name.startswith(module.as_posix() + "/"):
            continue
        file = Path(name)
        if file.suffix not in SOURCES or not (root / file).is_file() or (root / file).is_symlink():
            continue
        if module == Path("src/compute/device") and any(folder in file.parents for folder in check_layout.ADAPTERS):
            continue
        yield file


def is_test(file: Path) -> bool:
    return "tests" in file.parts or "test" in file.parts


def component(file: Path, stems: Collection[str]) -> str:
    """Use the root names in Platform Files and Test Files. Keep an unmatched test intact."""
    name = file.stem
    if file.name.endswith((".d.luau", ".d.ts")):
        name = name.removesuffix(".d")
    if is_test(file):
        name = name.removeprefix("test_")
        if file.suffix == ".py":
            name = name.removesuffix("_test")
            if name not in stems and "_" + name in stems:
                return "_" + name
        if file.suffix in check_layout.WEB:
            name = name.removesuffix(".spec").removesuffix(".node").removesuffix(".test")
    # A test first belongs to its product component. A standalone test can
    # have its own platform files, in which case the root keeps test_.
    for stem in (name, file.stem):
        base, _, suffix = stem.rpartition("_")
        if base in stems and (suffix in OS_SUFFIXES or (suffix == "internal" and file.suffix in CPP_HEADERS)):
            return base
        if stem in stems:
            return stem
    return file.stem


def group_files(files: list[Path]):
    stems = {file.stem for file in files}
    # Some operations have only OS implementations. A lone suffix has no
    # matching file and stays part of the name.
    platforms = Counter()
    for stem in stems:
        base, _, suffix = stem.rpartition("_")
        if base and suffix in OS_SUFFIXES:
            platforms[base] += 1
    stems.update(base for base, count in platforms.items() if count > 1)
    groups = defaultdict(list)
    for file in files:
        groups[component(file, stems)].append(file)
    return groups


def package_groups(module: Path, tests: Path, root: Path):
    """A name in a shared test folder identifies a component only if it has one match."""
    folders = defaultdict(list)
    for file in module_files(tests.parent, root):
        if tests in file.parents:
            folders[tests].append(file)
            continue
        # Module Map names the source folders of each package. The WebAssembly
        # project has its own tests and _web holds copies of the browser bundles.
        if file.parts[0] == "web" and file.parts[1] != "src":
            continue
        folder = Path(*file.parent.parts[:3])
        if folder == Path("sdk/python/caliper"):
            if file.parts[3] == "_web":
                continue
            if file.parts[3] in {"agent", "interp"}:
                folder /= file.parts[3]
        folders[folder].append(file)

    shared = folders.pop(tests, [])
    sources = {folder: group_files(files) for folder, files in folders.items()}
    standalone = []
    for file in shared:
        matches = [groups[key] for groups in sources.values() if (key := component(file, groups)) in groups]
        if len(matches) == 1:
            matches[0].append(file)
        else:
            standalone.append(file)
    return group_files(standalone) if module == tests else sources.get(module, {})


def components(module: Path, root: Path):
    if module.parts[:2] in {("sdk", "python"), ("sdk", "js")}:
        groups = package_groups(module, Path(*module.parts[:2], "tests"), root)
    elif module.parts[:2] in {("web", "src"), ("web", "test")}:
        groups = package_groups(module, Path("web/test"), root)
    else:
        groups = group_files(list(module_files(module, root)))
    for key, members in sorted(groups.items()):
        # The shared header supplies the contract even if an implementation sorts first.
        members.sort(key=lambda f: (is_test(f), f.suffix not in CPP_HEADERS, f.stem != key, f))
        yield key, members


def top_comment(file: Path, text: str) -> str:
    if file.suffix == ".py":
        try:
            return ast.get_docstring(ast.parse(text, filename=str(file))) or ""
        except SyntaxError as error:
            raise ValueError(f"{file}:{error.lineno}: {error.msg}") from error

    text = text.lstrip()
    # Older headers put the file comment just after the include guard.
    first, _, rest = text.partition("\n")
    if ((file.suffix in CPP_HEADERS and first.strip() == "#pragma once")
            or (file.suffix == ".luau" and first.strip() == "--!strict")):
        text = rest.lstrip()
    if text.startswith("/*"):
        body, end, _ = text[2:].partition("*/")
        if not end:
            raise ValueError(f"{file}: unclosed file comment")
        return "\n".join(line.lstrip().removeprefix("*") for line in body.splitlines())
    if file.suffix == ".html" and text.startswith("<!--"):
        return text[4:].partition("-->")[0]
    prefix = {".luau": "--", ".sh": "#"}.get(file.suffix, "//")
    if text.startswith(("///", "//!")):
        prefix = text[:3]
    lines = []
    for line in text.splitlines():
        line = line.lstrip()
        if not line.startswith(prefix):
            break
        lines.append(line.removeprefix(prefix))
    return "\n".join(lines)


def description(source: Path, root: Path) -> tuple[str, str]:
    text = (root / source).read_text(encoding="utf-8-sig")
    # A line of one repeated sign frames the comment and is not a part of its text.
    lines = [line for line in top_comment(source, text).splitlines() if not re.fullmatch(r"\s*([=*-])\1+\s*", line)]
    # A title line that an empty line follows is a sentence of its own.
    if len(lines) > 1 and re.search(r"[^\s.:!?]\s*$", lines[0]) and not lines[1].strip():
        lines[0] = lines[0].rstrip() + "."
    comment = " ".join(" ".join(lines).split())
    # A period inside a file name or a qualified name does not end the sentence.
    end = re.search(r"\S[.!?](?= |$)", comment)
    if not end:
        raise ValueError(f"{source}: missing purpose sentence in the file comment")
    return comment[:end.end()], comment[end.end():].strip()


def prose(text: str) -> str:
    """Keep patterns and subscripts literal in Markdown outside code spans."""
    def escape(match):
        span = match[1]
        if span is None:
            return "\\" + match[0]
        # The table writer escapes HTML. In a code span the browser would
        # display the entity names instead of the original characters.
        return span if any(c in span for c in "<>&") else match[0]

    return re.sub(r"`([^`]+)`|[\\*\[\]_]", escape, text)


def read(name: str, root: Path) -> Table:
    module = Path(name)
    if not module.parts or module.parts[0] not in {"src", "sdk", "web"} or ".." in module.parts:
        raise ValueError(f"unknown module folder {name!r}")
    rows = []
    sources = []
    for key, members in components(module, root):
        purpose, contract = description(members[0], root)
        paths = ", ".join(md_code(file.as_posix()) for file in members)
        rows.append((key, prose(purpose), paths, prose(contract)))
        sources.extend(members)
    if not rows:
        raise ValueError(f"{module}: no source files")
    return Table(("Component", "Purpose", "Files", "Contract"), rows, sources, code={"Component"})
