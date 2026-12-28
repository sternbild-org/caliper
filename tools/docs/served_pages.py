"""Expand the two Snippets forms that Bound Examples permits for Caliper MCP."""

import argparse
import re
import textwrap
from pathlib import Path

DIRECTIVE = re.compile(r"[ \t]*-+8<-+")
NAME = r"[a-zA-Z][a-zA-Z0-9_-]*"
INCLUDE = re.compile(rf"""([ \t]*)-+8<-+[ \t]+(["'])([^:"']+)(?::({NAME}))?\2\r?""")
MARKER = re.compile(rf"-+8<-+\s+\[\s*(start|end)\s*:\s*({NAME})\s*\]")


def example(root, path, section):
    """Remove section markers in whole files and dedent only named sections."""
    source = (root / path).resolve()
    source.relative_to(root)
    text = source.read_text(encoding="utf-8")
    if not text and not section:
        return []
    selected = section is None
    lines = []
    for line in text.split("\n"):
        marker = MARKER.search(line)
        if marker:
            if marker[2] == section:
                if marker[1] == "end":
                    break
                selected = True
        elif selected:
            lines.append(line)
    if not selected:
        raise ValueError(f"missing section {section!r} in {path}")
    if section:
        return textwrap.dedent("\n".join(lines)).split("\n")
    return lines


def expand(root, page):
    # Split only at LF to preserve line endings and the final newline outside includes.
    lines = page.read_bytes().decode("utf-8").split("\n")
    result = []
    for number, line in enumerate(lines, 1):
        if not DIRECTIVE.match(line):
            result.append(line)
            continue
        location = f"{page.relative_to(root).as_posix()}:{number}"
        match = INCLUDE.fullmatch(line)
        if not match:
            raise ValueError(f"{location}: unsupported include {line!r}")
        indent, _, path, section = match.groups()
        try:
            content = example(root, path.strip(), section)
        except (OSError, ValueError) as error:
            raise ValueError(f"{location}: {error}") from error
        # Snippets uses the default tab width of Python-Markdown for include indentation.
        prefix = indent.expandtabs(4)
        result.extend(prefix + code for code in content)
    return "\n".join(result).encode("utf-8")


def write_pages(root: Path, output: Path) -> None:
    """Mirror the served files and mark changes for the app bundle."""
    root = root.resolve()
    docs = root / "docs"
    if not docs.is_dir():
        raise FileNotFoundError(docs)
    output.mkdir(parents=True, exist_ok=True)
    stamp = output.with_name(output.name + ".stamp")
    changed = False
    try:
        # Remove children before their folders, also when a file replaces a folder.
        for target in sorted(output.rglob("*"), reverse=True):
            source = docs / target.relative_to(output)
            if target.is_dir():
                if not source.is_dir():
                    target.rmdir()
            elif not source.is_file():
                target.unlink()
                changed = True

        for page in docs.rglob("*"):
            if not page.is_file():
                continue
            target = output / page.relative_to(docs)
            data = expand(root, page) if page.suffix == ".md" else page.read_bytes()
            if target.is_file() and target.read_bytes() == data:
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            changed = True
    finally:
        # A later invalid include can stop the build after a change to another page.
        if changed or not stamp.exists():
            stamp.touch()


if __name__ == "__main__":
    command = argparse.ArgumentParser(description=__doc__)
    command.add_argument("output", type=Path, help="destination folder for the Markdown pages")
    write_pages(Path(__file__).resolve().parents[2], command.parse_args().output)
