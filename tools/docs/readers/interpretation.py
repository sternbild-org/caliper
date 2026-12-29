"""Read score expansions without importing Caliper Py.

Each call owns its parsed data and raises ValueError for inconsistent declarations.
"""

import json
import tomllib
from pathlib import Path

from tools.docs.readers import Table
from tools.registry.registry_commands import SOURCE_REL


def expansion_rows(expansions: dict) -> list[tuple[str, str, str]]:
    rows = []
    for name, schema in expansions.items():
        fields = schema["properties"].keys()
        # A scores request must supply exactly the keys of its expansion.
        if set(schema["required"]) != fields:
            raise ValueError(f"run.eval {name} declares {list(fields)} and requires {schema['required']}")
        rows.append((name, ", ".join(fields), schema["description"]))
    return rows


def read(name: str, root: Path) -> Table:
    if name == "scores reply":
        # The run.eval argument schema declares the available score expansions and their keys.
        commands = tomllib.loads((root / SOURCE_REL).read_text(encoding="utf-8"))["commands"]
        for command in commands:
            if command["name"] == "run.eval":
                expansions = json.loads(command["args"])["properties"]["expand"]["properties"]
                return Table(("Expansion", "Keys", "Batch Rows"), expansion_rows(expansions),
                             [SOURCE_REL], code={"Expansion", "Keys"})
        raise ValueError(f"{SOURCE_REL}: missing run.eval")
    raise ValueError(f"unknown interpretation table {name!r}")
