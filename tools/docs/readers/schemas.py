"""Read schema declarations for the reference tables.

Each call reads its own source files and returns plain cells in declaration
order. Missing or unsupported declarations fail the documentation check.
"""

import ast
import json
import re
import tomllib
from pathlib import Path

from tools.docs.generate_piece_reference import SCHEMA_REL
from tools.docs.readers import Table

PRESETS = "sdk/python/caliper/agent/presets.json"
SCOPES = "src/core/commands/inline_chat_scopes.json"
COMMANDS = "registry/commands.toml"
LIBRARY = "src/compute/programs/library/pieces"


def preset_table(name, presets):
    if name == "addresses":
        rows = [(p["name"], "Yes" if p["local"] else "No", str(p["base_url"]))
                for p in presets]
        return Table(("Preset", "Local", "Base URL"), rows, [PRESETS], {"Base URL"})

    if name in ("providers", "presets"):
        columns = ("Preset", "Base URL", "Key")
        rows = [(p["name"], str(p["base_url"]), p["key"].capitalize()) for p in presets]
        code = {"Base URL"}
        if name == "presets":
            columns = ("Id", *columns, "Environment Variable")
            rows = [(p["id"], *row, str(p["key_env"])) for p, row in zip(presets, rows)]
            code.update(("Id", "Environment Variable"))
        return Table(columns, rows, [PRESETS], code)

    view, _, key = name.partition(" ")
    preset = next((p for p in presets if p["id"] == key), None)
    if preset is None:
        raise ValueError(f"{PRESETS}: unknown preset {key!r}")
    if view == "models":
        return Table(("Model",), [(model["name"],) for model in preset["models"]], [PRESETS])
    if view == "context":
        rows = [(role, f"{length:,}") for role, length in preset["context_length"].items()]
        return Table(("Role", "Tokens"), rows, [PRESETS], {"Role"})
    raise ValueError(f"unknown preset table {name!r}")


def bounds(prop, lower, upper):
    low, high = prop.get(lower), prop.get(upper)
    if low is None:
        return "" if high is None else f" (up to {high:,})"
    if high is None:
        return f" (at least {low:,})"
    return f" ({low:,})" if low == high else f" ({low:,} to {high:,})"


def field_type(prop, definitions):
    """Summarize the declared type, choices and bounds. Keep named records short."""
    if prop is True:
        return "Any"
    if "$ref" in prop:
        name = prop["$ref"].removeprefix("#/$defs/")
        definition = definitions[name]
        if definition.get("type") == "object" or "oneOf" in definition:
            return name
        prop = {**definition, **prop}
    if "anyOf" in prop:
        return " or ".join(field_type(item, definitions) for item in prop["anyOf"])
    if "enum" in prop:
        return ", ".join(prop["enum"])
    if "const" in prop:
        return str(prop["const"])
    kind = prop["type"]
    if isinstance(kind, list):
        return " or ".join(kind)
    if kind == "array":
        return "Array" + bounds(prop, "minItems", "maxItems") + " of " + field_type(prop["items"], definitions)
    if kind == "object" and "properties" in prop:
        # Mark optional nested keys because the Required column applies to the outer key.
        required = prop.get("required", [])
        fields = [key if key in required else key + "?" for key in prop["properties"]]
        return "{" + ", ".join(fields) + "}"
    if kind == "string":
        # A dtype is a list of choices with a literal pipe between adjacent names.
        pattern = prop.get("pattern", "")
        choices = re.fullmatch(r"\^\(([\w|]+)\)\(\\\|\(\1\)\)\{0,(\d+)\}\$", pattern)
        if choices:
            return f"1 to {1 + int(choices[2])} of " + choices[1].replace("|", ", ")
        return "String" + bounds(prop, "minLength", "maxLength")
    if "exclusiveMinimum" in prop:
        upper = f", up to {prop['maximum']}" if "maximum" in prop else ""
        return f"{kind.capitalize()} (above {prop['exclusiveMinimum']}{upper})"
    return kind.capitalize() + bounds(prop, "minimum", "maximum")


def fields(record, definitions):
    properties = record["properties"]
    required = record.get("required", [])
    if not properties or not set(required) <= properties.keys():
        raise ValueError(f"{SCHEMA_REL}: expected declared fields for {required!r}")
    rows = [(key, field_type(value, definitions), "Yes" if key in required else "No")
            for key, value in properties.items()]
    return Table(("Key", "Type", "Required"), rows, [SCHEMA_REL], {"Key", "Type"})


def one_pass(root, definitions):
    """Show required keys and the optional keys specific to a compute pass."""
    source = "registry/limits.toml"
    limits = tomllib.loads((root / source).read_text(encoding="utf-8"))["limit"]
    record = definitions["program_one_pass"]
    shared = definitions["program_instance"]["properties"]
    table = fields(record, definitions)

    def referenced(prop):
        return definitions[prop["$ref"].removeprefix("#/$defs/")]

    rows = []
    for key, kind, required in table.rows:
        if key in shared and key not in record["required"]:
            continue
        prop = record["properties"][key]
        if key == "wgsl":
            # JSON Schema counts characters. The wire protocol counts bytes.
            size = limits["program_source_max"]["value"]
            kind = (f"{prop['type'].capitalize()} ({prop['minLength']:,} to {prop['maxLength']:,} characters), "
                    f"up to {size:,} bytes")
        elif key == "inputs":
            item = referenced(prop["items"])
            pattern = item["properties"]["source"]["pattern"]
            prefix = re.match(r"\^(\w+:)", pattern)
            if not prefix:
                raise ValueError(f"{SCHEMA_REL}: unsupported input source pattern {pattern}")
            kind = field_type({**prop, "items": item}, definitions) + f", source = {prefix[1]}<name>"
        elif key == "output":
            output = referenced(prop)
            choices = field_type(output["properties"]["kind"], definitions)
            kind = f"{output['type'].capitalize()}, kind = {choices}"
        elif key == "limits":
            kind = field_type(referenced(prop), definitions)
        rows.append((key, kind, required))
    return Table(table.columns, rows, [SCHEMA_REL, source], table.code)


def stock_piece(root, name, sources):
    """The component kit selects the newest UI manifest for the component name."""
    versions = []
    for path in sorted((root / LIBRARY / name).glob("*/piece.toml")):
        sources.append(path.relative_to(root))
        manifest = tomllib.loads(path.read_text(encoding="utf-8"))
        if manifest["name"] != name:
            raise ValueError(f"{sources[-1]}: expected piece {name}")
        if "ui" in manifest and path.with_name("ui.luau").is_file():
            versions.append(manifest["version"])
    if not versions:
        raise ValueError(f"{LIBRARY}: missing interface manifest or script for {name}")
    return f"{name}@{max(versions)}"


def variants(record, field, options):
    """Match each discriminator to its schema branch, in enum order."""
    rules = {}
    for rule in record["allOf"]:
        key = rule["if"]["properties"][field]["const"]
        if key in rules:
            raise ValueError(f"{SCHEMA_REL}: duplicate {field} rule for {key}")
        rules[key] = rule["then"]["properties"]
    choices = record["properties"][field]["enum"]
    if rules.keys() != set(choices):
        raise ValueError(f"{SCHEMA_REL}: {field} rules differ from {choices}")
    for key in choices:
        forbidden = rules[key]["options"]["properties"]
        allowed = []
        for option, prop in options.items():
            if forbidden.get(option) is not False:
                values = f" ({', '.join(prop['enum'])})" if "enum" in prop else ""
                allowed.append(option + values)
        yield key, rules[key], ", ".join(allowed)


def controls(root, record, view):
    sources = [SCHEMA_REL]
    columns = ("Kind", "Targets")
    if view != "control-bindings":
        columns += ("Options",)
    if view != "controls":
        columns += ("Piece",)
    options = record["properties"]["options"]["properties"]
    rows = []
    for kind, rule, allowed in variants(record, "kind", options):
        pattern = rule["bind"]["pattern"]
        match = re.fullmatch(r"\^\(([\w:.+|]+)\)\$|\^([\w:]+)\$", pattern)
        if not match:
            raise ValueError(f"{SCHEMA_REL}: unsupported target pattern {pattern}")
        targets = (match[1] or match[2]).replace("|", ", ").replace(":.+", ":…")
        row = (kind, targets)
        if "Options" in columns:
            row += (allowed,)
        if "Piece" in columns:
            row += (stock_piece(root, f"control_{kind}", sources),)
        rows.append(row)
    return Table(columns, rows, sources, columns)


def panel_records(definitions):
    """Read the required discriminator common to the panel variants."""
    records = {}
    field = None
    for ref in definitions["panel"]["oneOf"]:
        record = definitions[ref["$ref"].removeprefix("#/$defs/")]
        properties = record["properties"]
        tags = [key for key in record["required"] if "const" in properties[key]]
        if len(tags) != 1 or (field is not None and field != tags[0]):
            raise ValueError(f"{SCHEMA_REL}: inconsistent panel discriminator in {ref}")
        field = tags[0]
        kind = properties[field]["const"]
        if kind in records:
            raise ValueError(f"{SCHEMA_REL}: duplicate panel kind {kind}")
        records[kind] = properties
    if not records:
        raise ValueError(f"{SCHEMA_REL}: missing panel variants")
    return field, records


def panel_arrays(definitions):
    _, panels = panel_records(definitions)
    groups = {}
    for kind, properties in panels.items():
        for key, prop in properties.items():
            if prop.get("type") == "array":
                groups.setdefault((key, prop["maxItems"]), []).append(kind)
    rows = [(key, str(limit), ", ".join(names)) for (key, limit), names in groups.items()]
    return Table(("Panel Key", "Maximum", "Panel Kinds"), rows, [SCHEMA_REL], {"Panel Key", "Panel Kinds"})


def taxonomies(root, definitions):
    commands = tomllib.loads((root / COMMANDS).read_text(encoding="utf-8"))["commands"]
    patches = {c["name"]: json.loads(c["args"])["properties"]["patch"]["properties"]
               for c in commands if c["name"] in ("panel.patch", "control.patch")}
    panel_key, panels = panel_records(definitions)
    kinds = definitions["control"]["properties"]["kind"]["enum"]
    for command, field, values in (("panel.patch", panel_key, panels), ("control.patch", "kind", kinds)):
        if set(patches[command][field]["enum"]) != set(values):
            raise ValueError(f"{COMMANDS}: {command} {field} differs from {SCHEMA_REL}")
    draws = definitions["entity"]["properties"]["draw"]["enum"]
    rows = [(panel_key, ", ".join(panels)), ("draw", ", ".join(draws)), ("kind", ", ".join(kinds))]
    return Table(("Field", "Values"), rows, [SCHEMA_REL, COMMANDS], {"Field", "Values"})


def frozen_panels(root):
    source = "src/core/blueprint/blueprint.h"
    header = (root / source).read_text(encoding="utf-8")
    parts = re.search(r"\bkFrozenPanelPrimitives\s*=\s*\{([^}]+)\}", header)
    if not parts:
        raise ValueError(f"{source}: missing frozen panel declaration")
    sources = [source]
    rows = []
    for entry in parts[1].strip().removesuffix(",").split(","):
        item = re.fullmatch(r"Primitive::(\w+)", entry.strip())
        if not item:
            raise ValueError(f"{source}: invalid panel primitive {entry}")
        rows.append((item[1], stock_piece(root, f"panel_{item[1]}", sources)))
    columns = ("Frozen Panel Kind", "Piece")
    return Table(columns, rows, sources, columns)


def cursor(root):
    registry = tomllib.loads((root / COMMANDS).read_text(encoding="utf-8"))
    state = json.loads(registry["fragments"]["cursor_state"])
    rows = [(key, prop["type"], "Yes" if key in state["required"] else "No", prop["description"])
            for key, prop in state["properties"].items()]
    return Table(("Field", "Type", "Required", "Command Description"), rows, [COMMANDS], {"Field", "Type"})


def nodes(root, definitions):
    header = "src/app/builder/node_editor_model.h"
    text = (root / header).read_text(encoding="utf-8")
    enum = re.search(r"\benum class NodeCategory\s*\{([^}]+)\}", text)
    if not enum:
        raise ValueError(f"{header}: missing NodeCategory")
    categories = [item.strip() for item in enum[1].strip().removesuffix(",").split(",")]
    catalog = re.fullmatch(r"\^\(([\w|]+)\):\.\+\$", definitions["catalog_id"]["pattern"])
    if not catalog:
        raise ValueError(f"{SCHEMA_REL}: unsupported catalog prefix pattern")
    source = definitions["source"]
    roots = [key for branch in source["oneOf"] for key in branch["required"]]
    if not set(roots) <= source["properties"].keys():
        raise ValueError(f"{SCHEMA_REL}: unknown source keys {roots}")
    choices = {
        "catalog": [key + ":" for key in catalog[1].split("|")],
        "source": [" or ".join(roots), *(k for k in source["properties"] if k not in roots)],
        "state": definitions["state_var"]["properties"]["type"]["enum"],
        "control": definitions["control"]["properties"]["kind"]["enum"],
        "program": definitions["program_output"]["properties"]["kind"]["enum"],
        "piece": definitions["program_instance"]["properties"]["piece"]["properties"]["from"]["enum"],
        "panel": panel_records(definitions)[1],
        "entity": definitions["entity"]["properties"]["draw"]["enum"],
    }
    if set(categories) != choices.keys():
        raise ValueError(f"{header}: expected schema choices for {categories}")
    rows = [(category, ", ".join(choices[category])) for category in categories]
    columns = ("Category", "Schema Values")
    return Table(columns, rows, [header, SCHEMA_REL], columns)


def reference_paths(prop, definitions, path):
    """Visit inline keys. Named records get their own rows, even when reused."""
    if not isinstance(prop, dict):
        return
    if "$ref" in prop:
        target = prop["$ref"].removeprefix("#/$defs/")
        if target == "reference" or {"$ref": "#/$defs/reference"} in definitions[target].get("anyOf", []):
            yield path
        return
    if prop.get("oneOf") == definitions["reference"]["oneOf"]:
        yield path
        return
    for option in prop.get("anyOf", []):
        yield from reference_paths(option, definitions, path)
    for key, child in prop.get("properties", {}).items():
        yield from reference_paths(child, definitions, f"{path}.{key}" if path else key)
    if "items" in prop:
        yield from reference_paths(prop["items"], definitions, path + "[]")
    if prop.get("additionalProperties"):
        yield from reference_paths(prop["additionalProperties"], definitions, path + ".*" if path else "*")


def places(definitions):
    rows = []
    for name, record in definitions.items():
        if record.get("type") == "object" and name != "reference":
            keys = list(reference_paths(record, definitions, ""))
            if keys:
                rows.append((name, ", ".join(keys)))
    columns = ("Schema Record", "Reference Paths")
    return Table(columns, rows, [SCHEMA_REL], columns)


def history(root, schema):
    source = "registry/limits.toml"
    limits = tomllib.loads((root / source).read_text(encoding="utf-8"))["limit"]
    definitions = schema["$defs"]
    depth = definitions["source"]["properties"]["history"]
    programs = schema["properties"]["program"]["maxItems"]
    resources = definitions["piece"]["properties"]["resources"]["maxItems"]
    total = limits["history_budget"]
    if total["derive"]["rule"] != "ram_share":
        raise ValueError(f"{source}: expected a RAM share for history_budget")
    rows = [
        ("Source history", f"{depth['minimum']:,} to {depth['maximum']:,} steps"),
        ("Default live depth", f"{limits['history_default_live_depth']['value']:,} steps"),
        ("All runs", f"{total['derive']['share'] * 100:g} percent of physical RAM, at least {total['floor']}"),
        ("Budget override", total["env"]),
        ("One source", limits["history_source_budget"]["floor"]),
        ("All published resources", limits["history_resource_budget"]["floor"]),
        ("Programs per blueprint", str(programs)),
        ("Resources per program", str(resources)),
        ("Resources per run", str(programs * resources)),
    ]
    for kind, key in (("buffer", "wire_resource_version_max_bytes"),
                      ("texture", "wire_resource_texture_version_max_bytes")):
        size = limits[key]["value"]
        mib, remainder = divmod(size, 1024 ** 2)
        rows.append((f"One {kind} version", f"{size:,} bytes" if remainder else f"{mib:,} MiB"))
    return Table(("Limit", "Value"), rows, [SCHEMA_REL, source])


def draw_library(root, *, passes=False):
    sources = []
    rows = []
    for path in sorted((root / LIBRARY).glob("*/*/piece.toml")):
        sources.append(path.relative_to(root))
        piece = tomllib.loads(path.read_text(encoding="utf-8"))
        if "draw" not in piece:
            continue
        pin = f"{piece['name']}@{piece['version']}"
        if passes:
            derive = piece.get("derive", {}).get("passes", [])
            draw = piece["draw"]
            rows.append((pin, str(len(derive)), str(len(draw["passes"])), draw["camera"]))
        else:
            rows.append((pin, piece["description"]))
    if not rows:
        raise ValueError(f"{LIBRARY}: no draw manifests")
    if passes:
        columns = ("Piece", "Derive Passes", "Draw Passes", "Camera Mode")
        return Table(columns, rows, sources, {"Piece", "Camera Mode"})
    return Table(("Piece", "Purpose"), rows, sources, {"Piece"})


def shader_imports(root):
    library = "src/compute/programs/library/lib"
    rows = []
    sources = []
    for path in sorted((root / library).glob("*/*.wgsl")):
        sources.append(path.relative_to(root))
        module = path.parent.name
        items = []
        for line in path.read_text(encoding="utf-8").splitlines():
            if not line.startswith(("fn ", "const ")):
                continue
            declaration = re.match(rf"(fn|const)\s+{re.escape(module)}__(\w+)\s*(?:\(([^)]*)\))?", line)
            if not declaration or (declaration[1] == "fn" and declaration[3] is None):
                raise ValueError(f"{sources[-1]}: unsupported declaration {line}")
            name = declaration[2]
            if declaration[1] == "fn":
                params = re.findall(r"(\w+)\s*:", declaration[3])
                name += "(" + ", ".join(params) + ")"
            items.append(name)
        if not items:
            raise ValueError(f"{sources[-1]}: no module declarations")
        rows.append((f"{module}@{path.stem}", ", ".join(items)))
    if not rows:
        raise ValueError(f"{library}: no shader modules")
    columns = ("Module", "Items")
    return Table(columns, rows, sources, columns)


def prelude(root):
    source = "src/compute/programs/draw_prelude.wgsl"
    text = (root / source).read_text(encoding="utf-8")
    rows = re.findall(r"^@group\((\d+)\)\s+@binding\((\d+)\)\s+var(?:<[^>]+>)?\s+(\w+):\s*([^;]+);",
                      text, re.MULTILINE)
    if not rows:
        raise ValueError(f"{source}: missing draw bindings")
    return Table(("Group", "Binding", "Name", "Type"), rows, [source], {"Name", "Type"})


def capabilities(root):
    source = "sdk/python/caliper/agent/capabilities.py"
    for node in ast.parse((root / source).read_text(encoding="utf-8")).body:
        if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == "CAPABILITY_NAMES"
                                                for t in node.targets):
            rows = [(name,) for name in ast.literal_eval(node.value)]
            return Table(("Field",), rows, [source], {"Field"})
    raise ValueError(f"{source}: missing CAPABILITY_NAMES")


def read(name: str, root: Path) -> Table:
    if name == "capabilities":
        return capabilities(root)
    if name in ("draw-library", "draw-passes"):
        return draw_library(root, passes=name == "draw-passes")
    if name == "imports":
        return shader_imports(root)
    if name == "prelude":
        return prelude(root)
    if name == "scopes":
        targets = json.loads((root / SCOPES).read_text(encoding="utf-8"))["targets"]
        rows = [(key, ", ".join(value["reads"]), ", ".join(value["edits"]))
                for key, value in targets.items()]
        columns = ("Target", "Reads", "Edits")
        return Table(columns, rows, [SCOPES], columns)
    if name in ("presets", "providers", "addresses") or name.startswith(("models ", "context ")):
        return preset_table(name, json.loads((root / PRESETS).read_text(encoding="utf-8"))["presets"])
    if name == "cursor":
        return cursor(root)
    if name == "frozen":
        return frozen_panels(root)

    schema = json.loads((root / SCHEMA_REL).read_text(encoding="utf-8"))
    definitions = schema["$defs"]
    if name == "root":
        return fields(schema, definitions)
    if name == "panel-arrays":
        return panel_arrays(definitions)
    if name == "nodes":
        return nodes(root, definitions)
    if name == "places":
        return places(definitions)
    if name == "history":
        return history(root, schema)
    if name == "one-pass":
        return one_pass(root, definitions)
    if name.startswith("fields "):
        definition = name.removeprefix("fields ")
        if definition not in definitions:
            raise ValueError(f"{SCHEMA_REL}: unknown definition {definition!r}")
        return fields(definitions[definition], definitions)
    if name == "forms":
        rows = [tuple(rule["required"]) for rule in definitions["reference"]["oneOf"]]
        return Table(("Form",), rows, [SCHEMA_REL], {"Form"})
    if name == "annotations":
        kinds = definitions["annotation"]["properties"]["kind"]["enum"]
        return Table(("Kind",), [(kind,) for kind in kinds], [SCHEMA_REL], {"Kind"})
    if name == "draws":
        options = definitions["entity_options"]["properties"]
        rows = [(kind, allowed) for kind, _, allowed in variants(definitions["entity"], "draw", options)]
        return Table(("Draw", "Options"), rows, [SCHEMA_REL], {"Draw", "Options"})
    if name in ("controls", "stock-controls", "control-bindings"):
        return controls(root, definitions["control"], name)
    if name == "taxonomies":
        return taxonomies(root, definitions)
    raise ValueError(f"unknown schema table {name!r}")
