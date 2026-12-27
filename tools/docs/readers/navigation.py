"""Read guide links from the MkDocs navigation files in declaration order."""

import posixpath
from itertools import dropwhile
from pathlib import Path

import yaml
from mkdocs_awesome_nav.nav.config import (
    ConfigModel,
    NavConfigItemDict,
    NavConfigItemStr,
)

from tools.docs.readers import Table


def entries(items):
    """A bare path has no label. A glob does not declare individual links."""
    if not isinstance(items, list):
        raise ValueError("expected a navigation sequence")
    for item in items:
        if isinstance(item, NavConfigItemStr):
            yield None, item.root
        elif isinstance(item, NavConfigItemDict):
            yield from item.root.items()


def read(name: str, root: Path) -> Table:
    if name == "entry-points":
        column, origin = "Page", "."
    elif name == "documentation-map":
        column, origin = "Section", "introduction"
    else:
        raise ValueError(f"unknown navigation table {name!r}")

    sources = []
    rows = []

    def nav(folder="."):
        source = Path("docs") / folder / ".nav.yml"
        sources.append(source)
        try:
            config = ConfigModel.from_yaml((root / source).read_text(encoding="utf-8"))
        except (yaml.YAMLError, TypeError, ValueError) as error:
            raise ValueError(f"{source}: {error}") from error
        if "nav" not in config.model_fields_set:
            raise ValueError(f"{source}: missing nav")
        return entries(config.nav)

    def link(label, target, folder="."):
        if not label or not isinstance(target, str):
            raise ValueError(f"expected a named page in {folder}")
        destination = posixpath.relpath(posixpath.join(folder, target), origin)
        rows.append((f"[{label}]({destination})",))

    for section, target in nav():
        if section == "Introduction":
            pages = entries(target)
            if name == "documentation-map":
                # The map starts at the replay, after the installation guides.
                pages = dropwhile(lambda page: page[0] != "First Look", pages)
            for label, page in pages:
                link(label, page)
        elif not section or not isinstance(target, str) or target.endswith(".md"):
            continue
        elif name == "documentation-map" or section.startswith("Caliper "):
            # The map links to the plan in Roadmap. Other sections use their index.
            home = "plan.md" if section == "Roadmap" else "index.md"
            for _, page in nav(target):
                if page == home:
                    link(section, page, target)
                    break
            else:
                raise ValueError(f"docs/{target}/.nav.yml: missing {home}")
        elif section == "Examples":
            # The guide links to local examples. The site adds external examples at build time.
            for label, page in nav(target):
                if label:
                    link(label, page, target)
        elif section == "Instruments":
            for group, children in nav(target):
                if not isinstance(children, list):
                    continue
                # The first reference introduces the instrument contract.
                if group in ("Examples", "Reference"):
                    for label, page in entries(children):
                        link(label, page, target)
                        if group == "Reference":
                            break

    return Table((column,), rows, sources)
