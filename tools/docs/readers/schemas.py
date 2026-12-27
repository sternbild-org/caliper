"""Read schema declarations for the reference tables.

Each call reads its own source files and returns plain cells in declaration
order. Missing or unsupported declarations fail the documentation check.
"""

import json
from pathlib import Path

from tools.docs.readers import Table

PRESETS = "sdk/python/caliper/agent/presets.json"
SCOPES = "src/core/commands/inline_chat_scopes.json"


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


def read(name: str, root: Path) -> Table:
    if name == "scopes":
        targets = json.loads((root / SCOPES).read_text(encoding="utf-8"))["targets"]
        rows = [(key, ", ".join(value["reads"]), ", ".join(value["edits"]))
                for key, value in targets.items()]
        columns = ("Target", "Reads", "Edits")
        return Table(columns, rows, [SCOPES], columns)
    if name in ("presets", "providers", "addresses") or name.startswith(("models ", "context ")):
        return preset_table(name, json.loads((root / PRESETS).read_text(encoding="utf-8"))["presets"])
    raise ValueError(f"unknown schema table {name!r}")
