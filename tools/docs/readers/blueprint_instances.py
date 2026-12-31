"""Read example blueprints and replay catalogs without a running model.

Each call reads its own files and reports incomplete declarations as ValueError.
"""

import ast
import json
import re
import tomllib
from pathlib import Path

from tools.boundaries.native_source import strip_comments
from tools.docs.generate_piece_reference import SCHEMA_REL
from tools.docs.readers import Table, wire_frames


def _replay(root: Path, demo: Path) -> Table:
    source = demo / "recording/recording.calrec"
    layout = wire_frames.read("header", root)
    declarations = strip_comments((root / wire_frames.HEADER).read_text(encoding="utf-8"))
    magic = re.search(r"^#define\s+CALIPER_NET_MAGIC\s+(\w+)", declarations, re.M)
    module = ast.parse((root / wire_frames.PYTHON).read_text(encoding="utf-8"), filename=wire_frames.PYTHON)
    ids = wire_frames.checked_ids(declarations, module, "MSG", "MsgType")
    # The catalog payload uses the lowercase name of its message kind.
    catalog_key = "views"
    catalog_id = ids.get(catalog_key.upper())
    if not magic or catalog_id is None:
        raise ValueError(f"{wire_frames.HEADER}: missing frame magic or view catalog message ID")
    frame_magic = int(magic[1].rstrip("uU"), 0)
    fields = {name: slice(int(offset), int(offset) + int(size))
              for offset, size, _, name in layout.rows}
    width = max(field.stop for field in fields.values())
    rows = []
    # A recording concatenates Caliper Net frames. Only a catalog declares views.
    # Each new catalog replaces the previous one, as in Caliper JS parseRecording.
    with (root / source).open("rb") as stream:
        size = (root / source).stat().st_size
        while raw := stream.read(width):
            header = {key: int.from_bytes(raw[field], "little") for key, field in fields.items()}
            end = stream.tell() - width + header["frame_len"]
            if (len(raw) != width or header["magic"] != frame_magic
                    or end < stream.tell() + header["meta_len"] or end > size):
                raise ValueError(f"{source}: invalid recording frame")
            if header["type"] == catalog_id:
                if header["section_count"]:
                    raise ValueError(f"{source}: unexpected sections in the catalog")
                try:
                    catalog = json.loads(stream.read(header["meta_len"]))
                    rows = [(view["name"],) for view in catalog[catalog_key]]
                except (KeyError, TypeError, ValueError) as error:
                    raise ValueError(f"{source}: invalid view catalog: {error}") from error
            stream.seek(end)
    if not rows:
        raise ValueError(f"{source}: missing view catalog")
    return Table(("View",), rows, (source, *layout.sources, wire_frames.PYTHON), code={"View"})


def _pin(piece: dict) -> str:
    return f"{piece['name']}@{piece['version']}"


def _panel_kind_key(root: Path) -> str:
    # Each panel variant declares its kind as a required constant in the schema.
    definitions = json.loads((root / SCHEMA_REL).read_text(encoding="utf-8"))["$defs"]
    keys = set()
    for variant in definitions["panel"]["oneOf"]:
        panel = definitions[variant["$ref"].removeprefix("#/$defs/")]
        keys.update(key for key in panel["required"] if "const" in panel["properties"][key])
    # The panel table uses the same kind column for every variant.
    if len(keys) != 1:
        raise ValueError(f"{SCHEMA_REL}: expected a common panel kind field")
    return keys.pop()


def _panels(blueprint: dict, kind_key: str, controls: bool):
    # Program order can differ from panel order. The panel ID identifies the pin.
    pins = {}
    for program in blueprint["program"]:
        if "panel" in program:
            panel = program["panel"]
            # A panel row has space for one program pin. A second match would hide the first.
            if panel in pins:
                raise ValueError(f"ambiguous program for panel {panel!r}")
            pins[panel] = _pin(program["piece"])
    for panel in blueprint["panel"]:
        name = panel["id"]
        yield name, f"{pins[name]} ({panel[kind_key]})"
    if controls:
        for control in blueprint.get("control", []):
            yield control["id"], f"{control['kind']} ({control['bind']})"


def read(name: str, root: Path) -> Table:
    """Select a replay or a projection of the named instruments of a demo."""
    parts = name.split()
    # Each selector denotes one component of an example path.
    if len(parts) < 2 or not all(re.fullmatch(r"[\w-]+", part) for part in parts):
        raise ValueError(f"unknown example table {name!r}")
    example, operation, *instruments = parts
    demo = Path("examples") / example
    sources = []
    match operation:
        # The replay catalog belongs to the demo as a whole.
        case "replay" if not instruments:
            return _replay(root, demo)
        case "programs" if instruments:
            columns = ("Instrument", "Programs and Pieces")
            code = {"Programs and Pieces"}
        case "panels" | "panels-and-controls" if instruments:
            kind_key = _panel_kind_key(root)
            sources.append(SCHEMA_REL)
            label = "Panel" if operation == "panels" else "Panel or Control"
            columns = (label, "Implementation")
            code = set(columns)
        case _:
            raise ValueError(f"unknown example table {name!r}")

    rows = []
    for instrument in instruments:
        source = demo / "instruments" / instrument / f"{instrument}.blueprint.toml"
        sources.append(source)
        try:
            with (root / source).open("rb") as stream:
                blueprint = tomllib.load(stream)
            if operation == "programs":
                programs = ", ".join(_pin(p["piece"]) if "piece" in p else p["id"]
                                     for p in blueprint["program"])
                rows.append((blueprint["instrument"]["title"], programs))
            else:
                rows.extend(_panels(blueprint, kind_key, operation == "panels-and-controls"))
        except (KeyError, TypeError, ValueError) as error:
            raise ValueError(f"{source}: invalid {operation} declaration: {error}") from error
    return Table(columns, rows, sources, code=code)
