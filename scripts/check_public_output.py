"""Collect public text for Identity after the isolated Pages build exits.

Only this process writes the numbered inputs. It receives no deny list.
Fail on incomplete data and keep input text out of diagnostics.
"""

from contextlib import chdir
import html
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys

# A root starts a path, not a component of another path or a variable expansion.
# Windows also accepts forward slashes. Source and JSON strings double backslashes.
DRIVE_HOME = r"[a-zA-Z]:[\\/]+(?i:users)[\\/]+"
# A comma or semicolon can separate two paths without a space. Stop before
# the next drive or URI, whose prefix otherwise looks like account text.
ACCOUNT_WORD = rf"""(?:(?![,;](?:{DRIVE_HOME}|\w+://))[^/\\\s"'<>\x60])+"""
HOME_PATH = re.compile(
    r"(?<![\w./\\}$~-])(?:file://)?"
    rf"(?:/?{DRIVE_HOME}|/(?P<root>Users|home)/)"
    rf"(?P<account>{ACCOUNT_WORD})"
)

# Whitespace ends a placeholder. A later slash or backslash can belong to
# a relative path, even when the text also fits a Windows profile with spaces.
# A standalone $HOME has no absolute root.
PLACEHOLDERS = {
    "you": (None, None),  # Instructions and setup fixtures address the reader on any platform.
    "me": ("home", None),  # Workspace and command transcripts use the first person.
    # Emscripten libwasi.js sets HOME to the virtual directory from libfs.js.
    # The replay_assets hook publishes the generated loader at this fixed path.
    "web_user": ("home", Path("build/wiki-site/assets/caliper-replay/wasm/caliper-views.js")),
}

# Site links refer to repositories and Pages under the project organization.
SITE_OWNERS = {"sternbild-org"}
GITHUB_OWNER = re.compile(
    r"""(?i)//(?:www\.)?github\.com/+([^/?#\s"'<>]+)|//([^/\s"'<>]+)\.github\.io\b"""
)
EMAIL_SCHEME_RE = re.compile(r"mail" + r"to:", re.IGNORECASE)
EMAIL_ADDR_RE = re.compile(r"\b[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}\b")


def site_text_error(content: str) -> str | None:
    # The site publishes project links and no personal contact or copyright lines.
    text = html.unescape(content)
    for repo, pages in GITHUB_OWNER.findall(text):
        if (repo or pages) not in SITE_OWNERS:
            return "Unexpected GitHub owner."
    if EMAIL_SCHEME_RE.search(text) or EMAIL_ADDR_RE.search(text):
        return "Unexpected email link or address."
    if "\u00a9" in text:
        return "Unexpected copyright line."
    return None


def has_home_path(text: str, path: Path | None = None) -> bool:
    # A Markdown link ends the label at "]". Separate it from the destination
    # because the destination can start another home path.
    if "](" in text:
        text = re.sub(r"(\[[^\[\]]*\])(?=\([^)]*\))", r"\1 ", text)
    for match in HOME_PATH.finditer(text):
        account = match["account"]
        # Sentence punctuation can close an example. Inside a path it belongs
        # to the account, including a dot before a suffix or separator.
        end = match.end()
        if not text.startswith(("/", "\\"), end) or HOME_PATH.match(text, end):
            account = account.rstrip(".,;:!?)]}”’")
        placeholder = PLACEHOLDERS.get(account)
        if placeholder is None:
            return True
        root, example = placeholder
        if root is not None and root != match["root"]:
            return True
        if example is not None and example != path:
            return True
    return False


def file_name(path: Path) -> str:
    # Never include the checkout or temporary root. A name can itself embed
    # a home path, URL credentials or an address.
    if path.is_absolute() or ".." in path.parts:
        raise ValueError
    # Hide the account and its subfolders. Keep the file name unless it is
    # the account itself. A Git name can also contain Windows separators.
    name = re.sub(r"(?i)(^|[/\\])(?:home|users)[/\\]+[^/\\]+(?:[/\\]+[^/\\]+(?=[/\\]))*",
                  r"\1<redacted>", path.as_posix())
    parts = ["<redacted>" if "@" in part or "=" in part else part for part in name.split("/")]
    # JSON quotes controls and newlines. Escape the Actions command markers
    # and percent escapes too, because the runner interprets them in logs.
    name = json.dumps("/".join(parts))
    return name.replace("%", r"\u0025").replace(":", r"\u003a").replace("#", r"\u0023")


def public_text(data: bytes) -> str:
    # Git treats a NUL as a binary marker. Decode marked Unicode text first.
    if data.startswith((b"\xff\xfe", b"\xfe\xff")):
        return data.decode("utf-16")
    elif b"\0" in data:
        return ""
    return data.decode("utf-8", errors="replace")


def home_line(lines: list[str], path: Path | None) -> int | None:
    # Editors count from one.
    return next((i for i, line in enumerate(lines, 1) if has_home_path(line, path)), None)


def check_text(data: bytes, source: str, path: Path | None = None, *, name: Path | None = None) -> None:
    number = home_line(public_text(data).splitlines(), path)
    if number:
        if name is not None:
            source += " " + file_name(name)
        sys.exit(f"::error::A home path occurs in {source}, line {number}.")


def check_inputs(messages: bytes, check=check_text) -> None:
    if not messages or not messages.endswith(b"\0"):
        raise ValueError
    # Git supplies a full SHA-1 and a raw body per record. Reject incomplete
    # pairs and require the same ID format as the event endpoints.
    fields = iter(messages.removesuffix(b"\0").split(b"\0"))
    for commit, message in zip(fields, fields, strict=True):
        if not re.fullmatch(rb"[0-9a-f]{40}", commit):
            raise ValueError
        check(message, f"commit {commit.decode('ascii')}")

    # The index excludes local caches and untracked generator output.
    records = subprocess.check_output(["git", "ls-files", "--stage", "-z"], stderr=subprocess.DEVNULL)
    if not records.endswith(b"\0"):
        raise ValueError
    for record in records.removesuffix(b"\0").split(b"\0"):
        metadata, name = record.split(b"\t", 1)
        mode, _, stage = metadata.split()
        if stage != b"0":
            raise ValueError
        if mode == b"160000":  # A submodule stores only a Git object ID.
            continue
        path = Path(os.fsdecode(name))
        if mode == b"120000":  # Scan the link text without following it.
            data = os.fsencode(os.readlink(path))
        elif stat.S_ISREG(path.lstat().st_mode):
            data = path.read_bytes()
        else:
            raise ValueError
        # Only a generated output can use the loader exception.
        check(data, "tracked file", name=path)


def check_output(root: Path, pages: tuple[str, ...], source: str, check=check_text) -> None:
    # A missing generator or a link to an existing page must not satisfy the build.
    if root.parent.is_symlink() or not stat.S_ISDIR(root.lstat().st_mode):
        raise ValueError
    required = {root / page / "index.html" for page in pages}
    for folder, dirs, files in root.walk(on_error=raise_error):
        if root == Path("site") and folder == root:
            # Deploy Pages excludes generator inputs and Python bytecode from the site.
            dirs[:] = [d for d in dirs if d not in ("templates", "__pycache__")]
            files = [f for f in files if f not in ("build_lists.py", "build_examples.py")]
        # Directory order varies by file system. Report the same first error on each build.
        dirs.sort()
        for name in sorted(files):
            path = folder / name
            mode = path.lstat().st_mode
            # A link can escape the build tree or hide a page from the scan.
            if not stat.S_ISREG(mode):
                raise ValueError
            data = path.read_bytes()
            if data and b"\0" not in data:
                required.discard(path)
            check(data, f"{source}, file", path, name=path.relative_to(root))
    if required:
        raise ValueError


def raise_error(error: OSError) -> None:
    raise error


def associated_pulls(commit: str) -> list[dict]:
    # The event has no list of pull requests for a merge group or a push.
    # GitHub can return more than one page of associations for a commit.
    pages = json.loads(subprocess.check_output(
        ["gh", "api", "--paginate", "--slurp",
         f"repos/{os.environ['GITHUB_REPOSITORY']}/commits/{commit}/pulls"],
        stderr=subprocess.DEVNULL,
    ))
    if not isinstance(pages, list) or not pages or not all(isinstance(page, list) for page in pages):
        raise ValueError
    return [pull for page in pages for pull in page]


def pull_requests(event: str, payload: dict, commits: dict[str, list[str]]):
    if event == "pull_request":
        yield payload["pull_request"]
        return

    # A synthetic queue commit can have no association of its own. Each merge
    # on the first-parent path must resolve through its incoming head or the
    # merge itself. Also check associations of intermediate commits.
    linked = set()
    for commit in commits:
        for pull in associated_pulls(commit):
            if commit in (pull["head"]["sha"], pull["merge_commit_sha"]):
                linked.add(commit)
            yield pull
    head = os.environ["HEAD_SHA"]
    while head in commits:
        parents = commits[head]
        # A direct push can have no pull request. For each project merge
        # the second parent identifies the incoming head.
        if event == "merge_group" and len(parents) != 2:
            raise ValueError
        if len(parents) > 1 and head not in linked and not linked.issuperset(parents[1:]):
            raise ValueError
        head = parents[0]
    if head != os.environ["BASE_SHA"]:
        raise ValueError


def fragments(text: bytes):
    # Gitleaks v8.24.3 detect/directory.go splits long lines after a 100,000-byte
    # read and a lookahead. Keep each file within one read. Half a read covers
    # the GitHub Actions secret limit (48 KiB), including both word borders.
    # A space avoids binary magic at byte zero. An underscore at a cut prevents
    # the cut itself from introducing a word border. Keep complete UTF-8 characters.
    width = 100_000 - len(b"__")
    offset = 0
    for start in range(0, len(text), width // 2):
        end = start + width
        part = text[start:end].decode("utf-8", errors="ignore")
        yield offset, ("_" if start else " ") + part + ("_" if end < len(text) else "\n")
        if end >= len(text):
            break
        offset += text.count(b"\n", start, start + width // 2)


def collect(directory: Path, outputs: Path, payload: dict) -> None:
    # Only opaque names reach the scanner. Scan each display name too before
    # a diagnostic can use it, even when the first failure is a home path.
    directory.mkdir()
    sources = []

    def add(data: bytes, source: str, path: Path | None = None, *, name: Path | None = None) -> None:
        text = public_text(data)
        if not text:
            return
        lines = text.splitlines()
        home = home_line(lines, path)
        # Check the displayed spelling and the name before JSON escapes.
        # Otherwise a non-ASCII letter or command marker can hide a match.
        label = source
        if name is not None:
            source += " " + file_name(name)
            label = source + "\n" + name.as_posix()
        for offset, part in fragments("\n".join(lines).encode()):
            number = len(sources)
            sources.append((source, home, offset))
            (directory / f"{number}.txt").write_text(part, encoding="utf-8")
            (directory / f"{number}.name").write_text(label + "\n", encoding="utf-8", errors="replace")

    event = os.environ["GITHUB_EVENT_NAME"]
    history = os.environ["BASE_SHA"] + ".." + os.environ["HEAD_SHA"]
    records = subprocess.check_output(
        ["git", "--no-replace-objects", "log", "-z", "--format=%H%x00%P%x00%an%x00%ae%x00%cn%x00%ce%x00%B",
         history, "--"], stderr=subprocess.DEVNULL,
    )
    if not records.endswith(b"\0"):
        raise ValueError
    fields = iter(records[:-1].split(b"\0"))
    commits = {}
    messages = bytearray()
    # Each record has the seven fields in the Git format above.
    for sha, parents, author, address, committer, email, message in zip(*[fields] * 7, strict=True):
        if not re.fullmatch(rb"[0-9a-f]{40}", sha):
            raise ValueError
        commits[sha.decode("ascii")] = parents.decode("ascii").split()
        messages.extend(sha + b"\0" + message + b"\0")
        for field, value in (("author", author), ("author address", address),
                             ("committer", committer), ("committer address", email)):
            add(value, f"commit {sha.decode('ascii')} {field}")
    if os.environ["HEAD_SHA"] not in commits:
        raise ValueError
    check_inputs(bytes(messages), add)
    for pull in pull_requests(event, payload, commits):
        number = pull["number"]
        # GitHub numbers are positive integers. Never use arbitrary text in a location.
        if type(number) is not int or number <= 0 or not pull["title"].strip():
            raise ValueError
        for field in ("title", "body"):
            value = pull[field]
            # GitHub uses null for an empty body. These fields are text, thus
            # a NUL cannot exempt them as binary files.
            if field == "body" and value is None:
                continue
            if not isinstance(value, str) or "\0" in value:
                raise ValueError
            add(value.encode(), f"pull request {number} {field}")
    with chdir(outputs):
        check_output(Path("site"), ("", "interfaces", "offerings", "contact", "examples"), "the built site", add)
        check_output(Path("build/wiki-site"), ("",), "the built docs", add)
    (directory.parent / "locations.json").write_text(json.dumps(sources), encoding="utf-8")


if __name__ == "__main__":
    try:
        root = Path(os.environ["RUNNER_TEMP"])
        collect(root / "inputs", root / "pages", json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_bytes()))
    except (OSError, ValueError, KeyError, IndexError, AttributeError, TypeError, subprocess.CalledProcessError):
        sys.exit("::error::Cannot build or read all public outputs.")
