"""Read literal string enums from the declarations of Caliper JS elements."""

import re
from pathlib import Path

from tools.boundaries.native_source import strip_comments
from tools.docs.readers import Table
from tools.registry.registry_markdown import md_code


def string_enum(path: Path, name: str) -> dict[str, str]:
    # Only named imports precede the declaration. Never search inside a function or a template.
    imports = r"(?:\s*import\s+(?:type\s+)?\{[\w,\s]+\}\s*from\s*'[^'\n]+';)*"
    code = strip_comments(path.read_text(encoding="utf-8"))
    match = re.match(imports + rf"\s*const enum {name}\s*\{{([^{{}}]+)\}}", code)
    if not match:
        raise ValueError(f"{path.name}: expected a module declaration for {name}")
    members = {}
    for field in match[1].strip().removesuffix(",").split(","):
        item = re.fullmatch(r"\s*(\w+)\s*=\s*'([\w-]+)'\s*", field)
        if not item or item[1] in members:
            raise ValueError(f"{path.name}: invalid {name} member {field.strip()!r}")
        members[item[1]] = item[2]
    return members


def read(name: str, root: Path) -> Table:
    if name == "renderer":
        source = "sdk/js/element.ts"
        modes = string_enum(root / source, "RendererMode")
        if "Default" not in modes:
            raise ValueError(f"{source}: RendererMode has no default")
        rows = [(md_code(mode) + (" (default)" if key == "Default" else ""),) for key, mode in modes.items()]
        return Table(("Mode",), rows, [source])
    raise ValueError(f"unknown browser table {name!r}")
