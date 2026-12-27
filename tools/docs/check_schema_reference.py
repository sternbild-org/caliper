#!/usr/bin/env python3
"""Check manual reference tables against public declarations without rewriting pages.

Compare complete records where the table defines the fields. For examples and
abbreviated calls, compare only the stated facts. The check reads local files
on one thread and fails on a missing table, an invalid source or a mismatch.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path

if __package__:
    from .check_doc_references import ATX_RE, INLINE_CODE_RE, outside_fences
    from .generate_piece_reference import (
        SCHEMA_REL,
        UI_DEFS_REL,
        UI_VM_REL,
        render_call_card,
    )
else:
    from check_doc_references import ATX_RE, INLINE_CODE_RE, outside_fences
    from generate_piece_reference import (
        SCHEMA_REL,
        UI_DEFS_REL,
        UI_VM_REL,
        render_call_card,
    )

PRESETS = "sdk/python/caliper/agent/presets.json"
SCOPES = "src/core/commands/inline_chat_scopes.json"
BLUEPRINT = "builder/blueprint-format"
PIECES = "agents/pieces"
UI = "development/piece-interfaces"
PANELS = "development/panel-kind-addition"


def codes(cell: str) -> list[str]:
    return INLINE_CODE_RE.findall(cell)


def cells(line: str) -> list[str]:
    return [s.strip().replace(r"\|", "|") for s in re.split(r"(?<!\\)\|", line.strip("|"))]


class Table:
    """Locate one pipe table by section and column, independent of page line numbers."""

    def __init__(self, root: Path, page: str, section: str, column: str):
        self.where = f"docs/{page}.md ({section}, {column})"
        lines = outside_fences((root / f"docs/{page}.md").read_text(encoding="utf-8"))
        heading = ""
        self.rows = []
        for i, (number, line) in enumerate(lines):
            if match := ATX_RE.match(line):
                heading = match[2]
            if heading != section or not line.startswith("|") or cells(line)[0] != column:
                continue
            if self.rows:
                raise ValueError(f"{self.where}: duplicate table")
            self.header = cells(line)
            separator = cells(lines[i + 1][1])
            if len(separator) != len(self.header) or not all(re.fullmatch(":?-+:?", s) for s in separator):
                raise ValueError(f"{self.where}: invalid separator at {number + 1}")
            for n, body in lines[i + 2:]:
                if not body.startswith("|"):
                    break
                row = cells(body)
                if len(row) != len(self.header):
                    raise ValueError(f"{self.where}: invalid row at {n}")
                self.rows.append(row)
        if not self.rows:
            raise ValueError(f"{self.where}: missing or empty table")

    def equal(self, key, actual, expected):
        if actual != expected:
            raise ValueError(f"{self.where}: {key} gives {actual!r}, expected {expected!r}")

    def index(self, *, grouped=False):
        """Expand grouped field names before comparison. Preserve duplicate errors."""
        result = {}
        for key, *values in self.rows:
            names = codes(key) if grouped else [key.strip("`")]
            if not names:
                raise ValueError(f"{self.where}: missing name in {key}")
            for name in names:
                if name in result:
                    raise ValueError(f"{self.where}: repeated {name}")
                result[name] = values
        return result

    def fields(self, record, omit=(), enums=()):
        rows = self.index(grouped=True)
        props = record["properties"]
        self.equal("fields", sorted(rows), sorted(props.keys() - set(omit)))
        for name, values in rows.items():
            if "Required" in self.header:
                self.equal(name, values[1], "Yes" if name in record["required"] else "No")
        for name in enums:
            # The first sentence lists choices. Later sentences can repeat defaults.
            choices = codes(rows[name][0].split(". ", 1)[0])
            self.equal(name, sorted(choices), sorted(props[name]["enum"]))
        return rows

    def maximum(self, key, text, value):
        match = re.search(r"\bat most ([0-9,]+)\b", text, re.I)
        self.equal(key, int(match[1].replace(",", "")) if match else None, value)


def allowed_options(properties, rule):
    disabled = rule["then"]["properties"]["options"]["properties"]
    return sorted(key for key in properties if disabled.get(key) is not False)


def check_controls(root, control):
    props = control["properties"]
    fields = Table(root, BLUEPRINT, "Controls", "Key")
    fields.fields(control, {"x"}, ["kind"])
    for page, section in [(BLUEPRINT, "Controls"), ("builder/controls", "Control Kinds")]:
        table = Table(root, page, section, "Kind")
        rows = table.index()
        table.equal("kinds", sorted(rows), sorted(props["kind"]["enum"]))
        kinds = []
        for rule in control["allOf"]:
            kind = rule["if"]["properties"]["kind"]["const"]
            kinds.append(kind)
            spec = rule["then"]["properties"]
            pattern = spec["bind"]["pattern"].removeprefix("^").removesuffix("$")
            targets = pattern.removeprefix("(").removesuffix(")").split("|")
            # The two tables use placeholders for the variable suffix of a target.
            actual = [re.sub(r":<(?:name|id)>$", ":.+", t) for t in codes(rows[kind][0])]
            table.equal(f"{kind} targets", sorted(actual), sorted(targets))
            options = allowed_options(props["options"]["properties"].keys() - {"x"}, rule)
            value = rows[kind][1]
            table.equal(f"{kind} options", sorted(codes(value)) if options else value,
                        options or "None")
        table.equal("conditional kinds", sorted(kinds), sorted(rows))


def check_blueprint(root, schema):
    defs = schema["$defs"]
    state = Table(root, "builder/state-and-references", "State Table", "Key")
    states = state.fields(defs["state_var"], enums=["type"])
    choices = defs["state_var"]["properties"]["choices"]
    state.equal("choices", states["choices"][0], f'{choices["minItems"]} to {choices["maxItems"]:,} values')
    forms = Table(root, "builder/state-and-references", "Reference Forms", "Form")
    forms.equal("forms", sorted(forms.index()), sorted(k for r in defs["reference"]["oneOf"] for k in r["required"]))

    entity = Table(root, "builder/scene-entities", "Entity Table", "Key")
    entities = entity.fields(defs["entity"], {"x"}, ["draw"])
    pose = defs["entity"]["properties"]["pose"]["properties"]
    entity.equal("pose", sorted(re.findall(r"\w+", entities["pose"][0])), sorted(pose))
    draw = Table(root, "builder/scene-entities", "Draw Kinds", "Draw")
    rows = draw.index()
    draw.equal("kinds", sorted(rows), sorted(defs["entity"]["properties"]["draw"]["enum"]))
    options = defs["entity_options"]["properties"]
    for rule in defs["entity"]["allOf"]:
        kind = rule["if"]["properties"]["draw"]["const"]
        names = codes(rows[kind][1])
        if kind == "lines":
            # The lines row describes a difference relative to the points row.
            base, removed, added = re.split(" without |, plus ", rows[kind][1])
            fields = codes(rows[codes(base)[0]][1])
            for key in codes(removed):
                fields.remove(key)
            mode, choices, width = re.split(r" \(|\) and ", added)
            draw.equal("mode", sorted(codes(choices)), sorted(options["mode"]["enum"]))
            names = fields + codes(mode) + codes(width)
        draw.equal(kind, sorted(names), allowed_options(options, rule))
    annotation = Table(root, "builder/annotations", "Annotation Table", "Kind")
    annotation.equal("kinds", sorted(annotation.index()), sorted(defs["annotation"]["properties"]["kind"]["enum"]))

    control = defs["control"]
    check_controls(root, control)
    keys = Table(root, BLUEPRINT, "Blueprint Keys", "Key")
    # This table selects live and interactive keys, not the complete root object.
    panel = defs["panel_scene"]["properties"]
    by_place = {(place, name): content for names, place, content, _ in keys.rows for name in codes(names)}
    for place, name, props in [("Top level", "state", schema["properties"]),
                               ("Scene panel", "entity", panel), ("Panel", "annotation", panel)]:
        keys.maximum(name, by_place[place, name], props[name]["maxItems"])
    kinds = [name for place, name in by_place if place == "Control `kind`"]
    keys.equal("control kinds", sorted(kinds), sorted(control["properties"]["kind"]["enum"]))

    scene = Table(root, BLUEPRINT, "Scene Panel", "Option")
    options = panel["options"]["properties"]
    rows = scene.index()
    scene.equal("up", sorted(codes(rows["up"][0])), sorted(options["up"]["enum"]))
    for key in ("include", "exclude"):
        field = options[key]
        scene.equal(key, rows[key][0], f'{field["minItems"]} to {field["maxItems"]} entity path patterns')
    scene.maximum("views", rows["views"][0], options["views"]["maxItems"])
    for key in ("labels", "axes", "scale_bar"):
        scene.equal(key, rows[key][0].lower(), options[key]["type"])
    scene.equal("select", sorted(re.findall(r"\w+", rows["select"][0])), sorted(defs["select"]["properties"]))

    window = Table(root, "builder/time-cursor", "Window Step", "Key")
    fields = window.fields(defs["transform_window"], {"op", "x"})
    steps = defs["steps_or_reference"]["anyOf"][0]
    window.equal("steps", fields["steps"][0], f'Integer from {steps["minimum"]} to {steps["maximum"]:,}, or a reference')


def check_history(root, schema, limits):
    defs = schema["$defs"]
    table = Table(root, "builder/time-cursor", "Step History", "Rule")
    rows = table.index()
    history = defs["source"]["properties"]["history"]
    table.equal("depth", rows["Depth"][0].split(". ")[0],
                f'`history` is from {history["minimum"]} to {history["maximum"]:,} steps')
    share = limits["history_budget"]
    budget = f'{share["derive"]["share"] * 100:g} percent'
    floor = share["floor"]
    published = limits["history_resource_budget"]["floor"]
    count = defs["piece"]["properties"]["resources"]["maxItems"]
    programs = schema["properties"]["program"]["maxItems"]
    table.equal("budget", re.findall(r"\d+ (?:percent|MiB|resources)", rows["Budget"][0])[:4],
                [budget, floor, published, f"{count * programs} resources"])
    table = Table(root, PIECES, "Resources and Step History", "Limit")
    rows = table.index()
    table.equal("one program", rows["Resources of one program"][0].split(",")[0], str(count))
    table.equal("all programs", rows["Resources of all programs"][0],
                f"{count * programs}, {count} for each of the {programs} programs of a script")
    table.equal("budget", re.findall(r"\d+ (?:percent|MiB)", rows["Bytes of all resources"][0]),
                [published, budget, floor])


def check_program(root, defs, registry):
    program = Table(root, "agents/gpu-programs", "Programs", "Key")
    # The one-pass table omits metadata, uniform parameters and extensions.
    rows = program.fields(defs["program_one_pass"], {"title", "params", "x"})
    props = defs["program_one_pass"]["properties"]
    program.maximum("id", rows["id"][0], props["id"]["maxLength"])
    program.maximum("inputs", rows["inputs"][0], props["inputs"]["maxItems"])
    inputs = defs["program_input"]
    names = codes(rows["inputs"][0].split(",")[0])
    program.equal("input pair", sorted(names), sorted(inputs["required"]))
    axes = re.findall(r"\w+", codes(rows["workgroups"][0])[0])
    workgroups = props["workgroups"]
    program.equal("dimensions", (len(axes), len(axes)), (workgroups["minItems"], workgroups["maxItems"]))
    program.equal("output kinds", sorted(codes(rows["output"][0])),
                  sorted(defs["program_output"]["properties"]["kind"]["enum"]))
    limits = defs["program_limits"]
    program.equal("optional limits", sorted(codes(rows["limits"][0])),
                  sorted(limits["properties"].keys() - set(limits.get("required", []))))
    # The registry states bytes. JSON Schema maxLength counts characters.
    size = re.search(r"at most ([0-9,]+) KiB\b", rows["wgsl"][0])
    program.equal("source bytes", int(size[1].replace(",", "")) * 1024 if size else None,
                  registry["program_source_max"]["value"])


def check_pieces(root, defs):
    for section, column, name, enums in [
        ("Piece Manifest", "Key", "piece", []),
        ("Inputs and Parameters", "Input Key", "piece_input", ["kind"]),
        ("Inputs and Parameters", "Parameter Key", "piece_param", ["type"]),
        ("Resources", "Resource Key", "piece_resource", ["kind", "format"]),
        ("Draw Half", "Draw Key", "piece_draw", ["camera"]),
        ("Draw Half", "Pass Key", "piece_draw_pass", ["kind", "topology", "blend", "depth"]),
        ("Program Instances", "Key", "program_instance", []),
    ]:
        table = Table(root, PIECES, section, column)
        # Only inline pieces carry files. The instance table omits extensions.
        rows = table.fields(defs[name], {"files", "x"}, enums)
        props = defs[name]["properties"]
        if name == "piece":
            for key in ("inputs", "params", "resources", "imports", "depends"):
                table.maximum(key, rows[key][0], props[key]["maxItems"])
            table.maximum("description", rows["description"][0], props["description"]["maxLength"])
            for key in ("depends", "sample"):
                table.equal(key, sorted(codes(rows[key][0])), sorted(props[key]["items"]["required"]))
        elif name == "piece_input":
            *choices, separator, example = codes(rows["dtype"][0])
            pattern = props["dtype"]["pattern"]
            group = pattern.split(")")[0].removeprefix("^(")
            table.equal("dtype", sorted(choices), sorted(group.split("|")))
            table.equal("example", re.fullmatch(pattern, example) is not None and separator in example, True)
        elif name == "piece_resource":
            for key in ("width", "height"):
                table.maximum(key, rows[key][0], props[key]["maximum"])
        elif name == "piece_draw":
            for key in ("buffers", "targets"):
                table.maximum(key, rows[key][0], props[key]["maxItems"])
            for key in ("frame_ms", "memory_mb"):
                table.maximum(key, rows[key][0], props[key]["maximum"])
            table.equal("pick", sorted(codes(rows["pick"][0])), sorted(props["pick"]["required"]))
            table.equal("targets", sorted(codes(rows["targets"][0])), sorted(props["targets"]["items"]["properties"]))
            passes = props["passes"]
            table.equal("passes", rows["passes"][0].split(" passes")[0],
                        f'{passes["minItems"]} to {passes["maxItems"]}')
        elif name == "piece_draw_pass":
            table.maximum("vertices", rows["vertices"][0], props["vertices"]["maximum"])
        elif name == "program_instance":
            table.equal("pin", sorted(codes(rows["piece"][0])), sorted(props["piece"]["properties"]))


def check_library(root, defs):
    library = root / "src/compute/programs/library/pieces"
    stock = {}
    draws = {}
    for path in library.glob("*/*/piece.toml"):
        piece = tomllib.loads(path.read_text(encoding="utf-8"))
        name, version = piece["name"], piece["version"]
        if "ui" in piece and (path.parent / "ui.luau").is_file():
            # The component kit selects the newest UI version of each stock piece.
            stock[name] = max(version, stock.get(name, version))
        if "draw" in piece:
            draws[f"{name}@{version}"] = piece

    variants = [defs[ref["$ref"].split("/")[-1]] for ref in defs["panel"]["oneOf"]]
    # Each panel variant requires one constant field that identifies its kind.
    panel_kind, = {key for variant in variants for key in variant["required"]
                   if "const" in variant["properties"][key]}
    panels = [variant["properties"][panel_kind]["const"] for variant in variants]
    controls = defs["control"]["properties"]["kind"]["enum"]
    taxonomy = Table(root, PANELS, "Visual Taxonomies", "Taxonomy")
    kinds = taxonomy.index()
    taxonomy.equal("panels", sorted(codes(kinds["blueprint::Primitive"][1])), sorted(panels))
    taxonomy.equal("controls", sorted(codes(kinds["blueprint::ControlKind"][1])), sorted(controls))
    taxonomy.equal("draws", sorted(codes(kinds["blueprint::DrawKind"][1].partition(":")[2])),
                   sorted(defs["entity"]["properties"]["draw"]["enum"]))
    commands = tomllib.loads((root / "registry/commands.toml").read_text(encoding="utf-8"))["commands"]
    args = {c["name"]: c["args"] for c in commands if "args" in c}
    for command, field, choices in [("panel.patch", panel_kind, panels), ("control.patch", "kind", controls)]:
        patch = json.loads(args[command])["properties"]["patch"]["properties"]
        taxonomy.equal(command, sorted(choices), sorted(patch[field]["enum"]))

    for page, section, column, prefix, choices in [
        (PANELS, "Frozen Primitive Lowering", "Frozen Primitive", "panel", set(panels) - {"ui"}),
        (UI, "Panel Primitives", "`blueprint::Primitive`", "panel", set(panels) - {"ui"}),
        (UI, "Control Kinds", "`blueprint::ControlKind`", "control", controls),
        ("builder/controls", "Control Kinds", "Kind", "control", controls),
    ]:
        table = Table(root, page, section, column)
        rows = table.index()
        table.equal("kinds", sorted(rows), sorted(choices))
        for kind, values in rows.items():
            name = f"{prefix}_{kind}"
            cell = values[-1] if page == "builder/controls" else values[0]
            table.equal(kind, codes(cell)[0], f"{name}@{stock[name]}")

    section = "Built-In Piece Library and Interpretability Pieces"
    table = Table(root, "development/graphics-and-pieces", section, "Piece")
    for pin, (derive, draw, camera, _) in table.index().items():
        piece = draws[pin]
        table.equal(pin, (int(derive), int(draw), camera.strip("`")),
                    (len(piece["derive"]["passes"]), len(piece["draw"]["passes"]), piece["draw"]["camera"]))
    sources = Table(root, PIECES, "Piece Sources", "Piece")
    for pin in sources.index():
        if pin not in draws:
            raise ValueError(f"{sources.where}: unknown drawing piece {pin}")


def check_graph(root, defs):
    table = Table(root, "builder/node-editor", "Graph Nodes and Pins", "Category")
    rows = table.index()
    pattern = defs["catalog_id"]["pattern"]
    prefixes = pattern.removeprefix("^(").removesuffix("):.+$").split("|")
    table.equal("CATALOG", sorted(codes(rows["CATALOG"][0])), sorted(p + ":" for p in prefixes))
    source = defs["source"]
    alternatives = [key for rule in source["oneOf"] for key in rule["required"]]
    table.equal("SOURCE", sorted(codes(rows["SOURCE"][0])[1:]),
                sorted(source["properties"].keys() - {"id", "transform", "x"}))
    table.equal("alternatives", sorted(codes(rows["SOURCE"][0])[1:-1]), sorted(alternatives))
    for key, record, field in [("CONTROL", "control", "kind"), ("ENTITY", "entity", "draw")]:
        table.equal(key, sorted(codes(rows[key][0])[1:]), sorted(defs[record]["properties"][field]["enum"]))
    pin = defs["program_instance"]["properties"]["piece"]["properties"]
    table.equal("PIECE", sorted(codes(rows["PIECE"][0])), sorted(pin["from"]["enum"]))
    table.equal("WGSL", sorted(codes(rows["WGSL"][1].rsplit(",", 1)[-1])),
                sorted(defs["program_output"]["properties"]["kind"]["enum"]))


def check_presets(root, presets):
    startup = Table(root, "agents/inline-chat-startup", "Presets", "Id")
    setup = Table(root, "agents/inline-chat-setup", "Provider Choice", "Preset")
    settings = Table(root, "agents/inline-prompt", "App Settings", "Row")
    ids = startup.index()
    names = setup.index()
    startup.equal("ids", sorted(ids), sorted(p["id"] for p in presets))
    setup.equal("names", sorted(names), sorted(p["name"] for p in presets))
    fixed, editable = [], []
    for preset in presets:
        key, name, url = preset["id"], preset["name"], preset["base_url"]
        startup.equal(key, (ids[key][0], codes(ids[key][1])[0]), (name, url or "--base-url"))
        mode = "editable" if preset["local"] else "fixed"
        setup.equal(name, names[name][0], f"`{url}`, {mode}" if url else "The address you type")
        (editable if not url or preset["local"] else fixed).append(name)

    address = settings.index()["Base URL"][0]
    groups = re.match(r"Fixed text for (.+?)\. An editable field for (.+?), with ", address)
    if not groups:
        raise ValueError(f"{settings.where}: cannot read the Base URL groups")
    for group, expected in zip(groups.groups(), (fixed, editable)):
        settings.equal("Base URL", sorted(group.replace(", and ", ", ").split(", ")), sorted(expected))


def check_scopes(root, targets):
    table = Table(root, "agents/inline-chat", "Tool Scope", "Target")
    rows = table.index()
    table.equal("target count", len(rows), len(targets))
    for target, scope in targets.items():
        label = target.replace("_", " ")
        if target.endswith("_property"):
            label = "property of a " + target.removesuffix("_property")
        read, edit = rows["A " + label]
        reads = codes(read)
        if read.startswith("The panel reads and "):
            reads += codes(rows["A panel"][0])
        table.equal(f"{target} reads", sorted(reads), sorted(scope["reads"]))
        table.equal(f"{target} edits", sorted(codes(edit)), sorted(scope["edits"]))


def check_records(root, source):
    """Check complete field lists per named record, including optional types."""
    table = Table(root, UI, "Option and Record Types", "Type Name")
    types = dict(re.findall(r"^export type (\w+) = ([^\n]*\{\n.*?^\}|[^\n]+)", source, re.M | re.S))
    records = {}
    for name, (cell,) in table.index().items():
        prefix, brace, body = types[name].partition("{\n")
        parts = codes(cell)
        if not brace:
            table.equal(name, parts, [prefix])
            continue
        if prefix:
            # PickTarget spells out the scalar union that the page calls PickKey.
            alias, record = parts
            table.equal(name, types[alias] + " | ", prefix)
            parts = [field.strip() for field in record[1:-1].split(",")]
        fields = [line.strip().removeprefix("read ").rstrip(",") for line in body.splitlines()[:-1]]
        table.equal(name, sorted(parts), sorted(fields))
        records[name] = fields

    area = Table(root, UI, "Free Fractional Layout", "Option")
    stated = [f"{key}: {codes(row[0])[0]}" for key, row in area.index().items()]
    area.equal("AreaOpts", sorted(stated), sorted(records["AreaOpts"]))
    return records


def check_calls(root, source, records):
    """Compare qualified names and call versus value form, independent of argument labels."""
    card = render_call_card(source, (root / UI_VM_REL).read_text(encoding="utf-8"))
    declared = set(re.findall(r"^\| `(\w+\.\w+(?:\(\))?)` \|", card, re.M))
    declared.update("ctx." + field.split(":")[0] for field in records["UiContext"])
    # Some sections show examples. Only complete module lists can detect omissions.
    for section, column, complete in [
        ("Layout and Widgets", "Module", []),
        ("Unified Coordinate Spaces", "Module", ["canvas"]),
        ("GPU Scene Views", "Module", ["scene"]),
        ("Source-Bound Views", "Function", []),
        ("Linked Key Spaces", "Function", []),
        ("Theme Tokens, Data Access, Picks, and Commands", "Module", ["state", "params", "cursor", "picks", "anim", "cmd"]),
        ("Motion and Easing", "Function", ["anim"]),
        ("Host-Loaded Furniture Modules", "Module", []),
    ]:
        table = Table(root, UI, section, column)
        seen = set()
        for owner, signatures, _ in table.rows:
            label, = codes(owner)
            members = codes(signatures)
            if not members:
                raise ValueError(f"{table.where}: missing member for {label}")
            for member in members:
                name, call, _ = member.partition("(")
                if "." not in name:
                    name = f"{label}.{name}"
                table.equal(name, name.split(".")[0] if column == "Module" else name, label)
                selector = name + ("()" if call else "")
                if selector not in declared or selector in seen:
                    raise ValueError(f"{table.where}: unknown or repeated member {selector}")
                seen.add(selector)
        for module in complete:
            prefix = module + "."
            table.equal(module, sorted(m for m in seen if m.startswith(prefix)),
                        sorted(m for m in declared if m.startswith(prefix)))


def check(root):
    schema = json.loads((root / SCHEMA_REL).read_text(encoding="utf-8"))
    limits = tomllib.loads((root / "registry/limits.toml").read_text(encoding="utf-8"))["limit"]
    check_blueprint(root, schema)
    check_history(root, schema, limits)
    defs = schema["$defs"]
    check_graph(root, defs)
    check_program(root, defs, limits)
    check_pieces(root, defs)
    check_library(root, defs)
    source = (root / UI_DEFS_REL).read_text(encoding="utf-8")
    records = check_records(root, source)
    check_calls(root, source, records)
    check_presets(root, json.loads((root / PRESETS).read_text(encoding="utf-8"))["presets"])
    check_scopes(root, json.loads((root / SCOPES).read_text(encoding="utf-8"))["targets"])


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--check", action="store_true", help="verify the manual tables (default)")
    args = parser.parse_args()
    try:
        check(args.root)
    except (OSError, ValueError, KeyError, IndexError, TypeError) as error:
        print(f"Schema reference check failed: {error}", file=sys.stderr)
        return 1
    print("Manual reference tables match the selected declarations.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
