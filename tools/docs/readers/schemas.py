"""Read schema declarations for the reference tables.

Each call reads its own source files and returns plain cells in declaration
order. Missing or unsupported declarations fail the documentation check.
"""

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
        rows = [(p["name"], "Yes" if p["local"] else "No", p["base_url"] or "Custom")
                for p in presets]
        return Table(("Preset", "Local", "Base URL"), rows, [PRESETS], {"Base URL"})

    if name in ("providers", "presets"):
        columns = ("Preset", "Base URL", "Key")
        rows = [(p["name"], p["base_url"] or "Custom", p["key"].capitalize()) for p in presets]
        code = {"Base URL"}
        if name == "presets":
            columns = ("Id", *columns, "Environment Variable")
            rows = [(p["id"], *row, p["key_env"] or "None") for p, row in zip(presets, rows)]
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
        if definition.get("type") == "object":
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
        return f"{kind.capitalize()} (above {prop['exclusiveMinimum']}, up to {prop['maximum']})"
    return kind.capitalize() + bounds(prop, "minimum", "maximum")


def fields(record, definitions):
    properties = record["properties"]
    required = record.get("required", [])
    if not properties or not set(required) <= properties.keys():
        raise ValueError(f"{SCHEMA_REL}: expected declared fields for {required!r}")
    rows = [(key, field_type(value, definitions), "Yes" if key in required else "No")
            for key, value in properties.items()]
    return Table(("Key", "Type", "Required"), rows, [SCHEMA_REL], {"Key", "Type"})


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
        raise ValueError(f"{LIBRARY}: missing UI piece {name}")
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
        allowed = [option for option in options if forbidden.get(option) is not False]
        yield key, rules[key], ", ".join(allowed)


def controls(root, record, stock):
    sources = [SCHEMA_REL]
    options = record["properties"]["options"]["properties"]
    rows = []
    for kind, rule, allowed in variants(record, "kind", options):
        pattern = rule["bind"]["pattern"]
        match = re.fullmatch(r"\^\(([\w:.+|]+)\)\$|\^([\w:]+)\$", pattern)
        if not match:
            raise ValueError(f"{SCHEMA_REL}: unsupported target pattern {pattern}")
        targets = (match[1] or match[2]).replace("|", ", ").replace(":.+", ":…")
        row = (kind, targets, allowed)
        if stock:
            row += (stock_piece(root, f"control_{kind}", sources),)
        rows.append(row)
    columns = ("Kind", "Targets", "Options")
    if stock:
        columns += ("Stock Piece",)
    return Table(columns, rows, sources, columns)


def taxonomies(root, definitions):
    commands = tomllib.loads((root / COMMANDS).read_text(encoding="utf-8"))["commands"]
    patches = {c["name"]: json.loads(c["args"])["properties"]["patch"]["properties"]
               for c in commands if c["name"] in ("panel.patch", "control.patch")}
    panels = [definitions[ref["$ref"].removeprefix("#/$defs/")]["properties"]["primitive"]["const"]
              for ref in definitions["panel"]["oneOf"]]
    kinds = definitions["control"]["properties"]["kind"]["enum"]
    for command, field, values in (("panel.patch", "primitive", panels), ("control.patch", "kind", kinds)):
        if set(patches[command][field]["enum"]) != set(values):
            raise ValueError(f"{COMMANDS}: {command} {field} differs from {SCHEMA_REL}")
    draws = definitions["entity"]["properties"]["draw"]["enum"]
    rows = [("primitive", ", ".join(panels)), ("draw", ", ".join(draws)), ("kind", ", ".join(kinds))]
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
    columns = ("Frozen Primitive", "Stock Piece")
    return Table(columns, rows, sources, columns)


def cursor(root):
    registry = tomllib.loads((root / COMMANDS).read_text(encoding="utf-8"))
    state = json.loads(registry["fragments"]["cursor_state"])
    rows = [(key, prop["type"], prop["description"]) for key, prop in state["properties"].items()]
    return Table(("Field", "Type", "Meaning"), rows, [COMMANDS], {"Field", "Type"})


def read(name: str, root: Path) -> Table:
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
    if name in ("controls", "stock-controls"):
        return controls(root, definitions["control"], name == "stock-controls")
    if name == "taxonomies":
        return taxonomies(root, definitions)
    raise ValueError(f"unknown schema table {name!r}")
