"""Preview or stage file moves and literal path updates from tab-separated rules.

Run at the repository root. The first file or prefix match places each path.
A rename expression matches the whole placed path. Unmatched files stay put.
"""

import argparse
import os
import posixpath
import re
import subprocess
import sys
import tempfile
import unicodedata
from dataclasses import dataclass
from pathlib import Path

# A direct script call needs the checkout root to import the shared source list.
if str(Path(__file__).resolve().parents[2]) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.boundaries.native_source import SOURCE_SUFFIXES

# Assets and recordings can contain sequences that look like paths. Keep their bytes intact.
BINARY_SUFFIXES = {
    ".bin", ".calrec", ".jpg", ".mp4", ".npy", ".npz", ".png", ".safetensors",
    ".ttf", ".webm", ".webp", ".woff", ".woff2",
}
INCLUDE = re.compile(r'(^[ \t]*#[ \t]*(?:include|import)[ \t]*)(?:"([^"\n]+)"|<([^>\n]+)>)', re.MULTILINE)
# Match paths without consuming URL schemes, variables or anchors.
PATH = re.compile(r'(?<![\w./@%+~-])(?:/?[\w.@%+~*-]+/)*[\w.@%+~*-]+/?')
CMAKE_VARIABLE_PATH = re.compile(r'\$\{([A-Za-z_][\w]*)\}/([\w./+*-]+)')
CMAKE_SET = re.compile(r'(?im)^\s*set\(\s*(\w+)\s+"?(\$\{\w+\}/[\w./-]+|[\w./-]+)')
CMAKE_FOLDER = re.compile(r'(?im)(^\s*(?:add_subdirectory|include_directories)\(\s*"?)([\w.-]+)(?=["\s)])')
MARKDOWN_LINK = re.compile(r'(\]\(<?|\b(?:href|src)=["\'])([^\s<>"\')]+)')
REPO_LINK = re.compile(r'(https://github\.com/sternbild-org/caliper/(?:blob|tree)/[^/?#]+/)([^\s<>"\')?#]+)')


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
    # A tracked name can contain a wildcard or begin with Git pathspec syntax.
    return subprocess.run(
        ["git", "--literal-pathspecs", *args], input=data, stdout=subprocess.PIPE, check=True
    ).stdout


def validate_path(path):
    # Each field must name one checkout path in Git notation. Tabs and line breaks delimit the rules.
    parts = path.split("/")
    if any(not part or part.casefold() == ".git" or part in {".", ".."} for part in parts):
        raise MoveError(f"Invalid path {path!r}")
    if Path(path).drive or any(ch in path for ch in "\n\r\t\\"):
        raise MoveError(f"Invalid path {path!r}")


def read_rules(filename):
    rules = []
    for number, line in enumerate(Path(filename).read_text(encoding="utf-8").splitlines(), 1):
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 3 or fields[0] not in {"file", "prefix", "rename"}:
            raise MoveError(f"Invalid rule on line {number}")
        kind, source, target = fields
        pattern = None
        if kind == "rename":
            pattern = re.compile(source)
            # Validate replacement groups even when the pattern matches no tracked path.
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
    # NUL separates arbitrary Git names. Only stage zero gives one source per path.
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
    # A case-insensitive volume can also treat composed and decomposed names as the same path.
    return unicodedata.normalize("NFD", path).casefold()


def expand(entries, rules, *, protected=()):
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
            new = old
        # Each placement has one final name. Two rename rules would make it depend on their order.
        matched = [rule for rule in renames if rule.pattern.fullmatch(new)]
        if len(matched) > 1:
            raise MoveError(f"Ambiguous rename for {old} on lines " +
                            ", ".join(str(rule.number) for rule in matched))
        if matched:
            rule = matched[0]
            used.add(rule.number)
            new = rule.pattern.sub(rule.target, new)
        validate_path(new)
        # The move covers project sources. Vendor trees and submodules (mode 160000) use separate updates.
        if new != old and (old in protected or old.startswith("third_party/") or
                           new.startswith("third_party/") or entries[old] == "160000"):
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
    # A stale source or a prefix that hides a later rule can silently omit a requested move.
    unused = [str(rule.number) for rule in rules if rule.number not in used]
    if unused:
        raise MoveError("Unused rules on lines " + ", ".join(unused))
    return mapping


def relpath(path, directory):
    return posixpath.relpath(path, directory or ".")


def join(directory, path):
    return posixpath.normpath(posixpath.join(directory, path))


class References:
    """Resolve original paths before a move changes their scope."""

    def __init__(self, mapping, rules):
        self.files = mapping
        # Only an explicit prefix rule moves a folder. A file move can split one.
        self.folders = {parent.as_posix(): parent.as_posix() for name in mapping for parent in Path(name).parents}
        prefixes = [rule for rule in rules if rule.kind == "prefix"]
        for folder in self.folders:
            for rule in prefixes:
                dest = rule.place(folder + "/")
                if dest is not None:
                    self.folders[folder] = dest.rstrip("/")
                    break

    def target(self, path):
        return self.files.get(path, self.folders.get(path))

    def include(self, old, spelling, quoted):
        # Quoted includes search the source directory before the project include roots.
        local = join(posixpath.dirname(old), spelling)
        if quoted and local in self.files:
            resolved = local
        else:
            resolved = next((join(root, spelling) for root in ("src", "tests")
                             if join(root, spelling) in self.files), None)
        if resolved is None:
            return spelling
        dest = self.files[resolved]
        new_dir = posixpath.dirname(self.files[old])
        if resolved == local and quoted:
            if join(new_dir, spelling) == dest:
                return spelling
        elif resolved == dest:
            return spelling
        if dest.startswith("src/"):
            # Native targets already put src/ on the include path.
            return dest[4:]
        return relpath(dest, new_dir) if quoted else dest

    def replace_include(self, old, match):
        prefix, quoted, angled = match.groups()
        if quoted is not None:
            return f'{prefix}"{self.include(old, quoted, True)}"'
        return f'{prefix}<{self.include(old, angled, False)}>'

    def literal(self, token, old, *, local_first=False, folder=False, extensionless=False):
        if token.startswith("/") or token in {".", "..", ""}:
            return token
        directory = posixpath.dirname(old)
        new_dir = posixpath.dirname(self.files[old])
        trailing = "/" if token.endswith("/") else ""
        path = token.rstrip("/")
        probes = [(join(directory, path), True), (path, False)]
        if not local_first:
            probes.reverse()
        for candidate, relative in probes:
            if "/" not in path and candidate not in self.files and not (folder or trailing):
                continue
            dest = self.target(candidate)
            if dest is None and extensionless and relative:
                # TypeScript imports use the emitted .js suffix even for a .ts source.
                base = candidate.removesuffix(".js")
                for ext in (".ts", ".tsx"):
                    if base + ext in self.files:
                        dest = self.files[base + ext].removesuffix(ext) + candidate[len(base):]
                        break
            if dest is None:
                continue
            if relative:
                if join(new_dir, path) == dest:
                    return token
                value = relpath(dest, new_dir)
                if (extensionless or path.startswith("./")) and not value.startswith("."):
                    value = "./" + value
                return value + trailing
            return dest + trailing
        return token

    def cmake_roots(self, old, text):
        # Resolve only known checkout roots and literal aliases for tracked folders.
        parent = posixpath.dirname(old) or "."
        current = parent if old.endswith("CMakeLists.txt") else "."
        roots = dict.fromkeys(("CMAKE_SOURCE_DIR", "PROJECT_SOURCE_DIR", "CALIPER_ROOT",
                               "_caliper_repo_root", "CALIPER_REPO_ROOT", "Caliper_SOURCE_DIR"), ".")
        roots.update(CMAKE_CURRENT_SOURCE_DIR=current, CMAKE_CURRENT_LIST_DIR=parent,
                     CMAKE_CURRENT_FUNCTION_LIST_DIR=parent)
        for name, value in CMAKE_SET.findall(text):
            var = CMAKE_VARIABLE_PATH.fullmatch(value)
            candidate = join(roots[var[1]], var[2]) if var and var[1] in roots else join(current, value)
            if candidate in self.folders:
                roots[name] = candidate
        return roots

    def cmake_variable(self, match, old, roots):
        variable, path = match.groups()
        if variable not in roots:
            return match[0]
        original_root = roots[variable]
        candidate = join(original_root, path)
        destination = self.target(candidate)
        if destination is None:
            return match[0]
        # An included .cmake file changes the list directory but retains its caller's source directory.
        if variable in {"CMAKE_CURRENT_LIST_DIR", "CMAKE_CURRENT_FUNCTION_LIST_DIR"} or (
                variable == "CMAKE_CURRENT_SOURCE_DIR" and old.endswith("CMakeLists.txt")):
            new_root = posixpath.dirname(self.files[old]) or "."
        else:
            new_root = self.folders.get(original_root, original_root)
        if destination == candidate and new_root == original_root:
            return match[0]
        value = relpath(destination, new_root)
        if path.endswith("/"):
            value += "/"
        return f"${{{variable}}}" + ("/" + value if value != "." else "")

    def rewrite_paths(self, old, content, cmake=False, roots=None):
        extensions = old.endswith((".js", ".mjs", ".ts", ".tsx"))

        def replace(match):
            token = match[0]
            if token.startswith("/") and old == ".gitignore":
                # A leading slash anchors the pattern at the directory of the ignore file.
                return "/" + self.literal(token[1:], old)
            if "/" not in token and "." not in token:
                return token
            # A period at the end of a prose sentence is outside the path.
            name = token.removesuffix(".")
            value = self.literal(name, old, local_first=cmake or token.startswith("."), extensionless=extensions)
            return value + token[len(name):]

        if not cmake:
            return PATH.sub(replace, content)
        # Process variable paths as a single token. Do not scan replacement text.
        parts = []
        end = 0
        for match in CMAKE_VARIABLE_PATH.finditer(content):
            # A following variable or generator expression can change the last path component.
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
        special = []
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

    def special_paths(self, old, text):
        # Apply each resolver once over the original text, with precedence
        # for includes, repository URLs and hyperlinks.
        special = []
        if Path(old).suffix in SOURCE_SUFFIXES:
            for match in INCLUDE.finditer(text):
                special.append((match.start(), match.end(), self.replace_include(old, match)))
            # Test names identify cases in filters and reports, even when a name resembles a path.
            for match in re.finditer(r'^\s*TEST_(?:CASE|SUITE)\s*\(\s*"(?:[^"\\]|\\.)*"', text, re.MULTILINE):
                special.append((match.start(), match.end(), match[0]))
        for match in REPO_LINK.finditer(text):
            special.append((match.start(), match.end(),
                            match[1] + self.literal(match[2], old)))
        if old.endswith((".md", ".html", ".yml")):
            for match in MARKDOWN_LINK.finditer(text):
                if ":" not in match[2]:
                    file, sep, tail = match[2].partition("#")
                    value = self.literal(file, old, local_first=True)
                    special.append((match.start(2), match.end(2), value + sep + tail))
        return special

    def rewrite(self, old, text):
        if old.endswith(".cmake") or posixpath.basename(old) == "CMakeLists.txt":
            return self.cmake(old, text)
        return self.rewrite_outside(old, text, self.special_paths(old, text))


def clean_checkout(entries):
    # The move stages its result. Keep other edits and untracked paths out of that result.
    # Submodule contents belong to a separate index.
    status = git("status", "--porcelain=v1", "-z", "--untracked-files=all", "--ignore-submodules=all")
    if status:
        raise MoveError("The checkout has staged, modified or untracked paths")
    # Only H denotes an ordinary cached entry. Special flags can hide changes from status.
    flags = git("ls-files", "-v", "-z").split(b"\0")[:-1]
    if any(flag[:1] != b"H" for flag in flags):
        raise MoveError("The index has paths with special checkout flags")
    if git("ls-files", "--unmerged"):
        raise MoveError("The index has unmerged entries")
    for path, mode in entries.items():
        if mode != "160000" and not os.path.lexists(path):
            raise MoveError(f"Missing tracked path {path}")


def check_destinations(moves):
    # Git status omits ignored files. Even an old folder can contain files outside the move.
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
            if os.path.lexists(parent) and (parent.is_symlink() or not parent.is_dir()) and not moving_file(parent):
                raise MoveError(f"Destination parent is occupied: {parent}")


def apply(entries, mapping, rules, protected):
    clean_checkout(entries)
    moves = {old: new for old, new in mapping.items() if new != old}
    check_destinations(moves)
    refs = References(mapping, rules)
    changes = {}
    for old, new in mapping.items():
        # Rewrite only regular files, including executables. A symlink can point outside the move.
        if (entries[old] not in {"100644", "100755"} or old in protected or
                old.startswith("third_party/") or Path(old).suffix.lower() in BINARY_SUFFIXES):
            continue
        original = Path(old).read_bytes()
        # ASCII control bytes below space, except text whitespace, can indicate binary data.
        if any(byte < 32 and byte not in b"\t\r\n\f" for byte in original):
            continue
        try:
            text = original.decode("utf-8")
        except UnicodeDecodeError:
            continue
        updated = refs.rewrite(old, text)
        if updated != text:
            changes[new] = original, updated.encode("utf-8")

    # The scan can take time. Recheck the paths before the first change.
    # Move every source out of the way first. This also handles swaps and
    # case-only renames on case-insensitive filesystems.
    clean_checkout(entries)
    check_destinations(moves)
    scratch = Path(tempfile.mkdtemp(prefix=".move-", dir="."))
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
            # A large move can exceed the command line size. NUL separates the names on stdin.
            git("add", "--pathspec-from-file=-", "--pathspec-file-nul",
                data=b"".join(path.encode("utf-8") + b"\0" for path in changes))
    except (OSError, subprocess.CalledProcessError) as error:
        raise MoveError(f"Move stopped after preflight. Inspect the index and {scratch} before resuming.") from error
    scratch.rmdir()
    print(f"Staged {len(moves)} moves and {len(changes)} path rewrites.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("rules", type=Path)
    parser.add_argument("--apply", action="store_true", help="Stage the moves and path updates in a clean checkout")
    args = parser.parse_args()
    try:
        # All rule paths start at the checkout root, where Git reports an empty prefix.
        if git("rev-parse", "--show-prefix") != b"\n":
            raise MoveError("Run from the repository root")
        entries = index_entries()
        rules = read_rules(args.rules)
        # A tracked rules file must retain its original paths to reproduce the move.
        protected = set()
        if args.rules.resolve().is_relative_to(Path.cwd()):
            protected.add(args.rules.resolve().relative_to(Path.cwd()).as_posix())
        mapping = expand(entries, rules, protected=protected)
        if args.apply:
            apply(entries, mapping, rules, protected)
        else:
            for old, new in mapping.items():
                if old != new:
                    print(f"{old}\t{new}")
    except (MoveError, OSError, UnicodeError, re.error, subprocess.CalledProcessError) as error:
        sys.exit(f"File move: {error}")


if __name__ == "__main__":
    main()
