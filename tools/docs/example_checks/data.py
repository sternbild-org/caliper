"""Parse data and browser examples without running a page program."""

import json
import subprocess
import tomllib
from html.parser import HTMLParser

from jsonschema import Draft202012Validator, ValidationError

from tools.navigation.move_files import read_rules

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


def check_schema(value, schema, kind):
    try:
        Draft202012Validator(schema).validate(value)
    except ValidationError as error:
        raise ValueError(f"{kind} {error.json_path}: {error.message}") from error


def check_request(value, root):
    """Read the command descriptors and widget scope without loading a client."""
    if not isinstance(value, dict):
        return
    commands = root / "src/core/commands"
    if value.keys() & {"gestures", "check_bad_data", "check_sizes"}:
        table = json.loads((commands / "command_table.json").read_text(encoding="utf-8"))
        for command in table["commands"]:
            if command["name"] == "blueprint.check":
                check_schema(value, command["args"], command["name"])
                break
        else:
            raise ValueError("missing blueprint.check descriptor")
    if "mcpServers" in value and "_meta" in value:
        scopes = json.loads((commands / "inline_chat_scopes.json").read_text(encoding="utf-8"))
        field = "_meta.caliper.widget"
        try:
            widget = value
            for key in field.split("."):
                widget = widget[key]
            if not isinstance(widget["preview"], str) or not widget["preview"]:
                raise ValueError(f"{field}.preview needs a preview ID")
            target = widget["target"]
            kind = target["kind"]
            if kind == "property":
                kind = "panel_property" if "panel" in target else "source_property"
            rule = scopes["targets"][kind]
            unknown = set(widget.get("scope", [])) - set(rule["reads"]) - set(rule["edits"])
        except (KeyError, TypeError) as error:
            raise ValueError(f"invalid {field}: {error}") from error
        if unknown:
            raise ValueError(f"unknown commands for this widget: {sorted(unknown)}")


def check_blueprint(value, root):
    """Check a complete blueprint or the declarations shown in a table excerpt."""
    path = root / "src/core/blueprint/schema/caliper-blueprint-v4.schema.json"
    schema = json.loads(path.read_text(encoding="utf-8"))
    if "caliper_blueprint" in value:
        check_schema(value, schema, path.name)
    elif "name" in value and value.keys() & {"ui", "draw", "derive"}:
        check_schema([value], {**schema["properties"]["piece"], "$defs": schema["$defs"]}, "piece")
    elif isinstance(value.get("panel"), dict) and "annotation" in value["panel"]:
        # [[panel.annotation]] alone omits the parent [[panel]].
        annotations = schema["$defs"]["panel_scene"]["properties"]["annotation"]
        check_schema(value["panel"]["annotation"], {**annotations, "$defs": schema["$defs"]}, "annotation")
    elif value.keys() & schema["properties"].keys():
        # The excerpt omits the version header. Keep all constraints on the tables.
        version = schema["properties"]["caliper_blueprint"]["const"]
        check_schema({"caliper_blueprint": version, **value}, schema, path.name)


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
        if isinstance(value, dict) and "caliper_blueprint" in value:
            check_blueprint(value, root)
        return value
    elif language == "toml":
        value = tomllib.loads(body)
        check_blueprint(value, root)
        return value
    else:
        raise ValueError(f"no Docs parser for {language}")


def validate_file(path, root):
    # The move utility reads its rules directly from the file.
    if path.name.endswith(".moves.tsv"):
        read_rules(path)
        return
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
    if fence.language == "toml":
        value = tomllib.loads(fence.body)
        if "program" in value and "caliper_blueprint" not in value:
            if fence.state != "fragment":
                return False
            # A cut can show where to insert the piece digest. Check every
            # supplied field against the schema, including any actual digest.
            for program in value["program"]:
                pin = program.get("piece", {})
                if pin.get("hash") == "sha256:...":
                    del pin["hash"]
        if "draw" in value and "name" not in value:
            return fence.state == "fragment"  # Draw excerpts need the manifest's resources.
        check_blueprint(value, root)
    elif fence.state == "output" and fence.language == "json":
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
