"""Read the registry declarations and the public guides' copies of their limits."""

import ast
import json
import re
import tomllib
from decimal import Decimal
from fnmatch import fnmatchcase
from pathlib import Path

import yaml

from tools.boundaries.native_source import STRING_LITERAL, strip_comments
from tools.docs.generate_packages_reference import CMAKE_SET_RE, _strip_cmake_comments
from tools.docs.generate_piece_reference import SCHEMA_REL
from tools.docs.readers import Table
from tools.registry import registry as program


def active(root, kind):
    source = f"registry/{kind}.toml"
    data = tomllib.loads((root / source).read_text(encoding="utf-8"))
    entries = data["limit" if kind == "limits" else "entries"]
    return source, {key: entry for key, entry in entries.items() if entry["status"] == "active"}


def targets(root):
    rows = []
    for name in program.resolve_registries(root):
        handler = program.HANDLERS[name]
        outputs = (*handler.full_targets, *handler.block_targets)
        # Several blocks of a registry can share the same output file.
        for path in dict.fromkeys(target.rel for target in outputs):
            rows.append((f"registry/{name}.toml", path))
    return Table(("Registry", "Output"), rows, ["tools/registry/registry.py"], {"Registry", "Output"})


def schema(root):
    source, versions = active(root, "versions")
    data = json.loads((root / SCHEMA_REL).read_text(encoding="utf-8"))
    version = data["properties"]["caliper_blueprint"]["const"]
    matches = [row["value"] for row in versions.values()
               if any(copy["file"] == SCHEMA_REL for copy in row.get("copies", ()))]
    if matches != [version]:
        raise ValueError(f"{source}: expected one format version that matches {SCHEMA_REL}")
    return Table(("Schema File", "Format Version"), [(Path(SCHEMA_REL).name, str(version))],
                 [source, SCHEMA_REL], {"Schema File"})


def codes(root, kind, family):
    # A code can have many copies. Its source identifies the check that owns it.
    source, entries = active(root, "codes")
    domain, _, owner = family.rpartition(" ")
    members = [(key, row) for key, row in entries.items()
               if (not domain or key.startswith(domain + ".")) and fnmatchcase(row["source"], owner)]
    if kind == "cases":
        return Table(("Code",), [(key,) for key, _ in members], [source], {"Code"})
    rows = [(key, row["summary"]) for key, row in members]
    return Table(("Code", "Cause"), rows, [source], {"Code"})


def select(entries, family):
    """A single prefix selects a family. Space-separated globs span families."""
    if " " not in family:
        return [(key, row) for key, row in entries.items() if key.startswith(family + "_")]
    selected = set()
    for pattern in family.split():
        matches = {key for key in entries if fnmatchcase(key, pattern)}
        if not matches:
            raise ValueError(f"no active declaration for {pattern!r}")
        selected.update(matches)
    return [(key, row) for key, row in entries.items() if key in selected]


def limit_value(entry, *, budget=False):
    if "value" in entry:
        value = str(entry["value"])
    elif budget and entry["derive"]["rule"] == "ram_share":
        share = Decimal(str(entry["derive"]["share"])) * 100
        value = f"{share.normalize():f} percent of physical RAM"
    else:
        rule = entry["derive"]
        parameters = ", ".join(f"{k}={v}" for k, v in rule.items() if k != "rule")
        value = f"{rule['rule']} ({parameters})"
    if "floor" in entry:
        value += f", floor {entry['floor']}"
    if budget and "env" in entry:
        env = entry["env"]
        value += f" ({env if isinstance(env, str) else ', '.join(env)})"
    return value


def limits(root, kind, family):
    source, entries = active(root, "limits")
    if kind == "copies" or "/" in family:
        members = [(key, row) for key, row in entries.items()
                   if any(copy["file"] == family for copy in row.get("copies", ()))]
    else:
        members = select(entries, family)
    if kind == "settings":
        # Keep complete identifiers when rows do not share one prefix.
        if "/" in family or " " in family:
            rows = [(key, limit_value(row)) for key, row in members]
            return Table(("Setting", "Value"), rows, [source], {"Setting"})
        rows = [(key.removeprefix(family + "_").replace("_", " ").capitalize(), limit_value(row))
                for key, row in members]
        return Table(("Setting", "Value"), rows, [source])
    rows = [(row["summary"], limit_value(row, budget=kind == "budgets")) for _, row in members]
    return Table(("Limit", "Value"), rows, [source])


def program_limits(root):
    source, entries = active(root, "limits")
    data = json.loads((root / SCHEMA_REL).read_text(encoding="utf-8"))
    rows = []
    for key, field in data["$defs"]["program_limits"]["properties"].items():
        maximum = entries[f"program_{key}_max"]["value"]
        if maximum != field["maximum"]:
            raise ValueError(f"{source}: maximum for {key} differs from {SCHEMA_REL}")
        default = entries.get(f"program_default_{key}")
        rows.append((key, limit_value(default) if default else "—", str(maximum)))
    return Table(("Limit", "Registry Default", "Maximum"), rows, [source, SCHEMA_REL], {"Limit"})


def ui_guards(root, family):
    registry, entries = active(root, "limits")
    rows = []
    for key, entry in select(entries, family):
        # These copy declarations start with the constant name. The registry
        # check verifies the full pattern against each native declaration.
        names = dict.fromkeys(copy["pattern"].partition(" = ")[0] for copy in entry["copies"])
        if not names or not all(name.isidentifier() for name in names):
            raise ValueError(f"{registry}: expected named constants for {key}")
        value = entry["value"]
        limit = f"{value:,}"
        if any("Bytes" in name for name in names):
            limit += " B"
            if value % (1024**2) == 0:
                limit += f" ({value // 1024**2} MiB)"
            elif value % 1024 == 0:
                limit += f" ({value // 1024} KiB)"
        elif key.endswith(("_ms_default", "_ms_max")):
            limit += " ms"
        rows.append((key, ", ".join(names), limit))

    source = "src/runtime/interface_engine/ui_vm.cpp"
    text = strip_comments((root / source).read_text(encoding="utf-8"))
    # The VM declares its synchronous step count separately from the panel limits.
    steps = re.findall(r"^\s*constexpr std::uint64_t (synchronous_limit) = (\d+);", text, re.M)
    if len(steps) != 1:
        raise ValueError(f"{source}: expected one synchronous step limit")
    rows.append(("—", steps[0][0], f"{int(steps[0][1]):,}"))
    return Table(("Setting", "Guard", "Limit"), rows, [registry, source], {"Setting", "Guard"})


def suite_settings(root, family):
    cache = "CMakeLists.txt"
    tests = "tests/CMakeLists.txt"
    build = ".github/workflows/build.yml"
    entries = {}

    def declare(key, value):
        entries.setdefault(key, set()).add(str(value))

    for line in _strip_cmake_comments((root / cache).read_text(encoding="utf-8")).splitlines():
        match = CMAKE_SET_RE.fullmatch(line)
        if match and " CACHE " in line:
            declare(match[1], match[2] if match[2] is not None else match[3])
    text = _strip_cmake_comments((root / tests).read_text(encoding="utf-8"))
    for environment in re.findall(r'\bENVIRONMENT\s+"([^"]+)"', text):
        for item in environment.split(";"):
            key, sep, value = item.partition("=")
            if sep:
                declare(key, value)
    workflow = yaml.safe_load((root / build).read_text(encoding="utf-8"))
    for job in workflow["jobs"].values():
        for step in job.get("steps", ()):
            for key, value in step.get("env", {}).items():
                declare(key, value)
    rows = []
    for key, values in select(entries, family):
        if len(values) != 1:
            raise ValueError(f"conflicting test settings for {key}: {sorted(values)}")
        rows.append((key, next(iter(values))))
    return Table(("Variable", "Value"), rows, [cache, tests, build], {"Variable", "Value"})


def viewer_settings(root, family):
    build = "web/wasm/CMakeLists.txt"
    widget = "sdk/python/caliper/_widget.py"
    options = _strip_cmake_comments((root / build).read_text(encoding="utf-8"))
    entries = dict(re.findall(r"^\s*(-s[A-Z_]+)=(\S+)\s*$", options, re.M))
    module = ast.parse((root / widget).read_text(encoding="utf-8"))
    for node in module.body:
        if isinstance(node, ast.ClassDef) and node.name == "CaliperWidget":
            for field in node.body:
                if isinstance(field, ast.Assign) and isinstance(field.targets[0], ast.Name):
                    entries[field.targets[0].id] = ast.unparse(field.value)
    columns = ("Setting", "Declaration")
    return Table(columns, select(entries, family), [build, widget], columns)


def inputs(root, pin):
    name, _, version = pin.partition("@")
    if not name.isidentifier() or not version.isdecimal():
        raise ValueError(f"invalid piece pin {pin!r}")
    source = f"src/compute/programs/library/pieces/{name}/{version}/piece.toml"
    piece = tomllib.loads((root / source).read_text(encoding="utf-8"))
    if (piece["name"], piece["version"]) != (name, int(version)):
        raise ValueError(f"{source}: expected {pin}")
    rows = []
    for field in piece["inputs"]:
        low, high = field["rank_min"], field["rank_max"]
        rank = str(low) if low == high else f"{low} to {high}"
        rows.append((field["name"], field["dtype"], rank, field["title"]))
    return Table(("Input", "Type", "Rank", "Title and Dimensions"), rows, [source], {"Input", "Type"})


def agents(root):
    source = "src/agent/acp/agents.cpp"
    text = strip_comments((root / source).read_text(encoding="utf-8"))
    presets = re.search(r"static const std::vector<AgentPreset>\s+\w+\s*=\s*({.*?})\s*;", text, re.S)
    if not presets:
        raise ValueError(f"{source}: missing agent presets")
    # Only braces outside the string literals delimit lists.
    brackets = {"{": "[", "}": "]"}
    literal = re.sub(STRING_LITERAL.pattern + r"|[{}]", lambda m: brackets.get(m[0], m[0]), presets[1])
    try:
        rows = [(label, " ".join(argv)) for _, label, argv, _ in ast.literal_eval(literal)]
    except (SyntaxError, ValueError, TypeError) as error:
        raise ValueError(f"{source}: expected literal agent presets") from error
    return Table(("Agent", "Launch Command"), rows, [source], {"Launch Command"})


def mcp_options(root):
    source = "src/agent/mcp/main.cpp"
    text = strip_comments((root / source).read_text(encoding="utf-8"))
    # The first literal declares the server options. Later lines describe the service.
    synopsis = re.search(r'static const std::string\s+\w+\s*=\s*"usage: caliper-mcp ([^"\n]+)\\n"', text)
    option = r"\[(--[\w-]+) ([^\[\]]+)\]"
    if not synopsis or not re.fullmatch(rf"(?:{option}\s*)+", synopsis[1]):
        raise ValueError(f"{source}: expected the MCP option synopsis")
    rows = [(flag, value.replace("|", " or ")) for flag, value in re.findall(option, synopsis[1])]
    return Table(("Option", "Argument"), rows, [source], {"Option"})


def read(name: str, root: Path) -> Table:
    kind, _, family = name.partition(" ")
    if name == "targets":
        table = targets(root)
    elif name == "agents":
        table = agents(root)
    elif name == "mcp-options":
        table = mcp_options(root)
    elif name == "resources":
        source = "src/agent/mcp/resources.h"
        header = (root / source).read_text(encoding="utf-8")
        declarations = re.findall(
            r'^constexpr const char\* \w+Uri(?:Prefix)? = "([^"]+)";', header, re.M)
        table = Table(("URI or Prefix",), [(uri,) for uri in declarations], [source], {"URI or Prefix"})
    elif name == "schema":
        table = schema(root)
    elif name == "program-limits":
        table = program_limits(root)
    elif name == "devices torch":
        devices = program.load_registry(root, "devices")["devices"]
        rows = [(device["torch"],) for device in devices.values()]
        table = Table(("Input Device",), rows, ["registry/devices.toml"], {"Input Device"})
    elif not family:
        raise ValueError(f"unknown registry table {name!r}")
    elif kind == "inputs":
        table = inputs(root, family)
    elif kind == "ui-guards":
        table = ui_guards(root, family)
    elif kind == "test-settings":
        table = suite_settings(root, family)
    elif kind == "viewer-settings":
        table = viewer_settings(root, family)
    elif kind in ("codes", "cases"):
        table = codes(root, kind, family)
    elif kind in ("limits", "settings", "copies", "budgets"):
        table = limits(root, kind, family)
    elif kind == "env":
        source, entries = active(root, kind)
        # Local anchors in the registry refer to its own reference page.
        reference = Path(program.ENV_DOC_REL).relative_to("docs")
        rows = [(key, row["summary"].replace("](#", f"](../{reference}#")) for key, row in select(entries, family)]
        table = Table(("Variable", "Effect"), rows, [source], {"Variable"})
    else:
        raise ValueError(f"unknown registry table {name!r}")
    if not table.rows:
        raise ValueError(f"{table.sources[0]}: no declarations for {name!r}")
    return table
