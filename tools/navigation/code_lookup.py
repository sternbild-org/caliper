"""Query language servers in the current checkout.

Each invocation owns one language server and handles its messages on one
thread. A server error ends the command with a diagnostic on stderr.
"""

import argparse
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
from contextlib import ExitStack, contextmanager
from pathlib import Path
from urllib.parse import urlsplit
from urllib.request import url2pathname

# Setup and Build, Code Navigation (23 December 2026). The first index took 145 s
# with six workers. A query that reused the index took 4 s with two.
INDEX_THREADS = 6
LOOKUP_THREADS = 2
# Headers borrow compiler flags from a translation unit. The other suffixes
# select a server for source files, include fragments, Python stubs and TypeScript modules.
CPP_HEADERS = {".h", ".hh", ".hpp", ".hxx", ".cuh"}
LANGUAGES = {
    "cpp": CPP_HEADERS | {".c", ".cc", ".cpp", ".cxx", ".cu", ".inc", ".inl", ".m", ".mm"},
    "python": {".py", ".pyi"},
    "typescript": {".ts", ".tsx", ".mts", ".cts"},
}


def checkout(path):
    # The nearest .git can be a directory or the marker file of a linked worktree.
    for folder in (path, *path.parents):
        if (folder / ".git").exists():
            return folder
    raise ValueError(f"{path} is outside a checkout")


def build_folder(root):
    # The checkout declares one explicit compilation database in CompileFlags.
    config = root / ".clangd"
    if not config.is_file():
        raise ValueError("Missing .clangd in this checkout. Merge main into this branch to get it.")
    for line in config.read_text(encoding="utf-8").splitlines():
        key, _, value = line.partition(":")
        if key.strip() == "CompilationDatabase":
            return root / value.partition("#")[0].strip().strip("'\"")
    raise ValueError("Missing CompilationDatabase in .clangd")


def compilation_database(root):
    # Without a database clangd guesses the flags and reports errors that the build does not have.
    database = build_folder(root) / "compile_commands.json"
    if not database.is_file():
        raise ValueError(f"Missing {database.relative_to(root)}. Run cmake --preset release in this checkout. "
                         "The configure step writes the file, and no build is necessary.")
    return database


def compiled_sources(database):
    for entry in json.loads(database.read_text(encoding="utf-8")):
        yield Path(os.path.normpath(Path(entry["directory"], entry["file"])))


def cpp_source(root, database):
    # An index or symbol request has no source argument. Any compiled project unit can start the parse.
    for path in compiled_sources(database):
        if path.is_relative_to(root / "src") and path.suffix == ".cpp" and path.is_file():
            return path
    raise ValueError("The compilation database has no C++ source under src/")


def typescript_files(root):
    # The server answers only from the projects that hold an opened file. A reference in the tests of
    # Caliper JS stays out of the result until a file of that project is open.
    # Each current project has a tracked .ts or .tsx file. NUL preserves file names with line breaks.
    listing = subprocess.check_output(["git", "ls-files", "-z", "--", "*.ts", "*.tsx", "*tsconfig.json"],
                                      cwd=root, encoding="utf-8")
    paths = [Path(name) for name in listing.split("\0") if name and (root / name).is_file()]
    projects = {path.parent: None for path in paths if path.name == "tsconfig.json"}
    for path in paths:
        folder = next((parent for parent in path.parents if parent in projects), None)
        if folder is not None and path.name != "tsconfig.json" and projects[folder] is None:
            projects[folder] = root / path
    return [file for file in projects.values() if file]


def language_of(path):
    for language, suffixes in LANGUAGES.items():
        if path.suffix.lower() in suffixes:
            return language
    raise ValueError(f"Unsupported source file {path}")


def position(source, line, col):
    lines = source.read_text(encoding="utf-8").split("\n")
    # A cursor can sit just after the last character on a line.
    if line > len(lines) or col > len(lines[line - 1]) + 1:
        raise ValueError(f"Position outside {source}:{line}:{col}")
    # LSP positions count UTF-16 code units from zero. The CLI counts characters from one.
    prefix = lines[line - 1][:col - 1]
    return {"line": line - 1, "character": len(prefix.encode("utf-16-le")) // 2}


def file_path(uri):
    parsed = urlsplit(uri)
    # A lookup reads the path on this machine. A file URI can omit the host or name localhost.
    if parsed.scheme != "file" or parsed.netloc not in ("", "localhost"):
        raise ValueError(f"Expected a local file URI: {uri}")
    return Path(url2pathname(parsed.path))


def locations(root, hits):
    sources = {}
    for uri, start, name in hits:
        path = file_path(uri)
        if path not in sources:
            # A bad byte must not hide the rest of a displayed line. Edits below require exact text.
            sources[path] = path.read_text(encoding="utf-8", errors="replace").split("\n")
        line = start["line"]
        source = sources[path][line]
        prefix = source.encode("utf-16-le")[:2 * start["character"]].decode("utf-16-le")
        relative = path.relative_to(root) if path.is_relative_to(root) else path
        row = {"path": relative.as_posix(), "line": line + 1, "col": len(prefix) + 1, "source": source}
        if name is not None:
            # TypeScript names a module-level caller with its absolute file name.
            row["name"] = row["path"] if name == str(path) else name
        yield row


class Server:
    def __init__(self, process):
        self.process = process
        self.serial = 0
        self.diagnostics = {}
        self.index_complete = False
        self.index_total = 0

    def send(self, **message):
        # LSP frames JSON-RPC 2.0 with a byte count. Flush each request before the client waits for a reply.
        data = json.dumps({"jsonrpc": "2.0", **message}).encode()
        self.process.stdin.write(b"Content-Length: %d\r\n\r\n" % len(data) + data)
        self.process.stdin.flush()

    def read(self):
        headers = {}
        while (line := self.process.stdout.readline()) != b"\r\n":
            if not line:
                raise RuntimeError("Language server closed its output before the reply")
            key, value = line.split(b":", 1)
            headers[key.lower()] = value.strip()
        message = json.loads(self.process.stdout.read(int(headers[b"content-length"])))
        method = message.get("method")
        params = message.get("params")
        if method and "id" in message:
            # A configuration request needs one answer per item. Use server defaults.
            result = [None] * len(params["items"]) if method == "workspace/configuration" else None
            self.send(id=message["id"], result=result)
        elif method == "textDocument/publishDiagnostics":
            self.diagnostics[params["uri"]] = params["diagnostics"]
        elif method == "$/progress" and params["token"] == "backgroundIndexProgress":
            value = params["value"]
            self.index_complete = value["kind"] == "end"
            # clangd reports completed/total. Keep work from every round of the pass.
            _, _, total = value.get("message", "").partition("/")
            if total:
                self.index_total = max(self.index_total, int(total))
        return message

    def request(self, method, params=None):
        self.serial += 1
        # TypeScript rejects a null params field on the parameterless shutdown request.
        self.send(id=self.serial, method=method, **({} if params is None else {"params": params}))
        while True:
            reply = self.read()
            # A server request can use the same ID as the outstanding client request.
            if "method" not in reply and reply.get("id") == self.serial:
                if "error" in reply:
                    raise RuntimeError(f"{method} failed: {reply['error']['message']}")
                return reply["result"]

    def start(self, root, language, files, wait_for_index):
        folder = {"uri": root.as_uri(), "name": root.name}
        workspace_caps = {"workspaceFolders": True}
        if language == "typescript":
            # A single query needs no subsequent file changes. Accept watch
            # registrations here because TypeScript 7 can close its own watcher
            # while it still registers files after the reply.
            workspace_caps["didChangeWatchedFiles"] = {"dynamicRegistration": True}
        # State that this client can request diagnostics and the name range of a rename.
        text_caps = {"diagnostic": {}, "rename": {"prepareSupport": True}}
        if language == "cpp":
            # Request literal quick fixes to inspect the proposed edit without executing a command.
            text_caps["codeAction"] = {"codeActionLiteralSupport": {"codeActionKind": {"valueSet": ["quickfix"]}}}
        # The workspace selects project settings. The progress events mark the end of the index pass.
        info = self.request("initialize", {
            "processId": os.getpid(), "rootUri": folder["uri"], "workspaceFolders": [folder],
            "capabilities": {"workspace": workspace_caps, "window": {"workDoneProgress": True},
                             "textDocument": text_caps},
        })
        self.send(method="initialized", params={})
        # Each server sees a single version of each file because the command reads the checkout once.
        for file in files:
            self.send(method="textDocument/didOpen", params={"textDocument": {
                "uri": file.as_uri(), "languageId": language, "version": 1,
                "text": file.read_text(encoding="utf-8"),
            }})
        # TypeScript handles didOpen before the next request. Pyright and clangd
        # publish diagnostics after the first parse. clangd also loads its index.
        if language != "typescript":
            while files[-1].as_uri() not in self.diagnostics or (wait_for_index and not self.index_complete):
                self.read()
        return info["capabilities"]


def clangd_environment(folder):
    # Use both clangd configuration paths in a private folder to leave editor settings intact.
    home = Path(folder)
    for config in (home / "Library/Preferences/clangd", home / "clangd"):
        config.mkdir(parents=True)
        # The include report needs both kinds of diagnostic, independent of editor preferences.
        (config / "config.yaml").write_text(
            "Diagnostics:\n  UnusedIncludes: Strict\n  MissingIncludes: Strict\n", encoding="utf-8")
    return dict(os.environ, HOME=folder, XDG_CONFIG_HOME=folder, LOCALAPPDATA=folder)


@contextmanager
def session(root, language, source, threads=None, *, diagnose=False):
    wait_for_index = language == "cpp" and not diagnose
    if language == "cpp":
        database = compilation_database(root)
        build = database.parent
        # clangd takes the flags of a header from a source that includes it. For another file without a
        # command it guesses the flags and reports errors that no build has.
        if diagnose and source.suffix not in CPP_HEADERS and source not in compiled_sources(database):
            raise ValueError(f"{source.relative_to(root)} is not in {database.relative_to(root)}. "
                             "This configuration does not compile it.")
        # Only the index command supplies a worker count and can create the first shard.
        if wait_for_index and threads is None and not any((build / ".cache/clangd/index").glob("*.idx")):
            raise ValueError("Run python3 tools/navigation/code_lookup.py index to create the missing clangd index for this checkout.")
        # File diagnostics need one parse. A project query needs the index and waits for it.
        # Low priority gives interactive work precedence but still lets the index run on a busy machine.
        command = ["clangd", "--background-index=false" if diagnose else "--background-index",
                   "--background-index-priority=low",
                   f"-j={threads or LOOKUP_THREADS}", f"--compile-commands-dir={build}",
                   # Zero removes clangd's result and rename file limits for repository-wide operations.
                   "--limit-references=0", "--limit-results=0", "--rename-file-limit=0"]
        files = [source or cpp_source(root, database)]
    elif language == "python":
        command = ["pyright-langserver", "--stdio"]
        # A symbol search has no file argument. Open the package initializer to start Pyright.
        files = [source or root / "sdk/python/caliper/__init__.py"]
    else:
        # The root npm workspace pins the compiler for both TypeScript packages.
        program = root / "node_modules/.bin/tsc"
        if not program.is_file():
            raise ValueError("Missing node_modules/.bin/tsc. Run npm ci at the repository root.")
        command = [program, "--lsp", "--stdio"]
        files = typescript_files(root)
        if source and source not in files:
            files.append(source)

    with ExitStack() as stack:
        env = None
        if language == "cpp" and diagnose:
            env = clangd_environment(stack.enter_context(tempfile.TemporaryDirectory()))
        # The protocol travels over the two pipes. Server logs do not belong in the command diagnostics.
        process = stack.enter_context(subprocess.Popen(command, cwd=root, env=env, stdin=subprocess.PIPE,
                                                       stdout=subprocess.PIPE, stderr=subprocess.DEVNULL))
        server = Server(process)
        try:
            capabilities = server.start(root, language, files, wait_for_index)
            yield server, capabilities
            server.request("shutdown")
            server.send(method="exit")
        except BaseException:
            process.terminate()
            raise


def index(root, threads):
    passes = []
    while True:
        with session(root, "cpp", None, threads) as (server, _):
            passes.append(server.index_total)
        # clangd counts the load itself. Generated and third-party units can
        # enter the queue after a round ends, hence the final load-only pass.
        if server.index_total <= 1:
            return passes


INCLUDE_CODES = {"missing-includes", "unused-includes"}


def include_proposals(server, uri, issues):
    if not issues:
        return {}

    def key(pos):
        return pos["line"], pos["character"]

    span = {"start": min((d["range"]["start"] for d in issues), key=key),
            "end": max((d["range"]["end"] for d in issues), key=key)}
    actions = server.request("textDocument/codeAction", {
        "textDocument": {"uri": uri}, "range": span, "context": {"diagnostics": issues, "only": ["quickfix"]},
    })
    proposals = {}
    for action in actions or []:
        edits = action.get("edit", {}).get("changes", {}).get(uri, [])
        # clangd also sends a batch action for each finding. Only report individual fixes.
        if len(edits) == 1:
            for issue in action.get("diagnostics", []):
                proposals.setdefault(key(issue["range"]["start"]), action["title"])
    return proposals


def diagnose(server, capabilities, root, source, *, includes=False):
    uri = source.as_uri()
    if "diagnosticProvider" in capabilities:
        # TypeScript 7 serves pull diagnostics. No previous result ID requests a full report.
        report = server.request("textDocument/diagnostic", {"textDocument": {"uri": uri}})
        issues = report["items"]
    else:
        issues = server.diagnostics[uri]
    # LSP DiagnosticSeverity starts at one. A large file has thousands of include findings, and they hide
    # an error. Thus the include report alone shows them.
    # Without a severity the command cannot rule out an error.
    levels = {1: "error", 2: "warning", 3: "information", 4: "hint"}
    issues = [d for d in issues if (d.get("code") in INCLUDE_CODES) == includes
              and (includes or d.get("severity", 1) <= 2)]
    if includes:
        proposals = include_proposals(server, uri, issues)
    hits = ((uri, d["range"]["start"], None) for d in issues)
    for row, issue in zip(locations(root, hits), issues):
        if includes:
            start = issue["range"]["start"]
            row["proposal"] = proposals.get((start["line"], start["character"]))
        yield dict(row, severity=levels[issue.get("severity", 1)], code=issue.get("code"), message=issue["message"])


def symbol_position(args):
    return {"textDocument": {"uri": args.file.as_uri()}, "position": position(args.file, args.line, args.col)}


def lookup(server, capabilities, args):
    if args.command == "symbol":
        if capabilities.get("workspaceSymbolProvider") in (None, False):
            raise ValueError("This server does not support workspace symbols")
        for symbol in server.request("workspace/symbol", {"query": args.name}) or []:
            loc = symbol["location"]
            yield loc["uri"], loc["range"]["start"], symbol["name"]
        return

    place = symbol_position(args)
    if args.command == "callers":
        if capabilities.get("callHierarchyProvider") in (None, False):
            raise ValueError("This server does not support call hierarchy")
        items = server.request("textDocument/prepareCallHierarchy", place)
        if not items:
            raise ValueError("No function at this position. Use refs for another symbol.")
        for item in items:
            for call in server.request("callHierarchy/incomingCalls", {"item": item}) or []:
                for span in call["fromRanges"]:
                    yield call["from"]["uri"], span["start"], call["from"]["name"]
        return

    if args.command == "def":
        result = server.request("textDocument/definition", place)
        if not result:
            raise ValueError("No definition for this position")
        # A definition can be a single Location or a list of Locations.
        for loc in [result] if isinstance(result, dict) else result:
            yield loc["uri"], loc["range"]["start"], None
        return

    # The result includes the declaration, thus an empty one shows a wrong position and no unused symbol.
    found = references(server, args, declarations=True)
    if not found:
        raise ValueError("No symbol at this position")
    yield from found


def references(server, args, *, declarations):
    # The server knows which declarations and definitions belong to the symbol.
    result = server.request("textDocument/references",
                            {**symbol_position(args), "context": {"includeDeclaration": declarations}})
    return [(loc["uri"], loc["range"]["start"], None) for loc in result or []]


def word_lines(root, word, files=()):
    # Git excludes generated build trees and returns status one when no line holds the word.
    # Compare source lines by number. Match a literal whole word and omit binary files.
    search = subprocess.run(["git", "grep", "-nIwF", "-e", word, "--", *files], cwd=root, check=False,
                            stdout=subprocess.PIPE, encoding="utf-8", errors="replace")
    if search.returncode not in (0, 1):
        raise RuntimeError(f"The search for the word {word} failed")
    return search.stdout.splitlines()


def other_lines(root, args, rows):
    # A server leaves out code of another platform, a member of a Python object without a known type,
    # comments and strings. The count shows that a list of references can be incomplete.
    text = args.file.read_text(encoding="utf-8").split("\n")[args.line - 1]
    word = next((m[0] for m in re.finditer(r"[\w$]+", text) if m.start() < args.col <= m.end() + 1), None)
    if word is None:  # An operator has no word.
        return None
    known = {(row["path"], str(row["line"])) for row in rows}
    lines = word_lines(root, word, [f"*{suffix}" for suffix in sorted(LANGUAGES[args.language])])
    places = {tuple(line.split(":", 2)[:2]) for line in lines} - known
    if not places:
        return None
    suffixes = sorted({f"*{Path(path).suffix}" for path, _ in places})
    count = "1 other line holds" if len(places) == 1 else f"{len(places)} other lines hold"
    return (f"{count} the word {word}. The server does not connect them with this symbol. "
            f"Read them with: {shlex.join(['git', 'grep', '-nwF', '-e', word, '--', *suffixes])}")


def identifier_span(span):
    start, end = span["start"], span["end"]
    if start["line"] != end["line"] or not 0 <= start["character"] < end["character"]:
        raise ValueError("Expected a single identifier in the rename range")
    # LSP columns count UTF-16 code units. Keep the line endings in the original bytes.
    return start["line"], 2 * start["character"], 2 * end["character"]


def rename_request(server, args):
    place = symbol_position(args)
    prepared = server.request("textDocument/prepareRename", place)
    # The edit check needs an explicit range to verify the original text at each location.
    if not prepared or "defaultBehavior" in prepared:
        raise ValueError("The server did not identify a name to rename")
    line, start, end = identifier_span(prepared.get("range", prepared))
    text = args.file.read_text(encoding="utf-8").split("\n")[line]
    old = text.encode("utf-16-le")[start:end].decode("utf-16-le")
    if old == args.new or not args.new:
        raise ValueError("Supply a different, nonempty name")
    return old, server.request("textDocument/rename", {**place, "newName": args.new})


def apply_rename(root, old, workspace_edit):
    if not workspace_edit:
        raise ValueError("The server returned no edits")
    documents = list(workspace_edit.get("changes", {}).items())
    for change in workspace_edit.get("documentChanges", []):
        if "textDocument" not in change:
            raise ValueError("A symbol rename cannot move or delete files")
        documents.append((change["textDocument"]["uri"], change["edits"]))
    pending = {}
    for uri, edits in documents:
        path = file_path(uri).resolve(strict=True)
        # A rename edits checkout files only. Two sets of ranges for one file could overlap.
        if not path.is_relative_to(root) or path.is_relative_to(root / ".git") or path in pending:
            raise ValueError(f"Invalid rename destination: {path}")
        original = path.read_bytes()
        lines = original.decode("utf-8").split("\n")
        # All ranges refer to the original file. Work backwards within each line.
        boundary = (len(lines), 0)
        for (line, start, end), replacement in sorted(
                ((identifier_span(e["range"]), e["newText"]) for e in edits), reverse=True):
            if line < 0 or (line, end) > boundary:
                raise ValueError(f"Invalid or overlapping rename ranges in {path}")
            data = lines[line].encode("utf-16-le")
            if end > len(data) or data[start:end] != old.encode("utf-16-le"):
                raise ValueError(f"Expected {old} at {path}:{line + 1}")
            lines[line] = (data[:start] + replacement.encode("utf-16-le") + data[end:]).decode("utf-16-le")
            boundary = line, start
        if edits:
            pending[path] = original, "\n".join(lines).encode("utf-8"), len(edits)
    if not pending:
        raise ValueError("The server returned no edits")
    # Validate the whole edit before the first write.
    for path, (original, content, _) in pending.items():
        if path.read_bytes() != original:
            raise ValueError(f"File changed during rename: {path}")
        path.write_bytes(content)
    return {path.relative_to(root).as_posix(): pending[path][2] for path in sorted(pending)}


def report_rename(root, old, counts, as_json):
    remaining = word_lines(root, old)
    if as_json:
        print(json.dumps({"changed": counts, "not_changed": remaining}))
    else:
        for path, count in counts.items():
            print(f"{path}  {count} edits")
        for match in remaining:
            print(f"not changed  {match}")


def positive(value):
    number = int(value)
    if number < 1:
        raise argparse.ArgumentTypeError("expected a positive integer")
    return number


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    check = commands.add_parser("diagnose", help="Show diagnostics for the file on disk")
    check.add_argument("file", type=Path)
    advice = commands.add_parser("fix-includes", help="Report clangd include proposals without edits")
    advice.add_argument("file", type=Path)
    for name in ("refs", "callers", "def", "unused", "rename"):
        action = commands.add_parser(name, description="Line and column count from one.")
        action.add_argument("file", type=Path)
        action.add_argument("line", type=positive)
        action.add_argument("col", type=positive)
    commands.choices["rename"].add_argument("new")
    symbols = commands.add_parser("symbol", help="Search the current checkout by name")
    symbols.add_argument("name")
    # A name alone has no file suffix to identify the server.
    symbols.add_argument("--language", choices=LANGUAGES, required=True)
    refresh = commands.add_parser("index", help="Create or refresh the clangd index")
    refresh.add_argument("--threads", type=positive, default=INDEX_THREADS)
    for action in commands.choices.values():
        action.add_argument("--json", action="store_true")
    args = parser.parse_args()

    if args.command == "index":
        passes = index(checkout(Path.cwd()), args.threads)
        print(json.dumps({"passes": passes}) if args.json else f"Index complete after {len(passes)} passes.")
        return
    if args.command == "symbol":
        args.file = None
    else:
        args.file = args.file.resolve(strict=True)
        args.language = language_of(args.file)
    root = checkout(args.file or Path.cwd())
    others = None
    includes = args.command == "fix-includes"
    if includes and (args.language != "cpp" or args.file.suffix in {".m", ".mm"}):
        # clangd reports no include finding for Objective-C, and an empty report reads as a clean file.
        raise ValueError("clangd checks the includes of C and C++ files only")
    check_file = includes or args.command == "diagnose"
    with session(root, args.language, args.file, diagnose=check_file) as (server, capabilities):
        if args.command == "rename":
            old, edits = rename_request(server, args)
        elif check_file:
            rows = list(diagnose(server, capabilities, root, args.file, includes=includes))
        else:
            rows = list(locations(root, lookup(server, capabilities, args)))
            if args.command in ("refs", "unused"):
                others = other_lines(root, args, rows)
            if args.command == "unused":
                rows = list(locations(root, references(server, args, declarations=False)))
    if args.command == "rename":
        report_rename(root, old, apply_rename(root, old, edits), args.json)
        return
    # Keep source order even if the server returns files in a different order.
    rows.sort(key=lambda row: (row["path"], row["line"], row["col"]))
    if args.json:
        print(json.dumps(rows))
    else:
        if includes:
            print("Report only. Check platform headers before you apply a proposal.")
        for row in rows:
            if "severity" in row:
                code = f" [{row['code']}]" if row["code"] is not None else ""
                proposal = f"  {row['proposal']}" if row.get("proposal") else ""
                print(f"{row['path']}:{row['line']}:{row['col']}  {row['severity']}{code}  {row['message']}{proposal}")
                continue
            name = f"{row['name']}  " if "name" in row else ""
            print(f"{row['path']}:{row['line']}:{row['col']}  {name}{row['source'].strip()}")
        print(f"{len(rows)} locations in {len({row['path'] for row in rows})} files")
    if others:
        # Scripts must receive one JSON value on stdout.
        print(others, file=sys.stderr if args.json else sys.stdout)
    if args.command == "unused" and (rows or others) or \
            args.command == "diagnose" and any(row["severity"] == "error" for row in rows):
        sys.exit(1)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError) as error:
        sys.exit(str(error))
