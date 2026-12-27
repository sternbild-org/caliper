"""Read active codes and their summaries. The registry has no message templates.

One Command Path item 13, Errors to the Caller, supplies the templates.
"""

import tomllib
from pathlib import Path

from tools.docs.readers import Table
from tools.registry.registry_codes import validate_codes

CODES = "registry/codes.toml"


def read(name: str, root: Path) -> Table:
    """Select the examples named in the marker, in declaration order."""
    with (root / CODES).open("rb") as source:
        data = tomllib.load(source)
    validate_codes(data)
    selected = set(name.split())
    rows = [
        (code, entry["summary"])
        for code, entry in data["entries"].items()
        if code in selected and entry["status"] == "active"
    ]
    missing = selected.difference(code for code, _ in rows)
    if not selected or missing:
        raise ValueError(f"{CODES}: expected active refusal codes, got {sorted(missing)!r}")
    return Table(("Code", "Registry Summary"), rows, [CODES], code={"Code"})
