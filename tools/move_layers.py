#!/usr/bin/env python3
"""Expand the layer rules over the Git index and stage the mechanical move.

Run from the repository root. Use --write-map to update the map after a rule
or index change, --check to verify it, and --apply on a clean checkout.
With the move still staged and HEAD at the base, run this version with
--paths to leave the constructed path changes unstaged for separate review.
"""

import argparse
from collections import defaultdict
from dataclasses import dataclass
import os
from pathlib import Path
import posixpath
import re
import subprocess
import sys
import tempfile
import unicodedata


RULES = "tools/codebase-structure-rules.txt"
MAP = "tools/codebase-structure-map.tsv"
MOVE_FILES = {RULES, MAP, "tools/move_layers.py"}
INCLUDE_ROOTS = (
    "src", "src/host", "src/builder/include", "include", "cpp/include",
    "sdk/include", "sdk/testing", "tests", "src/host/instrument_process",
)
SOURCE_ROOTS = {"src/host", "src/builder/include", "src/builder/include/caliper_builder"}
BASE_WORKFLOWS = {f".github/workflows/{name}.yml" for name in ("build", "linux", "sanitizers", "web")}
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".cu", ".h", ".hh", ".hpp", ".inc", ".m", ".mm"}
BINARY_SUFFIXES = {
    ".bin", ".calrec", ".jpg", ".mp4", ".npy", ".npz", ".png", ".safetensors",
    ".ttf", ".webm", ".webp", ".woff", ".woff2",
}
INCLUDE = re.compile(r'(^[ \t]*#[ \t]*(?:include|import)[ \t]*)(?:"([^"\n]+)"|<([^>\n]+)>)', re.M)
# Match paths without consuming URL schemes, variables or anchors.
PATH = re.compile(r'(?<![\w./@%+~-])(?:/?[\w.@%+~*-]+/)*[\w.@%+~*-]+/?')
CMAKE_VARIABLE_PATH = re.compile(r'\$\{([A-Za-z_][\w]*)\}/([\w./+*-]+)')
CMAKE_SET = re.compile(r'(?im)^\s*set\(\s*(\w+)\s+"?(\$\{\w+\}/[\w./-]+|[\w./-]+)')
CMAKE_FOLDER = re.compile(r'(?im)(^\s*(?:add_subdirectory|include_directories)\(\s*"?)([\w.-]+)(?=["\s)])')
CMAKE_GENERATED_HEADER = re.compile(r'\$\{CMAKE_CURRENT_BINARY_DIR\}/generated/([\w./-]+\.h)\b')
CMAKE_TOKEN = re.compile(
    r'(?P<comment>\#(?:\[(?P<equals>=*)\[.*?\](?P=equals)\]|[^\r\n]*))'
    r'|\[(?P<bracket>=*)\[.*?\](?P=bracket)\]|"(?:\\.|[^"\\])*"|[()]|[a-zA-Z_]\w*', re.S
)
MARKDOWN_LINK = re.compile(r'(\]\(<?|\b(?:href|src)=["\'])([^\s<>"\')]+)')
REPO_LINK = re.compile(r'(https://github\.com/sternbild-org/caliper/(?:blob|tree)/[^/?#]+/)([^\s<>"\')?#]+)')
GENERATED_INCLUDE = re.compile(r'(\#include[ \t]+)"(gfx/[^"\n]+)"')
PRIVATE_MODULE = re.compile(r'(?<![\w.])caliper\.(?:agent\.widget|_launch_stages|_controls_spec)\b')
PYTHON_BINDING = re.compile(r'\b_(?:launch_stages|controls_spec)\b')
TEST_MODULE = re.compile(r'(?<![\w.])(?:tests|scripts)(?:\.[a-zA-Z_]\w*)+')
SDIST = re.compile(r'^sdist\.include[ \t]*=[ \t]*\[.*?^\]', re.M | re.S)
WHEEL_PACKAGES = re.compile(r'^wheel\.packages[ \t]*=.*$', re.M)


class MoveError(Exception):
    """The index, rules or checkout cannot support the move."""


@dataclass(frozen=True)
class Rule:
    number: int
    kind: str
    source: str
    target: str
    pattern: re.Pattern | None = None

    def place(self, path):
        if self.kind == "file" and path == self.source:
            return self.target
        if self.kind == "prefix" and path.startswith(self.source):
            return self.target + path[len(self.source):]
        return None


def git(*args, data=None):
    return subprocess.run(
        ["git", "--literal-pathspecs", *args], input=data, stdout=subprocess.PIPE, check=True
    ).stdout


def validate_path(path):
    parts = path.split("/")
    if any(not part or part.casefold() == ".git" or part in {".", ".."} for part in parts):
        raise MoveError(f"Invalid path {path!r}")
    if any(ch in path for ch in "\n\r\t\\"):
        raise MoveError(f"Invalid path {path!r}")


def read_rules():
    rules = []
    for number, line in enumerate(Path(RULES).read_text(encoding="utf-8").splitlines(), 1):
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 3 or fields[0] not in {"file", "prefix", "rename"}:
            raise MoveError(f"Invalid rule on line {number}")
        kind, source, target = fields
        pattern = None
        if kind == "rename":
            pattern = re.compile(source)
            pattern.sub(target, "")
        elif kind == "prefix":
            if not source.endswith("/") or not target.endswith("/"):
                raise MoveError(f"Prefix rule {number} requires two folder paths")
            validate_path(source[:-1])
            validate_path(target[:-1])
        else:
            validate_path(source)
            validate_path(target)
        rules.append(Rule(number, kind, source, target, pattern))
    return rules


def index_entries():
    result = {}
    for record in git("ls-files", "--stage", "-z").split(b"\0")[:-1]:
        header, path = record.decode("utf-8").split("\t", 1)
        mode, _, stage = header.split()
        if stage != "0":
            raise MoveError(f"Unmerged index path {path}")
        validate_path(path)
        result[path] = mode
    return result


def folded(path):
    return unicodedata.normalize("NFD", path).casefold()


def expand(entries, rules):
    placements = [rule for rule in rules if rule.pattern is None]
    renames = [rule for rule in rules if rule.pattern is not None]
    used = set()
    mapping = {}
    destinations = {}
    for old in sorted(entries):
        for rule in placements:
            new = rule.place(old)
            if new is not None:
                used.add(rule.number)
                break
        else:
            raise MoveError(f"No placement rule for {old}")
        matched = [rule for rule in renames if rule.pattern.fullmatch(new)]
        if len(matched) > 1:
            raise MoveError(f"Ambiguous rename for {old} on lines " +
                            ", ".join(str(rule.number) for rule in matched))
        if matched:
            rule = matched[0]
            used.add(rule.number)
            new = rule.pattern.sub(rule.target, new)
        validate_path(new)
        if (old in MOVE_FILES or old.startswith("third_party/") or entries[old] == "160000") and new != old:
            raise MoveError(f"Protected path cannot move: {old}")
        if folded(new) in destinations:
            raise MoveError(f"Destination collision at {new}: {destinations[folded(new)]} and {old}")
        destinations[folded(new)] = old
        mapping[old] = new
    for new in mapping.values():
        for parent in Path(new).parents:
            if folded(parent.as_posix()) in destinations:
                raise MoveError(f"File and folder destination collision at {parent}")
    path_spellings = {}
    for new in mapping.values():
        for parent in Path(new).parents:
            spelling = parent.as_posix()
            if path_spellings.setdefault(folded(spelling), spelling) != spelling:
                raise MoveError(f"Folder spelling collision at {parent}")
    unused = [str(rule.number) for rule in rules if rule.number not in used]
    if unused:
        raise MoveError("Unused rules on lines " + ", ".join(unused))
    return mapping


def map_bytes(mapping):
    return "".join(f"{old}\t{new}\n" for old, new in mapping.items()).encode("utf-8")


def relpath(path, directory):
    return posixpath.relpath(path, directory or ".")


def join(directory, path):
    return posixpath.normpath(posixpath.join(directory, path))


class References:
    """Resolve original paths before a rename changes their scope."""

    def __init__(self, mapping, rules, *, moved=False):
        self.files = mapping
        self.folders = {}
        self.renamed_names = {}
        self.generated_headers = {
            spelling
            for path in (mapping.values() if moved else mapping)
            if path.endswith((".cmake", "CMakeLists.txt")) and not path.startswith("third_party/")
            for spelling in CMAKE_GENERATED_HEADER.findall(Path(path).read_text(encoding="utf-8"))
        }
        folders = defaultdict(set)
        names = defaultdict(set)
        for old, new in mapping.items():
            old_parts = old.split("/")
            new_parts = new.split("/")
            for i in range(1, len(old_parts)):
                keep = len(old_parts) - i
                target = "/".join(new_parts[:-keep]) or "."
                folders["/".join(old_parts[:i])].add(target)
            old_name, new_name = old_parts[-1], new_parts[-1]
            names[old_name].add(new_name)
        for folder, candidates in folders.items():
            if len(candidates) == 1:
                self.folders[folder] = next(iter(candidates))
            else:
                cmake_list = mapping.get(folder + "/CMakeLists.txt")
                if cmake_list is not None:
                    self.folders[folder] = posixpath.dirname(cmake_list)
                elif folder in candidates:
                    self.folders[folder] = folder
                for rule in rules:
                    preferred = rule.place(folder + "/")
                    if preferred is not None:
                        self.folders[folder] = preferred.rstrip("/")
                        break
        for name, candidates in names.items():
            if len(candidates) == 1 and name not in candidates:
                self.renamed_names[name] = next(iter(candidates))
        self.slugs = {old[5:-3]: new[5:-3] for old, new in mapping.items()
                      if old.startswith("docs/") and old.endswith(".md") and old != new}

    def target(self, path):
        if path in self.files:
            return self.files[path]
        return self.folders.get(path)

    def include(self, old, spelling, quoted):
        if spelling.startswith("caliper/"):
            return spelling
        local = join(posixpath.dirname(old), spelling)
        if quoted and local in self.files:
            resolved = local
        else:
            # The order of the original include roots also decides shadowed names.
            roots = INCLUDE_ROOTS + (("tests/ui_piece",) if old.startswith("tests/") else ())
            resolved = next((join(root, spelling) for root in roots
                             if join(root, spelling) in self.files), None)
        if resolved is None and local in self.files and spelling.startswith("."):
            resolved = local
        if resolved is None:
            if spelling.startswith("caliper_builder/") and spelling not in self.generated_headers:
                raise MoveError(f"Unresolved internal include in {old}: {spelling}")
            return spelling
        destination = self.files[resolved]
        if destination.startswith("src/"):
            return destination[4:]
        new_dir = posixpath.dirname(self.files[old])
        if resolved == local:
            if join(new_dir, spelling) == destination:
                return spelling
            return relpath(destination, new_dir)
        if destination != resolved:
            return relpath(destination, new_dir) if quoted else destination
        return spelling

    def replace_include(self, old, match):
        prefix, quoted, angled = match.groups()
        if quoted is not None:
            return f'{prefix}"{self.include(old, quoted, True)}"'
        return f'{prefix}<{self.include(old, angled, False)}>'

    def literal(self, token, old, *, local_first=False, folder=False, slug=False, extensionless=False, names=False):
        if token.startswith(("/", "//")) or token in {".", "..", ""}:
            return token
        directory = posixpath.dirname(old)
        new_dir = posixpath.dirname(self.files[old])
        trailing = "/" if token.endswith("/") else ""
        path = token.rstrip("/")
        explicit_relative = path.startswith(("./", "../"))
        probes = [(join(directory, path), True), (path, False)]
        if not (explicit_relative or local_first):
            probes.reverse()
        for candidate, relative in probes:
            if explicit_relative and not relative:
                continue
            if "/" not in path and candidate not in self.files:
                # A bare folder name is often a target, option or public value.
                if not folder and (relative or not trailing):
                    continue
            dest = self.target(candidate)
            suffix = ""
            if dest is None and extensionless and relative:
                for ext in (".ts", ".tsx", ".js", ".mjs"):
                    if candidate + ext in self.files:
                        dest = self.files[candidate + ext]
                        if dest.endswith(ext):
                            dest = dest[:-len(ext)]
                        break
            if dest is None and relative and candidate.endswith(".html"):
                page = self.files.get(candidate[:-5] + ".md")
                if page is not None:
                    dest = page[:-3]
                    suffix = ".html"
            if dest is None:
                continue
            if relative:
                if join(new_dir, path) == dest + suffix:
                    return token
                value = relpath(dest, new_dir)
                if path.startswith("./") and not value.startswith("."):
                    value = "./" + value
                return value + suffix + trailing
            return dest + suffix + trailing
        if "*" in path and "/" in path[:path.index("*")]:
            prefix, tail = path[:path.index("*")].rsplit("/", 1)
            for _, relative in probes:
                folder = join(directory, prefix) if relative else prefix
                target = self.folders.get(folder)
                if target is not None:
                    if relative:
                        target = relpath(target, new_dir)
                    return target + "/" + tail + path[path.index("*"):] + trailing
        if slug and path in self.slugs:
            return self.slugs[path] + trailing
        if path.startswith("caliper_builder/"):
            target = self.files.get("src/builder/include/" + path)
            if target:
                return target.removeprefix("src/") + trailing
        if old == ".gitignore":
            # Ignore rules also name outputs that have no index entry.
            dirs = path.split("/")
            for n in range(len(dirs) - 1, 0, -1):
                original = "/".join(dirs[:n])
                if original in self.folders:
                    return "/".join([self.folders[original], *dirs[n:]]) + trailing
        if names:
            return self.renamed_names.get(token, token)
        return token

    def cmake_roots(self, old, text):
        parent = posixpath.dirname(old) or "."
        current = parent if old.endswith("CMakeLists.txt") else "."
        roots = dict.fromkeys(("CMAKE_SOURCE_DIR", "PROJECT_SOURCE_DIR", "CALIPER_ROOT",
                               "_caliper_repo_root", "CALIPER_REPO_ROOT", "Caliper_SOURCE_DIR"), ".")
        roots.update(CMAKE_CURRENT_SOURCE_DIR=current, CMAKE_CURRENT_LIST_DIR=parent,
                     CMAKE_CURRENT_FUNCTION_LIST_DIR=parent)
        for name, value in CMAKE_SET.findall(text):
            var = CMAKE_VARIABLE_PATH.fullmatch(value)
            candidate = join(roots[var[1]], var[2]) if var and var[1] in roots else join(current, value)
            if candidate in self.folders or candidate in SOURCE_ROOTS:
                roots[name] = candidate
        return roots

    def cmake_variable(self, match, old, roots):
        variable, path = match.groups()
        if variable not in roots:
            return match[0]
        original_root = roots[variable]
        candidate = join(original_root, path)
        if candidate in SOURCE_ROOTS:
            destination = "src"
        else:
            destination = self.target(candidate)
        if destination is None:
            return match[0]
        if variable in {"CMAKE_CURRENT_LIST_DIR", "CMAKE_CURRENT_FUNCTION_LIST_DIR", "CMAKE_CURRENT_SOURCE_DIR"}:
            new_root = posixpath.dirname(self.files[old]) if original_root != "." else "."
        else:
            new_root = "src" if original_root in SOURCE_ROOTS else self.folders.get(original_root, original_root)
        value = relpath(destination, new_root)
        if path.endswith("/"):
            value += "/"
        return f"${{{variable}}}" + ("/" + value if value != "." else "")

    def rewrite_paths(self, old, content, cmake=False, roots=None):
        slug = old == "docs-theme/hooks/redirects.py"
        extensions = old.endswith((".js", ".mjs", ".ts", ".tsx"))
        def replace(match):
            token = match[0]
            if token.startswith("/") and old == ".gitignore":
                return "/" + self.literal(token[1:], old)
            if "/" not in token and "." not in token:
                return token
            return self.literal(token, old, local_first=cmake or token.startswith("."),
                                slug=slug, extensionless=extensions,
                                names=token.count(".") > 0)

        if not cmake:
            return PATH.sub(replace, content)
        # Process variable paths as a single token. Do not scan replacement text.
        parts = []
        end = 0
        for match in CMAKE_VARIABLE_PATH.finditer(content):
            suffix = content[match.end():]
            value = match[0] if suffix.startswith(("${", "$<")) else self.cmake_variable(match, old, roots)
            parts += [PATH.sub(replace, content[end:match.start()]), value]
            end = match.end()
        parts.append(PATH.sub(replace, content[end:]))
        return CMAKE_FOLDER.sub(
            lambda match: match[1] + self.literal(match[2], old, local_first=True, folder=True),
            "".join(parts),
        )

    def cmake(self, old, text):
        roots = self.cmake_roots(old, text)
        spans = []
        previous = None
        install_depth = 0
        start = 0
        for match in CMAKE_TOKEN.finditer(text):
            token = match[0]
            if match.group("comment"):
                continue
            if install_depth:
                if token == "(":
                    install_depth += 1
                elif token == ")":
                    install_depth -= 1
                    if install_depth == 0:
                        spans.append((start, match.end()))
            elif token == "(" and previous and previous[0].lower() == "install":
                start = previous.start()
                install_depth = 1
            previous = match
        special = [(start, end, text[start:end]) for start, end in spans]
        for match in INCLUDE.finditer(text):
            special.append((match.start(), match.end(), self.replace_include(old, match)))
        return self.rewrite_outside(old, text, special, cmake=True, roots=roots)

    def rewrite_outside(self, old, text, spans, **kwargs):
        parts = []
        end = 0
        for start, stop, value in sorted(spans):
            if start < end:
                continue
            parts += [self.rewrite_paths(old, text[end:start], **kwargs), value]
            end = stop
        parts.append(self.rewrite_paths(old, text[end:], **kwargs))
        return "".join(parts)

    def rewrite(self, old, text):
        if old.endswith(".cmake") or posixpath.basename(old) == "CMakeLists.txt":
            return self.cmake(old, text)

        # Apply each resolver once over the original text, with precedence
        # for includes, repository URLs and hyperlinks.
        special = []
        if Path(old).suffix in SOURCE_SUFFIXES:
            for match in INCLUDE.finditer(text):
                special.append((match.start(), match.end(), self.replace_include(old, match)))
            for match in re.finditer(r'^\s*TEST_(?:CASE|SUITE)\s*\(\s*"(?:[^"\\]|\\.)*"', text, re.M):
                special.append((match.start(), match.end(), match[0]))
        if old == "tools/shaders/generate.py":
            for match in GENERATED_INCLUDE.finditer(text):
                spelling = match[2]
                path = self.files.get("src/host/" + spelling)
                if path is None and "{" in spelling:
                    folder, name = spelling.rsplit("/", 1)
                    dest = self.folders.get("src/host/" + folder)
                    if dest is not None:
                        path = dest + "/" + name
                if path:
                    special.append((match.start(2), match.end(2), path.removeprefix("src/")))
        if old.endswith((".py", ".cpp", ".mm")):
            for match in PRIVATE_MODULE.finditer(text):
                new = match[0].removeprefix("caliper.").replace("agent.widget", "agent.inline_chat")
                new = PYTHON_BINDING.sub(lambda m: self.renamed_names.get(m[0] + ".py", m[0] + ".py")[:-3], new)
                special.append((match.start(), match.end(), "caliper." + new))
        if old.startswith("python/") and old.endswith(".py"):
            for match in PYTHON_BINDING.finditer(text):
                special.append((match.start(), match.end(),
                                self.renamed_names.get(match[0] + ".py", match[0] + ".py")[:-3]))
            if old.startswith("python/caliper/agent/"):
                for match in re.finditer(r'\bfrom (\.widget) import\b', text):
                    special.append((match.start(1), match.end(1), ".inline_chat"))
        for match in REPO_LINK.finditer(text):
            special.append((match.start(), match.end(),
                            match[1] + self.literal(match[2], old)))
        if old.endswith((".py", ".md", ".yml")):
            for match in TEST_MODULE.finditer(text):
                module = match[0].replace(".", "/")
                if module + ".py" in self.files:
                    target = self.files[module + ".py"][:-3].replace("/", ".")
                    special.append((match.start(), match.end(), target))
        if old.endswith((".md", ".html", ".yml")):
            for match in MARKDOWN_LINK.finditer(text):
                if ":" not in match[2]:
                    file, sep, tail = match[2].partition("#")
                    value = self.literal(file, old, local_first=True, slug=True)
                    special.append((match.start(2), match.end(2), value + sep + tail))
        if old in BASE_WORKFLOWS:
            for match in re.finditer(r"^.*\bscripts/sanitizer_expectations\.py.*$", text, re.M):
                if "base_script=" in match[0]:
                    special.append((match.start(), match.end(), match[0]))
        if old == "pyproject.toml":
            for pattern in (SDIST, WHEEL_PACKAGES):
                special.extend((match.start(), match.end(), match[0]) for match in pattern.finditer(text))
        result = self.rewrite_outside(old, text, special)
        if old == "docs-theme/hooks/redirects.py":
            marker = "REDIRECTS: tuple[tuple[str, str, str], ...] = (\n"
            additions = "".join(
                f'    ("{source}", "{target}", "{target.rsplit("/", 1)[-1].replace("-", " ").title()}"),\n'
                for source, target in sorted(self.slugs.items())
            )
            result = result.replace(marker, marker + additions, 1)
        return result


class MovedPaths(References):
    """Resolve constructed paths in the staged move. HEAD still has the original names."""

    def require(self, path):
        target = self.target(path.rstrip("/"))
        if target is None:
            raise MoveError(f"No destination for {path}")
        return target + ("/" if path.endswith("/") else "")

    def parts(self, path, separator=' / ', quote='"'):
        return separator.join(quote + name + quote for name in self.require(path).split('/'))

    def original_tokens(self, old, text, pattern, transform):
        # The move preserves token order. Match by position so two tokens
        # with the same moved spelling can still refer to different originals.
        original = git("show", "HEAD:" + old).decode()
        matches = list(re.finditer(pattern, original))
        if len(matches) != len(re.findall(pattern, text)):
            raise MoveError(f"Different token counts for {old} and {self.files[old]}")
        tokens = iter(matches)
        return re.sub(pattern, lambda m: transform(next(tokens)), text)

    def python_roots(self, old, text):
        new = self.files[old]
        depth, moved = old.count("/"), new.count("/")
        file = "Path(__file__).resolve()"
        # parents[0] is the immediate parent. Package siblings keep their
        # relative paths when the whole package moves down a level.
        if depth != moved:
            root = f"{file}.parents[{moved}]"
            text = text.replace(f"{file}.parents[{depth}]", root)
            text = text.replace(file + ".parent" * (depth + 1), root)
            if old.startswith("scripts/") and new.startswith("tests/commands/"):
                # HERE locates the tools that these tests import, not the test itself.
                tools = root + " / " + self.parts("scripts")
                text = re.sub(r'Path\(__file__\)\.resolve\(\)\.parent\b', tools, text)
            elif "HERE = " + file + ".parent" in text:
                text = text.replace(f"HERE.parents[{depth - 1}]", f"HERE.parents[{moved - 1}]")
                text = text.replace("ROOT = HERE" + ".parent" * depth, f"ROOT = HERE.parents[{moved - 1}]")
            elif "here = " + file + ".parent" in text:
                text = text.replace(f"here.parents[{depth - 1}]", f"here.parents[{moved - 1}]")
                text = text.replace(f"len(here.parents) > {depth - 1}", f"len(here.parents) > {moved - 1}")
            elif "HERE = os.path.dirname(" in text:
                def above(n):
                    return "os.path.dirname(" * n + "HERE" + ")" * n
                text = re.sub(re.escape(above(depth)) + r',\s*"python"',
                              above(moved) + ", " + self.parts("python", ", "), text)

        if ' / "bench" / ' in text and old.startswith("python/tests/"):
            # The benchmarks no longer share a package root with these tests.
            bench = self.require("python/bench")
            text = text.replace(f'{file}.parents[{depth - 1}] / "bench"',
                                f'{file}.parents[{moved}] / ' + self.parts("python/bench"))
            text = text.replace('BENCH.parents[1]', f'BENCH.parents[{len(bench.split("/"))}] / ' + self.parts("python"))

        # The source copy uses the moved name. The installed copies use
        # SCOPE_FILE, whose public spelling is part of the install rules.
        if '"commands" / SCOPE_FILE' in text:
            scope = re.search(r'^SCOPE_FILE = ("[^"]+")$', text, re.M)
            if not scope:
                raise MoveError(f"Missing scope file name in {new}")
            text = text.replace('"commands" / SCOPE_FILE', '"commands" / ' + scope[1])
        return text

    def python(self, old, text):
        new = self.files[old]
        text = self.python_roots(old, text)
        if new.startswith(("tests/commands/tools/", "tests/install/")):
            # Command names and site URLs are relative to the fixture. Only
            # restore spellings that the first pass made relative to this file.
            original = git("show", "HEAD:" + old).decode()
            pattern = r'(?<![\w./-])(?:[\w-]+\.(?:py|sh)\b|\.\./(?:docs|examples)/)'
            for token in sorted(set(re.findall(pattern, original))):
                relative = self.literal(token, old, local_first=True)
                if relative != token:
                    text = re.sub(r"(?<![\w./-])" + re.escape(relative), token, text)

        if new.startswith("tests/commands/tools/"):
            # The version fixture declares its own copy paths. The code and
            # environment scans instead discover files under repository roots.
            versions = re.search(r'SAMPLE_VERSIONS_TOML = """(.*?)"""', text, re.S)
            copies = set(re.findall(r'file = "([^"]+)"', versions[1])) if versions else set()

            def fixture(m):
                if m[0] in copies:
                    return m[0]
                return self.require(m[1]) + m[2]

            roots = "python/caliper|sdk/include|src/builder/blueprint"
            if posixpath.basename(old).startswith("test_registry"):
                roots += r"|python|include|sdk(?=/[\w-]+\.hpp)"
            text = re.sub(rf'(?<![\w./!-])({roots})(/[\w./-]+)', fixture, text)
            for folder in ("src/builder/loaders", "src/host/ui_piece"):
                text = text.replace("/" + folder + "/", "/" + self.require(folder) + "/")

            text = re.sub(r"(?m)^\.\./(test_\w+\.cpp)(?=:\d+:)", lambda m: "../" + self.require("tests/" + m[1]), text)

        # The prefix comparison must include every component of the web root.
        web = "python/caliper/_web"
        for op in ("==", "!="):
            text = text.replace(f'.parts[:{len(web.split("/"))}] {op} ("python", "caliper", "_web")',
                                f'.parts[:{len(self.require(web).split("/"))}] {op} ({self.parts(web, ", ")})')
        text = re.sub(r'Path\("src"\) / "host" / "gfx" / "shaders"',
                      lambda m: self.parts("src/host/gfx/shaders").replace('"src"', 'Path("src")'), text)
        if "AGENT_DIR.parent" in text:
            # Commands and the sidecar now share only the source root.
            relative = relpath(self.require("src/builder/commands"), self.require("src/builder/agent"))
            steps = relative.split("/")
            up = steps.count("..")
            target = f"AGENT_DIR.parents[{up - 1}]" + "".join(f' / "{part}"' for part in steps[up:])
            text = text.replace('AGENT_DIR.parent / "commands"', target)
        return text

    def build_paths(self, old, text):
        # Standalone builder projects already compute their own repository root.
        root = "_caliper_repo_root" if old.startswith("src/builder/") else "CMAKE_SOURCE_DIR"
        text = re.sub(r'CALIPER_BUILDER_SOURCE_DIR="[^"]+"', 'CALIPER_TEST_SOURCE_ROOT="${' + root + '}"', text)

        def surface(m):
            dest = self.require(join(posixpath.dirname(old), m[1]))
            if posixpath.dirname(dest) == posixpath.dirname(self.files[old]):
                return "${_surface_dir}/" + posixpath.basename(dest)
            return "${CMAKE_SOURCE_DIR}/" + dest

        text = re.sub(r'\$\{_surface_dir\}/([\w.]+)', surface, text)
        text = re.sub(r'(\$\{CMAKE_SOURCE_DIR\}/)(src/host/renderer/shaders|python/caliper/_web)/(?=\$|\*)',
                      lambda m: m[1] + self.require(m[2]) + "/", text)
        # These variables name checkout roots. Install destinations and
        # paths relative to a build directory use different namespaces.
        return re.sub(r'(\$\{(?:REPO|_CALIPER_AUDIO_ROOT|_caliper_programs_repo_root|CALIPER_SOURCE_DIR)\}/)'
                      r'(src/host(?:/net/|/audio/[\w.]+)?|include|python/src/[\w.]+|tests/test_[\w.]+|scripts/[\w.]+)',
                      lambda m: m[1] + ("src" if m[2] in SOURCE_ROOTS else self.require(m[2])), text)

    def source(self, old, text):
        depth, moved = old.count("/"), self.files[old].count("/")
        if depth != moved:
            text = text.replace("file_path.parent_path()" + ' / ".."' * depth + ")",
                                "file_path.parent_path()" + ' / ".."' * moved + ")")
            text = text.replace("(cur / file_path)" + ".parent_path()" * (depth + 1),
                                "(cur / file_path)" + ".parent_path()" * (moved + 1))
        # References to the containing graphics module follow its split.
        if posixpath.dirname(old) == "src/host/gfx":
            text = re.sub(r"src/host/gfx/(?= )", posixpath.dirname(self.files[old]) + "/", text)
        # Builder tests use a repository root because the modules now span
        # layers. The old builder root was two levels below the repository.
        if "CALIPER_BUILDER_SOURCE_DIR" in text:
            text = re.sub(r'(fs::path\((?:builder|CALIPER_BUILDER_SOURCE_DIR)\))'
                          r'(?:\.parent_path\(\)| / "\.\."){2}', r'\1', text)
            text = re.sub(r'''((?:std::string\(CALIPER_BUILDER_SOURCE_DIR\)|builder|sys\.argv\[1\])\s*\+\s*["']/)([\w./]+)''',
                          lambda m: m[1] + self.require("src/builder/" + m[2]), text)
            text = text.replace("CALIPER_BUILDER_SOURCE_DIR", "CALIPER_TEST_SOURCE_ROOT")
        return re.sub(r'(std::string\(CALIPER_TEST_SOURCE_ROOT\) \+ "/)(tests/[\w./]+)',
                      lambda m: m[1] + self.require(m[2]), text)

    def javascript(self, old, text):
        # Node resolves a relative import from the importer. TypeScript uses
        # the emitted .js extension even when the tracked source ends in .ts.
        before = posixpath.dirname(old)
        after = posixpath.dirname(self.files[old])

        pattern = r"""(\b(?:from |import\()["'])([^"'\n]+)"""

        def module(m):
            prefix, spelling = m.groups()
            if not spelling.startswith(("./", "../")):
                return m[0]
            path = join(before, spelling)
            if path.endswith(".js"):
                base = path.removesuffix(".js")
                source = next((base + ext for ext in (".ts", ".d.ts", ".js") if base + ext in self.files), None)
                if not source:
                    raise MoveError(f"Unknown JavaScript import {spelling} in {old}")
                target = self.files[source].removesuffix(source[len(base):]) + ".js"
            elif "/node_modules/" in path:
                target = path
            else:
                target = self.require(path)
            value = relpath(target, after)
            return prefix + (value if value.startswith(".") else "./" + value)

        text = self.original_tokens(old, text, pattern, module)

        def join_parts(m):
            path = "/".join(re.findall("'([^']+)'", m[2]))
            return m[1] + self.parts(path, ", ", "'")

        text = re.sub(r"((?:path\.(?:join|resolve)\((?:REPO|repoRoot|here, '\.\.', '\.\.')|at\('\.\.'), )"
                      r"('(?:python|scripts|include|src|tests)'(?:, '[\w.-]+')*)", join_parts, text)

        wire = "tests/fixtures/wire_v3"
        return re.sub(r"(join\(fixtures, ')(\.\./[\w./]+)",
                      lambda m: m[1] + relpath(self.require(join(wire, m[2])), self.require(wire)), text)

    def components(self, old, text):
        # Match the root as well as the components. Workspaces, virtual
        # environments and installed packages have their own directory names.
        new = self.files[old]
        depth = new.count("/")
        if new.endswith(".py"):
            roots = (r"ROOT|REPO|REPO_ROOT|checkout|root|Path\(a\.root\)|"
                     rf"Path\(__file__\)\.resolve\(\)\.parents\[{depth}\]|"
                     rf"(?:here|HERE)\.parents\[{depth - 1}\]|AGENT_DIR\.parents\[{depth - 2}\]")
            text = re.sub(r'(os\.path\.join\((?:root|ROOT), )"python"',
                          lambda m: m[1] + self.parts("python", ", "), text)
        else:
            roots = (r"src|source|built|p|dir|repo_root|fs::path\((?:builder|source|CALIPER_TEST_SOURCE_ROOT)\)|"
                     r'fs::path\(exe\) / "\.\."|fs::path\(dir\) / "src"|std::filesystem::path\(CALIPER_TEST_SOURCE_ROOT\)')

        def resolve(m):
            return m[1] + self.parts("/".join(re.findall(r'"([^"]+)"', m[2])))

        # A workspace can also have a scripts folder.
        text = re.sub(r'(\b(?:ROOT|REPO|REPO_ROOT|checkout) / )("scripts"|"include" / "caliper")', resolve, text)
        return re.sub(rf'(\b(?:{roots}) / )'
                      r'("python"(?: / "bench")?|"tests" / "(?:fixtures|gpu_programs|cpp_install)"|'
                      r'"src" / "builder" / "(?:agent|operators|commands)"|'
                      r'"src" / "host" / (?:"gfx" / "shaders"|"demos\.gen\.json"))', resolve, text)

    def constructed(self, old, text):
        new = self.files[old]
        if new.endswith(".py"):
            text = self.components(old, self.python(old, text))
        elif new.endswith((".cmake", "CMakeLists.txt")):
            text = self.build_paths(old, text)
        elif Path(new).suffix in SOURCE_SUFFIXES:
            text = self.components(old, self.source(old, text))
        elif new.endswith((".mjs", ".ts")):
            text = self.javascript(old, text)

        if new.endswith((".py", ".toml")):
            # These links appear in a generated page, relative to its section.
            text = re.sub(r"(\]\(\.\./)([\w/-]+\.md)",
                          lambda m: m[1] + self.slugs.get(m[2][:-3], m[2][:-3]) + ".md", text)
        # Prose uses a period after a path. Only index entries are file references.
        text = re.sub(r'(?<![\w./-])((?:src/host|src/builder|tests|scripts|python|include)/[\w./-]*\w)(?=\.(?![\w/]))',
                      lambda m: self.files.get(m[1], m[1]), text)
        if new.endswith((".ts", ".py", ".yml")):
            text = re.sub(r"(?<![\w./-])(python/caliper(?:/_web)?|tests/draw_parity/dashboard)(?=\.\W)",
                          lambda m: self.require(m[1]), text)
        # The shader manifest and the compile probes use header spellings
        # relative to the source include root, including synthetic hand files.
        if new.endswith((".py", ".yml")):
            text = re.sub(r'(?<=")gfx/(shaders|colormap_ref\.h)\b',
                          lambda m: self.require("src/host/" + m[0]).removeprefix("src/"), text)
        text = re.sub(r'\b(PYTHONPATH(?:=|: ))(scripts|python)\b', lambda m: m[1] + self.require(m[2]), text)
        text = re.sub(r'(?<![\w.-])(src/builder/(?:mcp|acp)|src/host/blueprint_runtime)(?=/caliper[-_])',
                      lambda m: self.require(m[1]), text)
        text = re.sub(r'((?:cmake-build-[\w-]+|"\$(?:ROOT|BUILD)")/)python\b',
                      lambda m: m[1] + self.require("python"), text)
        if new.startswith(".github/") and new.endswith(".yml"):
            # Web CI uses the shared colormap fixtures.
            shaders = posixpath.dirname(self.require("tests/shaders/colormap_cases.h"))
            text = text.replace("tests/shaders/**", shaders + "/**")
            text = re.sub(r"(?m)^(\s+)(python/caliper/_web)/", lambda m: m[1] + self.require(m[2]) + "/", text)
            text = text.replace('{os.getcwd()}/python', '{os.getcwd()}/' + self.require("python"))
            text = re.sub(r'(?<=-I)(src/host|sdk/include|include)\b',
                          lambda m: "src" if m[1] in SOURCE_ROOTS else self.require(m[1]), text)
        # Use the original token for a test name or a workspace path. Neither
        # denotes a file in the repository, even if a prefix names a folder.
        if new.endswith(".spec.ts"):
            title = r"""\btest\(\s*(?:'(?:[^'\\]|\\.)*'|"(?:[^"\\]|\\.)*")"""
            text = self.original_tokens(old, text, title, lambda m: m[0])
        if new.endswith(".cpp") and re.search(r'"[\w.-]+//', text):
            text = self.original_tokens(old, text, r'"[\w.-]+//[\w./-]+"', lambda m: m[0])
        return text


def constructed_paths(entries, rules):
    base = {record.split("\t", 1)[1]: record.split(" ", 1)[0]
            for record in git("ls-tree", "-rz", "HEAD").decode().split("\0")[:-1]}
    mapping = expand(base, rules)
    if Path(MAP).read_bytes() != map_bytes(mapping) or {mapping[p]: mode for p, mode in base.items()} != entries:
        raise MoveError("Run --paths after --apply, with the original index map and base HEAD")
    git("diff", "--quiet", "--ignore-submodules=all")
    refs = MovedPaths(mapping, rules, moved=True)
    changes = {}
    # Run generators separately from their updated sources.
    for old, new in mapping.items():
        if (old in MOVE_FILES or old.startswith("third_party/") or entries[new] not in {"100644", "100755"} or
                new.startswith(("docs/reference/", "sdk/python/caliper/_web/")) or "/generated/" in new or
                ".gen." in new or "_gen." in new):
            continue
        if not new.endswith((".cpp", ".mm", ".h", ".py", ".ts", ".mjs", ".md", ".yml",
                             ".toml", ".sh", ".cmake", "CMakeLists.txt")):
            continue
        text = Path(new).read_bytes().decode("utf-8")
        updated = refs.constructed(old, text)
        if text != updated:
            if new.endswith(".py"):
                compile(updated, new, "exec")
            changes[new] = updated
    for new, updated in changes.items():
        Path(new).write_bytes(updated.encode("utf-8"))
        print(new)


def clean_checkout(entries):
    status = git("status", "--porcelain=v1", "-z", "--untracked-files=all", "--ignore-submodules=all")
    if status:
        raise MoveError("The checkout has staged, modified or untracked paths")
    flags = git("ls-files", "-v", "-z").split(b"\0")[:-1]
    if any(flag[:1] != b"H" for flag in flags):
        raise MoveError("The index has paths with special checkout flags")
    if git("ls-files", "--unmerged"):
        raise MoveError("The index has unmerged entries")
    for path, mode in entries.items():
        if mode != "160000" and not os.path.lexists(path):
            raise MoveError(f"Missing tracked path {path}")


def check_destinations(moves):
    moving = {folded(path): os.lstat(path) for path in moves}
    old_folders = {folded(str(parent)) for old in moves for parent in Path(old).parents}

    def moving_file(path):
        original = moving.get(folded(path.as_posix()))
        return original is not None and os.path.samestat(original, path.lstat())

    for target in moves.values():
        destination = Path(target)
        if os.path.lexists(destination) and not moving_file(destination):
            if destination.is_symlink() or not destination.is_dir() or folded(target) not in old_folders:
                raise MoveError(f"Destination is occupied: {target}")
            for path in destination.rglob("*"):
                known = (folded(path.as_posix()) in old_folders if path.is_dir() and
                         not path.is_symlink() else moving_file(path))
                if not known:
                    raise MoveError(f"Destination contains a path outside the move: {path}")
        for parent in destination.parents:
            if os.path.lexists(parent) and (parent.is_symlink() or not parent.is_dir()):
                if not moving_file(parent):
                    raise MoveError(f"Destination parent is occupied: {parent}")


def apply(entries, mapping, rules):
    clean_checkout(entries)
    moves = {old: new for old, new in mapping.items() if new != old}
    check_destinations(moves)
    refs = References(mapping, rules)
    changes = {}
    for old, new in mapping.items():
        if (entries[old] not in {"100644", "100755"} or old in MOVE_FILES or
                old.startswith("third_party/") or Path(old).suffix.lower() in BINARY_SUFFIXES):
            continue
        original = Path(old).read_bytes()
        if any(byte < 32 and byte not in b"\t\r\n\f" for byte in original):
            continue
        try:
            text = original.decode("utf-8")
        except UnicodeDecodeError:
            continue
        updated = refs.rewrite(old, text)
        if updated != text:
            changes[new] = original, updated.encode("utf-8")

    # Move every source out of the way first. This also handles swaps and
    # case-only renames on case-insensitive filesystems.
    clean_checkout(entries)
    check_destinations(moves)
    scratch = Path(tempfile.mkdtemp(prefix=".layer-move-", dir="."))
    try:
        for i, old in enumerate(moves):
            git("mv", "--", old, str(scratch / str(i)))
        for folder in sorted({Path(old).parent for old in moves}, key=lambda path: (-len(path.parts), path)):
            while folder != Path("."):
                try:
                    folder.rmdir()
                except OSError:
                    break
                folder = folder.parent
        for i, new in enumerate(moves.values()):
            Path(new).parent.mkdir(parents=True, exist_ok=True)
            git("mv", "--", str(scratch / str(i)), new)
        for path, (original, content) in changes.items():
            if Path(path).read_bytes() != original:
                raise MoveError(f"Path changed after preflight: {path}. Inspect the staged changes.")
            Path(path).write_bytes(content)
        if changes:
            git("add", "--pathspec-from-file=-", "--pathspec-file-nul",
                data=b"".join(path.encode("utf-8") + b"\0" for path in changes))
    except (OSError, subprocess.CalledProcessError) as error:
        raise MoveError(f"Move stopped after preflight. Inspect the index and {scratch} before resuming.") from error
    scratch.rmdir()
    print(f"Staged {len(moves)} moves and {len(changes)} path rewrites.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--write-map", action="store_true")
    action.add_argument("--check", action="store_true")
    action.add_argument("--apply", action="store_true")
    action.add_argument("--paths", action="store_true")
    args = parser.parse_args()
    try:
        if git("rev-parse", "--show-prefix") != b"\n":
            raise MoveError("Run from the repository root")
        entries = index_entries()
        rules = read_rules()
        if args.paths:
            return constructed_paths(entries, rules)
        mapping = expand(entries, rules)
        expected = map_bytes(mapping)
        if args.write_map:
            Path(MAP).write_bytes(expected)
        elif not Path(MAP).is_file() or Path(MAP).read_bytes() != expected:
            raise MoveError("Map drift. Run --write-map and review the result")
        if args.apply:
            apply(entries, mapping, rules)
        else:
            print(f"{len(mapping)} indexed paths, {sum(old != new for old, new in mapping.items())} moves.")
    except (MoveError, OSError, UnicodeError, re.error, subprocess.CalledProcessError) as error:
        sys.exit(f"Layer move: {error}")


if __name__ == "__main__":
    main()
