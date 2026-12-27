"""Read Caliper CLI help literals at each call. Reject computed help with ValueError."""

import json
import re
from pathlib import Path

from tools.boundaries.native_source import STRING_LITERAL, strip_comments
from tools.docs.readers import Table

HEADER = "src/cli/cli.h"


def synopsis(header: str) -> list[str]:
    declaration = re.search(
        r"\busage_text\s*\(\s*\)\s*\{\s*return\s+(.*?)\s*;\s*\}", strip_comments(header), re.S
    )
    if not declaration:
        raise ValueError(f"{HEADER}: missing usage_text() declaration")
    # The reference describes the build with the builder. Keep its session line.
    expression = re.sub(
        r"^#ifdef CALIPER_WITH_BUILDER\s*\n([^#]*)^#endif\b", r"\1", declaration[1], flags=re.M
    )
    if STRING_LITERAL.sub("", expression).strip():
        raise ValueError(f"{HEADER}: expected only string literals in usage_text()")
    help_text = "".join(json.loads(part[0]) for part in STRING_LITERAL.finditer(expression))
    # Wrapped options continue an invocation. The note about stdin is separate.
    text = re.sub(r"\n[ \t]+(?=\[)", " ", help_text.removeprefix("usage: "))
    lines = [line.strip() for line in text.splitlines() if line.lstrip().startswith("caliper ")]
    if not lines:
        raise ValueError(f"{HEADER}: no invocations in usage_text()")
    return lines


def read(name: str, root: Path) -> Table:
    lines = synopsis((root / HEADER).read_text(encoding="utf-8"))
    if name == "usage":
        return Table(("Usage",), [(line,) for line in lines], [HEADER], code={"Usage"})

    kind, _, target = name.partition(" ")
    if kind != "options" or not target:
        raise ValueError(f"unknown Caliper CLI table {name!r}")
    if target.startswith("--"):
        # An option group includes the optional arguments inside its own brackets.
        group = re.search(r"\[(" + re.escape(target) + r"(?:\s+\[[^][]+\])*)\]", lines[0])
        syntax = group[1] if group else ""
    else:
        syntax = "\n".join(line for line in lines if line.startswith(f"caliper {target} "))

    # An ellipsis after a placeholder marks repeated operands, not an option value.
    labels = re.findall(r"--[\w-]+(?: <[^\s\]]+>(?!\.\.\.))?", syntax)
    if not labels:
        raise ValueError(f"{HEADER}: no options for {target!r} in usage_text()")
    return Table(("Option",), [(label,) for label in dict.fromkeys(labels)], [HEADER], code={"Option"})
