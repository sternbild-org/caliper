"""Read Caliper Net tables from local declarations and golden frames.

Each call owns its data and raises ValueError for an invalid declaration.
One Command Path item 14, Checked Input, replaces separate message
declarations with a shared source.
"""

import ast
import json
import math
import re
import struct
import tomllib
from pathlib import Path

from tools.boundaries.native_source import strip_comments
from tools.colors import shared_colors
from tools.docs.generate_piece_reference import eval_cpp_expr
from tools.docs.readers import Table, wire_frames

MESSAGES = "sdk/js/protocol/messages.ts"
FRAME = "sdk/js/protocol/frame.ts"
FIXTURES = Path("tests/support/fixtures/wire_v3/v3_2")


def _macros(root: Path) -> dict[str, str]:
    header = (root / wire_frames.HEADER).read_text(encoding="utf-8")
    header = re.sub(r"/\*.*?\*/|//[^\n]*", "", header, flags=re.S)
    return dict(re.findall(r"^#define[ \t]+CALIPER_NET_(\w+)[ \t]+(.+?)\s*$", header, re.M))


def _number(key: str, value: str) -> int | float:
    if re.fullmatch(r"(?:0[xX][0-9a-fA-F]+|\d+)[uU]?", value):
        return int(value.rstrip("uU"), 0)
    if re.fullmatch(r"\d+\.\d+", value):
        return float(value)
    raise ValueError(f"{wire_frames.HEADER}: expected a literal for CALIPER_NET_{key}")


def _limits(macros: dict[str, str]) -> Table:
    def display(key, value):
        # The header expresses frame and metadata sizes as shifts in bytes.
        shift = re.fullmatch(r"\((\d+u?\s*<<\s*\d+)\)", value)
        if shift and key.endswith("_BYTES"):
            return eval_cpp_expr(shift[1])
        return f"{_number(key, value):,}"

    rows = [(f"CALIPER_NET_{key}", display(key, value)) for key, value in macros.items()]
    if not rows:
        raise ValueError(f"{wire_frames.HEADER}: no matching limits")
    return Table(("Constant", "Value"), rows, [wire_frames.HEADER], code={"Constant"})


def _group(declarations: dict, first: str, last: str) -> dict:
    """Keep the declaration order within a group of related fields or macros."""
    keys = list(declarations)
    return {key: declarations[key] for key in keys[keys.index(first):keys.index(last) + 1]}


def _column(title, values, sources, *, code=True):
    rows = [(value,) for value in values]
    if not rows:
        raise ValueError(f"no {title} declarations in {sources}")
    return Table((title,), rows, sources, code={title} if code else ())


def _colormaps(root: Path) -> Table:
    entries = shared_colors.load_definitions(root)["colormaps"]["entries"]
    constants = {key: _number(key, value) for key, value in _macros(root).items() if key.startswith("COLORMAP_")}
    rows = []
    for entry in entries:
        if not entry["live_wire_v3"]:
            continue
        key = "COLORMAP_" + entry["name"].upper()
        if constants.pop(key, None) != entry["id"]:
            raise ValueError(f"{wire_frames.HEADER}: colormap {key} differs from {shared_colors.SOURCE_REL}")
        rows.append((str(entry["id"]), entry["name"], f"CALIPER_NET_{key}"))
    if not rows or constants:
        raise ValueError(f"{wire_frames.HEADER}: live colormaps differ from {shared_colors.SOURCE_REL}")
    return Table(("Id", "Name", "Constant"), rows, [shared_colors.SOURCE_REL, wire_frames.HEADER],
                 code={"Name", "Constant"})


def _dtypes(root: Path) -> Table:
    types = wire_frames.read("dtypes", root)
    extensions = {key.removeprefix("DTYPE_").lower() for key in _macros(root) if key.startswith("DTYPE_")}
    # The return type of each section accessor names its browser array.
    module = (root / FRAME).read_text(encoding="utf-8")
    arrays = dict(re.findall(r"^export function (\w+)\(\w+: Section\): (\w+Array)\b", module, re.M))
    rows = [(*row, arrays[row[1]]) for row in types.rows if row[1] in extensions]
    if not rows or len(rows) != len(extensions):
        raise ValueError(f"{wire_frames.HEADER}: missing extension dtype")
    return Table((*types.columns, "TypedArray"), rows, [*types.sources, FRAME], code={*types.code, "TypedArray"})


def _part_lists(text: str, symbol: str) -> dict:
    declaration = re.search(rf"^export const {symbol}: [^\n]+ = \{{\n(.*?)^\}};", text, re.M | re.S)
    if not declaration:
        raise ValueError(f"{MESSAGES}: missing {symbol}")
    result = {}
    for line in declaration[1].splitlines():
        key, _, values = line.strip().removesuffix(",").partition(":")
        result[key] = ast.literal_eval(values.strip())
    return result


def _parts(text: str) -> Table:
    sections = _part_lists(text, "PART_SECTIONS")
    keys = _part_lists(text, "PART_KEYS")
    if not sections or sections.keys() != keys.keys():
        raise ValueError(f"{MESSAGES}: part lists differ")
    rows = [(part, ", ".join(names) or "none", ", ".join(keys[part])) for part, names in sections.items()]
    columns = ("Part", "Sections", "Keys")
    return Table(columns, rows, [MESSAGES], code=columns)


def _declarations(text: str) -> dict[str, str]:
    """Index module declarations, ignoring quoted text and nested scopes."""
    tokens = r"""'(?:\\.|[^'\\])*'|"(?:\\.|[^"\\])*"|`(?:\\.|[^`\\])*`|[{}]|^(?:export )?(?:type|interface) (\w+)\b"""
    declarations = {}
    depth = 0
    code = strip_comments(text)
    for token in re.finditer(tokens, code, re.M):
        if token[1] and depth == 0:
            if token[1] in declarations:
                raise ValueError(f"{MESSAGES}: repeated declaration {token[1]}")
            declarations[token[1]] = token.end()
        depth += (token[0] == "{") - (token[0] == "}")
    return {name: code[start:].lstrip() for name, start in declarations.items()}


def _members(body: str) -> dict[str, str]:
    """Read every property, keeping an inline record as one field."""
    fields = {}
    while body:
        field = re.match(r"(?:readonly\s+)?(\w+)(\??):\s*((?:[^;{}\n]|\{[^{}]*\})+)(?:;|$)", body)
        if not field or field[1] in fields:
            raise ValueError(f"{MESSAGES}: unsupported or repeated field {body.splitlines()[0]!r}")
        fields[field[1]] = field[3].strip() + (" | undefined" if field[2] else "")
        body = body[field.end():].strip()
    return fields


def _interface(declarations: dict[str, str], name: str, path=()) -> dict[str, str]:
    if name in path or name not in declarations:
        raise ValueError(f"{MESSAGES}: unresolved interface {name}")
    source = declarations[name]
    alias = re.match(r"=\s*(\w+)\s*;", source)
    if alias:
        return _interface(declarations, alias[1], (*path, name))
    record = re.match(r"(?:extends\s+([\w,\s]+)|=)?\s*\{((?:[^{}]|\{[^{}]*\})*)\}", source)
    if not record:
        raise ValueError(f"{MESSAGES}: unsupported interface {name}")
    fields = {}
    if record[1]:
        for base in record[1].split(","):
            fields.update(_interface(declarations, base.strip(), (*path, name)))
    return fields | _members(record[2].strip())


def _field_type(declarations: dict[str, str], kind: str, path=()) -> str:
    """The prose supplies wire constraints that the JavaScript type cannot express."""
    if kind.endswith(" | undefined"):
        return _field_type(declarations, kind.removesuffix(" | undefined"), path) + ", optional"
    if kind in {"number", "string", "boolean"}:
        return kind
    if kind.endswith("[]"):
        item = _field_type(declarations, kind[:-2], path)
        return "array of " + item + "s" if item in {"object", "string"} else "array"
    if kind.startswith(("{", "Record<")):
        return "object"
    if "|" in kind:
        types = dict.fromkeys(_field_type(declarations, part.strip(), path) for part in kind.split("|"))
        return " or ".join(types)
    if re.fullmatch(r"'[^']+'", kind):
        return "string"
    if kind in {"Uint8Array", "BigInt64Array"}:
        return kind
    if kind in path or kind not in declarations:
        raise ValueError(f"{MESSAGES}: unresolved type {kind}")
    alias = re.match(r"=\s*([^;]+);", declarations[kind])
    return _field_type(declarations, alias[1].strip(), (*path, kind)) if alias else "object"


def _message_fields(root: Path, name: str) -> Table:
    declarations = _declarations((root / MESSAGES).read_text(encoding="utf-8"))
    mode, title, owner = name.split()
    interface, _, member = owner.partition(".")
    fields = _interface(declarations, interface)
    if member:
        body = fields[member]
        if not body.startswith("{") or not body.endswith("}"):
            raise ValueError(f"{MESSAGES}: expected inline record {owner}")
        fields = _members(body[1:-1].strip())
    if mode == "fields":
        return _column(title, fields, [MESSAGES])
    rows = [(key, _field_type(declarations, kind)) for key, kind in fields.items()]
    return Table((title, "Type"), rows, [MESSAGES], code={title})


def _piece_form(root: Path) -> Table:
    sources = []

    def frame(stem):
        source = FIXTURES / f"{stem}.json"
        sources.append(source)
        return json.loads((root / source).read_text(encoding="utf-8"))["meta"]

    # The decoder renames the wire key for array names. Read it on the wire.
    plain = frame("scene_update_points")
    bundled = frame("scene_update_points_bundle")
    rows = []
    for key, value in bundled.items():
        if key in plain:
            continue
        if isinstance(value, list) and value and all(isinstance(item, str) for item in value):
            kind = "array of strings"
        elif isinstance(value, dict):
            kind = "object"
        elif isinstance(value, str):
            kind = "string"
        else:
            raise ValueError(f"{sources[-1]}: unknown piece field {key}")
        rows.append((key, kind))
    return Table(("Key", "Type"), rows, sources, code={"Key"})


def _resources(root: Path) -> Table:
    """Read published resource IDs in manifest order and strides from the wire."""
    sources = []
    bundles = {}
    for path in sorted((root / FIXTURES).glob("scene_update_*_bundle.json")):
        sources.append(path.relative_to(root))
        meta = json.loads(path.read_text(encoding="utf-8"))["meta"]
        pin = meta["piece"]
        bundles.setdefault((pin["name"], pin["version"]), []).append((path, meta))

    rows = []
    for (piece, version), examples in sorted(bundles.items()):
        manifest = Path("src/compute/programs/library/pieces") / piece / str(version) / "piece.toml"
        sources.append(manifest)
        data = tomllib.loads((root / manifest).read_text(encoding="utf-8"))
        if (data["name"], data["version"]) != (piece, version):
            raise ValueError(f"{manifest}: scene pin differs from the manifest")
        for resource in data["resources"]:
            if not resource.get("publish", True):
                continue
            key = resource["id"]
            strides = set()
            for path, update in examples:
                bundle = path.stem.removeprefix("scene_update_")
                source = FIXTURES / f"resource_scene_{bundle}_{key}.json"
                sources.append(source)
                meta = json.loads((root / source).read_text(encoding="utf-8"))["meta"]
                if (meta["program"], meta["resource"], meta["count"]) != (update["program"], key, update["resources"][key]):
                    raise ValueError(f"{source}: resource differs from {path.name}")
                strides.add(meta["stride"])
            if len(strides) != 1:
                raise ValueError(f"{manifest}: inconsistent strides for {key}")
            rows.append((f"{piece}@{version}", key, str(strides.pop())))
    if not rows:
        raise ValueError(f"{FIXTURES}: no scene resources")
    return Table(("Piece", "Resource", "Bytes of One Element"), rows, sources, code={"Piece", "Resource"})


def _mesh(root: Path) -> Table:
    binary = FIXTURES / "scene_update_mesh.bin"
    expected = binary.with_suffix(".json")
    raw = (root / binary).read_bytes()
    frame = json.loads((root / expected).read_text(encoding="utf-8"))
    layout = wire_frames.read("header", root)
    types = wire_frames.read("dtypes", root)
    dtypes = {int(key): (name, int(size)) for key, name, size, _ in types.rows}
    rows = []
    end = 0
    for offset, size, _, key in layout.rows:
        end = int(offset) + int(size)
        data = raw[int(offset):end]
        number = int.from_bytes(data, "little")
        if number != frame["header"][key]:
            raise ValueError(f"{binary}: {key} differs from {expected}")
        value = str(number)
        if key == "magic":
            value = data.decode("ascii")
        if key == "type":
            value = f"0x{number:04x}, {frame['type_name']}"
        rows.append((offset, data.hex(" "), key, value))

    sections = frame["sections"]
    if not sections or len(raw) != frame["header"]["frame_len"]:
        raise ValueError(f"{binary}: missing mesh sections or incorrect frame length")
    start = frame["meta_offset"]
    sizes = [section["length"] for section in sections]
    if (len(sections) != frame["header"]["section_count"] or sizes != frame["section_lengths"]
            or raw[end:start] != struct.pack(f"<{len(sizes)}I", *sizes)):
        raise ValueError(f"{binary}: section lengths differ from {expected}")
    lengths = ", ".join(f"{s['length']} {s['name']}" for s in sections)
    rows.append((str(end), raw[end:start].hex(" "), "section_len", lengths))
    stop = start + frame["header"]["meta_len"]
    if json.loads(raw[start:stop]) != frame["meta"]:
        raise ValueError(f"{binary}: metadata differs from {expected}")
    padding = sections[0]["offset"] - stop
    rows.append((str(start), f"{raw[start]:02x} … {raw[stop - 1]:02x}", "metadata",
                 f"{stop - start} bytes to offset {stop}, then {padding} bytes of padding"))
    for section, descriptor in zip(sections, frame["meta"]["sections"], strict=True):
        offset = section["offset"]
        dtype, size = dtypes[section["dtype"]]
        shape = tuple(section["shape"])
        if (any(section[key] != value for key, value in descriptor.items())
                or math.prod(shape) * size != section["length"]):
            raise ValueError(f"{expected}: inconsistent section {section['name']}")
        # The mesh fixture stores raw little-endian floats and signed indices.
        code = {"f32": "f", "i32": "i"}[dtype]
        if raw[offset:offset + section["length"]] != struct.pack(f"<{math.prod(shape)}{code}", *section["values"]):
            raise ValueError(f"{binary}: {section['name']} differs from {expected}")
        values = [str(x) for x in section["values"]]
        if len(shape) == 2:
            values = ["(" + ", ".join(values[i:i + shape[1]]) + ")" for i in range(0, len(values), shape[1])]
        rows.append((str(offset), raw[offset:offset + size].hex(" ") + " …",
                     f"{section['name']} {dtype} {shape}", ", ".join(values)))
    return Table(("Offset", "Bytes", "Field", "Value"), rows,
                 [binary, expected, *types.sources], code={"Bytes", "Field"})


def _table(name: str, root: Path) -> Table:
    if name.startswith(("fields ", "typed ")):
        return _message_fields(root, name)
    if name == "live-wire-colormaps":
        return _colormaps(root)
    if name == "dtypes":
        return _dtypes(root)
    if name == "mesh":
        return _mesh(root)
    if name == "piece-resources":
        return _resources(root)
    source = [wire_frames.HEADER]
    if name == "messages":
        rows = [(f"0x{_number(key, value):04x}", key.removeprefix("MSG_").lower())
                for key, value in _macros(root).items() if key.startswith("MSG_")]
        if not rows or len({row[0] for row in rows}) != len(rows):
            raise ValueError(f"{wire_frames.HEADER}: missing or duplicate extension message IDs")
        return Table(("Id", "Name"), rows, source, code={"Id", "Name"})
    if name == "recordings":
        group = _group(_macros(root), "MSG_RECORDINGS", "MSG_TIME_STATE")
        return _column("Message", (key.removeprefix("MSG_") for key in group), source, code=False)
    if name == "roles":
        roles = (json.loads(value) for key, value in _macros(root).items() if key.startswith("ROLE_"))
        return _column("Role", roles, source)
    if name == "base-errors" or name == "errors":
        macros = _macros(root)
        names = list(macros)
        split = names.index("MINOR_3_2")
        group = names[:split] if name == "base-errors" else names[split:]
        return _column("Code", (json.loads(macros[key]) for key in group if key.startswith("ERR_")), source)
    if name == "timeline-capabilities":
        group = _group(_macros(root), "CAP_TIMELINES", "CAP_RECORDINGS")
        return _column("Capability", map(json.loads, group.values()), source)
    if name == "program-capabilities":
        group = _group(_macros(root), "CAP_PROGRAMS", "CAP_INTERVENTIONS")
        return _column("Capability", map(json.loads, group.values()), source)

    if name.endswith("-limits") or name == "limits":
        return _limit_group(name, _macros(root))
    if name == "piece-form":
        return _piece_form(root)
    if name == "scene-parts":
        text = (root / MESSAGES).read_text(encoding="utf-8")
        return _parts(re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S))
    raise ValueError(f"unknown wire protocol table {name!r}")


def _limit_group(name: str, macros: dict[str, str]) -> Table:
    if name == "base-resource-limits":
        return _limits(_group(macros, "MAX_FRAME_BYTES", "ORDER_WAIT_MS")
                       | {key: value for key, value in macros.items() if key.startswith("INTERPRET_")})
    if name == "limits":
        return _limits(_group(macros, "PATH_MAX", "MAX_TIMELINES")
                       | _group(macros, "SCENE_DEFAULT_MAX_ITEMS", "SCENE_LIMIT_MAX_EXTENT")
                       | _group(macros, "STAMP_TEXT_MAX", "RECORDING_LINGER_MS"))
    if name == "program-limits":
        return _limits(_group(macros, "MAX_PROGRAMS", "PROGRAM_WORKGROUPS_MAX")
                       | {"TENSOR_NAME_MAX": macros["TENSOR_NAME_MAX"]})
    if name == "resource-limits":
        return _limits({k: v for k, v in macros.items() if k.startswith(("RESOURCE_", "PIECE_"))
                        or k == "MAX_RESOURCES"})
    if name == "control-limits":
        return _limits({k: v for k, v in macros.items() if k.startswith("INTERPRET_") or k == "PARAM_TEXT_MAX"})
    if name == "audio-limits":
        return _limits({k: v for k, v in macros.items() if k.startswith("AUDIO_")})
    raise ValueError(f"unknown wire protocol table {name!r}")


def read(name: str, root: Path) -> Table:
    """Read a table from the current checkout and report incomplete declarations."""
    try:
        return _table(name, root)
    except (KeyError, FileNotFoundError, struct.error) as error:
        raise ValueError(f"invalid wire protocol source for {name!r}: {error}") from error
