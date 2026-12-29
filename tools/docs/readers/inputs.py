"""Read manifest ranges from the same expanded input schema as the host."""

from pathlib import Path

from tools.docs.readers import Table
from tools.registry import registry, registry_inputs


def read(name: str, root: Path) -> Table:
    if name != "manifest":
        raise ValueError(f"unknown input table {name!r}")
    data = registry.load_registry(root, "inputs")
    _, schema = registry_inputs.build(data)["instrument_manifest"]
    rows = []
    for section, table in schema["properties"].items():
        for key, field in table["properties"].items():
            # A version has one row only while all its components have the same range.
            parts = field["properties"].values() if "properties" in field else [field]
            ranges = {(part["minimum"], part["maximum"]) for part in parts}
            if len(ranges) != 1:
                raise ValueError(f"{section}.{key} needs a separate row for each component")
            low, high = ranges.pop()
            rows.append((f"[{section}].{key}", str(low), str(high)))
    return Table(("Field", "Minimum", "Maximum"), rows,
                 [registry_inputs.SOURCE, "registry/limits.toml", "registry/versions.toml"], code={"Field"})
