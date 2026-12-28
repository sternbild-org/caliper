"""Expand Snippets in the Markdown pages for Caliper MCP."""

import argparse
import shutil
from contextlib import chdir
from itertools import groupby
from operator import itemgetter
from pathlib import Path

from markdown import Markdown
from mkdocs.utils.yaml import yaml_load
from pymdownx.snippets import SnippetPreprocessor


def snippets(root: Path) -> SnippetPreprocessor:
    """Resolve relative base paths from the same directory as the site build."""
    with chdir(root):
        with Path("mkdocs.yml").open("rb") as config:
            extensions = yaml_load(config)["markdown_extensions"]
        name = "pymdownx.snippets"
        settings = next(entry for entry in extensions if isinstance(entry, dict) and name in entry)
        return Markdown(extensions=[name], extension_configs=settings).preprocessors["snippet"]


def write_pages(root: Path, output: Path) -> None:
    parser = snippets(root)
    docs = root / "docs"
    for page in docs.rglob("*"):
        if not page.is_file():
            continue
        target = output / page.relative_to(docs)
        target.parent.mkdir(parents=True, exist_ok=True)
        # Relative links in the app bundle need the original assets and navigation files.
        if page.suffix != ".md":
            shutil.copyfile(page, target)
            continue
        # Keep line endings and the final newline exactly as the author wrote them.
        lines = page.read_bytes().decode("utf-8").split("\n")
        # Only includes belong to the build. Leave escaped examples and section markers in the page.
        mask = parser.get_syntax_mask(lines, is_section=True)
        expanded = []
        for include, group in groupby(zip(mask, lines), key=itemgetter(0)):
            block = [line for _, line in group]
            expanded.extend(parser.run(block) if include else block)
        target.write_bytes("\n".join(expanded).encode("utf-8"))


if __name__ == "__main__":
    command = argparse.ArgumentParser(description=__doc__)
    command.add_argument("output", type=Path, help="destination folder for the Markdown pages")
    write_pages(Path(__file__).resolve().parents[2], command.parse_args().output)
