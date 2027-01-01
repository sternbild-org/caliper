"""Read the TOML fields of example and fixture instruments in declaration order."""

import re
import tomllib
from pathlib import Path

from tools.boundaries import git_base
from tools.boundaries.native_source import strip_comments
from tools.docs.readers import Table

HEADER = "src/runtime/instrument_host/instrument_manifest.h"


def field_type(value, field: str) -> str:
    if isinstance(value, str):
        return "string"
    if type(value) is int:
        return "integer"
    # An empty TOML array does not declare the type of its elements.
    if value == []:
        return "array"
    if isinstance(value, list) and all(isinstance(item, str) for item in value):
        return "array of strings"
    raise ValueError(f"{field}: unsupported manifest value {value!r}")


def read(name: str, root: Path) -> Table:
    if name == "mnist exemplars":
        folder = root / "examples/mnist/instruments"
        paths = sorted(folder.glob("*/*.caliper.toml"))
        if not paths:
            raise ValueError(f"{folder}: missing MNIST instrument manifests")
        rows = [(tomllib.loads(path.read_text(encoding="utf-8"))["instrument"]["name"],) for path in paths]
        return Table(("Exemplar",), rows, [path.relative_to(root) for path in paths])

    # A manifest can omit its kind. Use the default in InstrumentManifest.
    header = (root / HEADER).read_text(encoding="utf-8")
    default = re.search(r"\bInstrumentKind\s+kind\s*=\s*InstrumentKind::(\w+)\s*;", strip_comments(header))
    if not default:
        raise ValueError(f"{HEADER}: missing default instrument kind")

    def is_manifest(path):
        return path.startswith(("examples/", "tests/support/fixtures/")) and path.endswith(".caliper.toml")

    sources = [HEADER]
    fields = {}
    for path, text in git_base.tree_texts(root, is_manifest):
        try:
            manifest = tomllib.loads(text)
        except tomllib.TOMLDecodeError as error:
            raise ValueError(f"{path}: {error}") from error
        instrument = manifest.get("instrument")
        if not isinstance(instrument, dict):
            raise ValueError(f"{path}: expected an [instrument] table")
        if instrument.get("kind", default[1].lower()) != name:
            continue
        sources.append(path)
        for section, entries in manifest.items():
            if not isinstance(entries, dict):
                raise ValueError(f"{path}: expected a table for {section}")
            for key, value in entries.items():
                field = f"{path}: {section}.{key}"
                value_type = field_type(value, field)
                previous = fields.setdefault((section, key), value_type)
                if previous == "array" and value_type == "array of strings":
                    fields[section, key] = value_type
                elif previous == "array of strings" and value_type == "array":
                    continue
                elif previous != value_type:
                    raise ValueError(f"{field}: expected {previous}, found {value_type}")

    if not fields:
        raise ValueError(f"no manifests for instrument kind {name!r}")
    rows = [(f"[{section}]", key, value_type) for (section, key), value_type in fields.items()]
    return Table(("Section", "Key", "Type"), rows, sources, code={"Section", "Key"})
