"""Read score expansions without importing Caliper Py.

Each call owns its parsed data and raises ValueError for inconsistent declarations.
"""

from pathlib import Path

from tools.docs.readers import Table
from tools.registry import registry, registry_commands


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
        commands = registry_commands.build(registry.load_registry(root, "commands"))
        for command in commands:
            if command.name == "run.eval":
                expansions = command.args["properties"]["expand"]["properties"]
                sources = (registry_commands.SOURCE_REL, "registry/events.toml", "registry/versions.toml",
                           "registry/codes.toml")
                return Table(("Expansion", "Keys", "Batch Rows"), expansion_rows(expansions),
                             sources, code={"Expansion", "Keys"})
        raise ValueError(f"{registry_commands.SOURCE_REL}: missing run.eval")
    raise ValueError(f"unknown interpretation table {name!r}")
