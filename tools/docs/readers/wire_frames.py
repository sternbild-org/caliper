"""Read the Caliper Net frame declarations and golden fixtures.

The C and Python type tables must agree until One Command Path item 14,
Checked Input, gives them a shared declaration.
"""

import ast
import json
import re
from pathlib import Path

from tools.docs.readers import Table

HEADER = "sdk/c/include/caliper/live_net.h"
PYTHON = "sdk/python/caliper/_wire_frame.py"
FIXTURES = Path("tests/support/fixtures/wire_v3")


def header_fields(header: str) -> Table:
    fields = re.search(r"typedef\s+struct\s+CaliperNetFrameHeader\s*\{([^}]*)\}", header)
    size = re.search(r"^#define\s+CALIPER_NET_HEADER_BYTES\s+(\d+)u?\s*$", header, re.M)
    if not fields or not size:
        raise ValueError(f"{HEADER}: missing frame header or byte count")
    offset = 0
    rows = []
    for declaration in fields[1].strip().removesuffix(";").split(";"):
        field = re.fullmatch(r"uint(\d+)_t\s+(\w+)", declaration.strip())
        if not field:
            raise ValueError(f"{HEADER}: unknown frame field {declaration.strip()!r}")
        bits, name = field.groups()
        # The wire format uses eight-bit bytes and has no padding in the header.
        width = int(bits) // 8
        rows.append((str(offset), str(width), f"u{bits}", name))
        offset += width
    if offset != int(size[1]):
        raise ValueError(f"{HEADER}: frame fields use {offset} bytes, CALIPER_NET_HEADER_BYTES is {size[1]}")
    return Table(("Offset", "Size", "Type", "Field"), rows, [HEADER], code={"Field"})


def checked_ids(header: str, tree: ast.Module, prefix: str, enum: str) -> dict[str, int]:
    # A comma or the closing brace ends a base ID. Extensions use macros.
    symbol = rf"CALIPER_NET_{prefix}_(\w+)"
    base = re.findall(r"[{,]\s*" + symbol + r"\s*=\s*(\w+)\s*(?=[,}])", header)
    extensions = re.findall(rf"^#define\s+{symbol}\s+(\w+)\s*$", header, re.M)
    ids = {name: int(value.rstrip("uU"), 0) for name, value in base + extensions}

    # Read the literal Python declarations without importing the sender or NumPy.
    declarations = {node.name: node for node in tree.body if isinstance(node, ast.ClassDef)}
    if enum not in declarations:
        raise ValueError(f"{PYTHON}: missing {enum}")
    members = {
        target.id: ast.literal_eval(node.value)
        for node in declarations[enum].body if isinstance(node, ast.Assign)
        for target in node.targets if isinstance(target, ast.Name)
    }
    if not ids:
        raise ValueError(f"{HEADER}: missing {enum} IDs")
    for name in sorted(ids.keys() | members.keys()):
        if name not in ids or ids[name] != members.get(name):
            raise ValueError(f"{enum}.{name} differs: {HEADER} {ids.get(name)}, {PYTHON} {members.get(name)}")
    return ids


def section_types(header: str, module: str) -> Table:
    tree = ast.parse(module, filename=PYTHON)
    ids = checked_ids(header, tree, "DTYPE", "DType")

    def values(name):
        for node in tree.body:
            if isinstance(node, ast.Assign) and isinstance(node.value, ast.Dict) and any(
                isinstance(target, ast.Name) and target.id == name for target in node.targets
            ):
                entries = {key.attr: ast.literal_eval(value)
                           for key, value in zip(node.value.keys, node.value.values)
                           if isinstance(key, ast.Attribute) and isinstance(key.value, ast.Name)
                           and key.value.id == "DType"}
                if entries.keys() == ids.keys() and len(entries) == len(node.value.keys):
                    return entries
        raise ValueError(f"{PYTHON}: expected one {name} entry per DType")

    sizes = values("DTYPE_SIZE")
    views = values("_NP_DTYPE")
    rows = [(str(value), name.lower(), str(sizes[name]), views[name]) for name, value in ids.items()]
    return Table(("Id", "Name", "Item Size", "NumPy"), rows, [HEADER, PYTHON], code={"Name", "NumPy"})


def series_example(header: str, root: Path) -> Table:
    binary = FIXTURES / "series.bin"
    expected = binary.with_suffix(".json")
    frame = (root / binary).read_bytes()
    example = json.loads((root / expected).read_text(encoding="utf-8"))
    fields = example["header"]
    rows = []
    end = 0
    for offset, size, _, name in header_fields(header).rows:
        end = int(offset) + int(size)
        data = frame[int(offset):end]
        if int.from_bytes(data, "little") != fields[name]:
            raise ValueError(f"{binary}: {name} differs from {expected}")
        value = str(fields[name])
        if name == "magic":
            value = data.decode("ascii")
        elif name == "type":
            value = f"0x{data[::-1].hex()}, {example['type_name']}"
        rows.append((offset, data.hex(" "), name, value))

    # The fixture gives both ends of the length table and of each flat array.
    # Each element in one of these spans has the same byte width.
    def array(offset, length, name, values):
        if not values or length % len(values):
            raise ValueError(f"{expected}: cannot divide {name} into equal elements")
        width = length // len(values)
        for index, value in enumerate(values):
            start = offset + index * width
            data = frame[start:start + width]
            rows.append((str(start), data.hex(" "), f"{name}[{index}]", str(value)))

    start = example["meta_offset"]
    array(end, start - end, "section_len", example["section_lengths"])
    end = start + fields["meta_len"]
    metadata = frame[start:end]
    edges = f"{metadata[:2].hex(' ')} … {metadata[-2:].hex(' ')}"
    rows.append((str(start), edges, "metadata", f"{len(metadata)} bytes, next offset {end}"))
    for section in example["sections"]:
        start = section["offset"]
        if start > end:
            rows.append((str(end), frame[end:start].hex(" "), "padding", f"up to offset {start}"))
        array(start, section["length"], section["name"], section["values"])
        end = start + section["length"]
    if end != fields["frame_len"] or end != len(frame):
        raise ValueError(f"{binary}: frame length differs from {expected}")
    return Table(("Offset", "Bytes", "Field", "Value"), rows, [HEADER, binary, expected], code={"Bytes", "Field"})


def read(name: str, root: Path) -> Table:
    header = re.sub(r"/\*.*?\*/|//[^\n]*", "", (root / HEADER).read_text(encoding="utf-8"), flags=re.S)
    if name == "header":
        return header_fields(header)
    if name == "dtypes":
        return section_types(header, (root / PYTHON).read_text(encoding="utf-8"))
    if name == "series":
        return series_example(header, root)
    raise ValueError(f"unknown frame table {name!r}")
