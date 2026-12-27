"""Parse data and browser examples without running a page program."""

import json
import runpy
import subprocess
import tomllib
from html.parser import HTMLParser

LANGUAGES = {"html", "js", "json", "luau", "sql", "toml", "wgsl"}


def javascript(source, mode):
    # Check stdin in its browser parse mode. Node must not resolve any imports.
    result = subprocess.run(
        ["node", "--check", f"--input-type={mode}"], input=source, text=True, capture_output=True
    )
    if result.returncode:
        raise ValueError(result.stderr.strip())


class Page(HTMLParser):
    """Check element pairs and script bodies, including in short HTML excerpts."""

    # HTML void elements have no end tag.
    void = set("area base br col embed hr img input link meta param source track wbr".split())

    def __init__(self):
        super().__init__()
        self.tags = []
        self.elements = set()
        self.script = None

    def handle_starttag(self, tag, attrs):
        self.elements.add(tag)
        if tag not in self.void:
            self.tags.append(tag)
        if tag == "script":
            self.script = dict(attrs).get("type", "text/javascript")

    def handle_data(self, text):
        if self.script in ("module", "text/javascript", "application/javascript"):
            javascript(text, "module" if self.script == "module" else "commonjs")

    def handle_endtag(self, tag):
        if not self.tags or self.tags.pop() != tag:
            raise ValueError(f"unexpected </{tag}> at line {self.getpos()[0]}")
        if tag == "script":
            self.script = None

    def close(self):
        super().close()
        if self.tags:
            raise ValueError(f"unclosed <{self.tags[-1]}>")
        if not self.elements:
            raise ValueError("expected an HTML element")


def invalid_constant(value):
    # Python also accepts JavaScript infinities and NaN, which JSON excludes.
    raise ValueError(f"{value} is not a JSON number")


def check_request(value, root):
    """Use the sidecar's argument checker without loading the native Python package."""
    if not isinstance(value, dict):
        return
    commands = root / "src/core/commands"
    if value.keys() & {"gestures", "check_bad_data", "check_sizes"}:
        table = json.loads((commands / "command_table.json").read_text(encoding="utf-8"))
        schema = next(c["args"] for c in table["commands"] if c["name"] == "blueprint.check")
        validate_args = runpy.run_path(str(root / "sdk/python/caliper/agent/schema.py"))["validate"]
        error = validate_args(value, schema, "blueprint.check")
        if error:
            raise ValueError(error)
    if "mcpServers" in value and "_meta" in value:
        scopes = json.loads((commands / "inline_chat_scopes.json").read_text(encoding="utf-8"))
        try:
            widget = value["_meta"]["caliper"]["widget"]
            target = scopes["targets"][widget["target"]["kind"]]
            unknown = set(widget["scope"]) - set(target["reads"]) - set(target["edits"])
        except (KeyError, TypeError) as error:
            raise ValueError(f"invalid widget scope: {error}") from error
        if unknown:
            raise ValueError(f"unknown commands for this widget: {sorted(unknown)}")


def parse(language, body, root, *, document=False):
    if language == "js":
        javascript(body, "module")
    elif language == "html":
        page = Page()
        page.feed(body)
        page.close()
        if document and not {"html", "head", "body"} <= page.elements:
            raise ValueError("expected a complete HTML document")
    elif language == "json":
        value = json.loads(body, parse_constant=invalid_constant)
        check_request(value, root)
        return value
    elif language == "toml":
        return tomllib.loads(body)
    else:
        raise ValueError(f"no Docs parser for {language}")


def validate_file(path, root):
    language = path.suffix[1:]
    body = path.read_text(encoding="utf-8")
    if language == "js":
        javascript(body, "commonjs")
        return
    if language == "mjs":
        language = "js"
    value = parse(language, body, root, document=True)
    if language in {"json", "toml"} and not isinstance(value, dict):
        raise ValueError("expected a configuration object")


def validate(fence, root):
    if fence.language in {"luau", "wgsl", "sql"}:
        # The native suites own the Luau, WGSL and DuckDB compilers.
        return False
    if fence.state == "output" and fence.language == "json":
        # A transcript can show several independent replies, one per line.
        try:
            json.loads(fence.body, parse_constant=invalid_constant)
        except json.JSONDecodeError as error:
            if error.msg != "Extra data":
                raise
            for line in fence.body.splitlines():
                json.loads(line, parse_constant=invalid_constant)
    else:
        parse(fence.language, fence.body, root)
    return True
