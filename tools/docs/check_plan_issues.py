"""Check the links from the plan to issues without a board or network request."""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from markdown import Markdown
from markdown.extensions.tables import TableProcessor

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.docs import check_doc_references as md
from tools.docs.bound_tables import table_starts

PLAN = Path("docs/roadmap/plan.md")
ISSUE = re.compile(r"https://github\.com/sternbild-org/caliper/issues/[1-9][0-9]*/?")


def check(text: str) -> list[str]:
    """Each entry and numbered item identifies one issue, even after closure."""
    problems = []
    lines = dict(md.outside_fences(text))
    parser = TableProcessor(Markdown().parser, {})

    for number, line in lines.items():
        if re.match(r"^\s*[0-9]+\.\s+", line):
            links = md.LINK_RE.finditer(md.strip_inline_code(line))
            if sum(bool(ISSUE.fullmatch(link[1])) for link in links) != 1:
                problems.append(f"{PLAN}:{number}: a numbered item needs one issue link")

    for start in sorted(table_starts(lines, parser)):
        # Restore this table's borders before the site parser splits its cells.
        parser.test(None, lines[start] + "\n" + lines[start + 1])
        columns = [md.heading_text(cell).casefold() for cell in parser._split_row(lines[start].strip())]
        if "status" in columns:
            problems.append(f"{PLAN}:{start}: remove the Status column")
        if "entry" not in columns and "issue" not in columns:
            continue
        if columns.count("issue") != 1:
            problems.append(f"{PLAN}:{start}: the table needs one Issue column")
            continue
        issue = columns.index("issue")
        number = start + 2
        while line := lines.get(number, "").strip():
            # Inspect the source cells before Markdown pads or discards any of them.
            row = parser._split_row(line)
            if len(row) != len(columns):
                problems.append(f"{PLAN}:{number}: the cells must match the table columns")
            else:
                link = md.LINK_RE.fullmatch(row[issue].strip())
                if not link or not ISSUE.fullmatch(link[1]):
                    problems.append(f"{PLAN}:{number}: the Issue cell needs one issue link")
            number += 1
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    problems = check((parser.parse_args().root / PLAN).read_text(encoding="utf-8"))
    for problem in problems:
        print(problem)
    return int(bool(problems))


if __name__ == "__main__":
    raise SystemExit(main())
