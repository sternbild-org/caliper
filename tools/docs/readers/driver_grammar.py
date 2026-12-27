"""Read the blueprint steps from the live driver's help table."""

import re
from pathlib import Path
from textwrap import dedent

from tools.docs.readers import Table

HEADER = "src/runtime/live/live_ui_driver.h"


def read(name: str, root: Path) -> Table:
    if name != "blueprint":
        raise ValueError(f"unknown driver grammar {name!r}")

    header = (root / HEADER).read_text(encoding="utf-8")
    # The hook reference introduces the indented table after the general steps.
    block = re.search(r"^// .*\bset_blueprint_hooks\(\).*\n(?:// \S.*\n)*((?://  +.+\n?)+)", header, re.M)
    if not block:
        raise ValueError(f"{HEADER}: missing blueprint step table")

    # A gap separates the columns. Long forms put all their help on indented lines.
    body = dedent("\n".join(line.removeprefix("//") for line in block[1].splitlines()))
    rows = []
    for entry in re.sub(r"\n +", "  ", body).splitlines():
        step, _, meaning = entry.partition("  ")
        if not step or not meaning.strip():
            raise ValueError(f"{HEADER}: incomplete blueprint step {entry!r}")
        rows.append((step, " ".join(meaning.split())))
    # Code spans on the site display the backslashes that escape pipes between options.
    return Table(("Step", "Meaning"), rows, [HEADER])
