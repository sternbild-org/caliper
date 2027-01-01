"""Read the module declarations of Caliper JS elements."""

import re
from pathlib import Path

from tools.boundaries.native_source import strip_comments
from tools.docs.readers import Table
from tools.registry.registry_markdown import md_code

# These declarations precede executable code. A getter, local variable or template cannot supply a value.
IMPORTS = r"(?:\s*import\s+(?:type\s+)?\{[\w,\s]+\}\s*from\s*'[^'\n]+';)*"
ATTRIBUTES = r"\s*const OBSERVED_ATTRIBUTES\s*=\s*\[(?P<names>[^\]]+)\]\s*as const;"


def attributes(root: Path, module: str) -> Table:
    if not re.fullmatch(r"[\w-]+", module):
        raise ValueError(f"unknown element module {module!r}")
    source = f"sdk/js/{module}.ts"
    code = strip_comments((root / source).read_text(encoding="utf-8"))
    match = re.match(IMPORTS + ATTRIBUTES, code)
    if not match or not re.fullmatch(r"\s*'[\w-]+'(?:\s*,\s*'[\w-]+')*\s*,?\s*", match["names"]):
        raise ValueError(f"{source}: expected a literal OBSERVED_ATTRIBUTES list")
    rows = [(name,) for name in re.findall(r"'([\w-]+)'", match["names"])]
    return Table(("Attribute",), rows, [source], code={"Attribute"})


def string_enum(path: Path, name: str) -> dict[str, str]:
    code = strip_comments(path.read_text(encoding="utf-8"))
    prefix = IMPORTS + f"(?:{ATTRIBUTES})?"
    match = re.match(prefix + rf"\s*const enum {name}\s*\{{(?P<members>[^{{}}]+)\}}", code)
    if not match:
        raise ValueError(f"{path.name}: expected a module declaration for {name}")
    members = {}
    for field in match["members"].strip().removesuffix(",").split(","):
        item = re.fullmatch(r"\s*(\w+)\s*=\s*'([\w-]+)'\s*", field)
        if not item or item[1] in members:
            raise ValueError(f"{path.name}: invalid {name} member {field.strip()!r}")
        members[item[1]] = item[2]
    return members


def read(name: str, root: Path) -> Table:
    if name.startswith("attributes "):
        return attributes(root, name.removeprefix("attributes "))
    if name == "renderer":
        source = "sdk/js/element.ts"
        modes = string_enum(root / source, "RendererMode")
        if "Default" not in modes:
            raise ValueError(f"{source}: RendererMode has no default")
        rows = [(md_code(mode) + (" (default)" if key == "Default" else ""),) for key, mode in modes.items()]
        return Table(("Mode",), rows, [source])
    raise ValueError(f"unknown browser table {name!r}")
