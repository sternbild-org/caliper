"""Fast checks for the landing site in site/.

Every script of the site must parse, and every local file that a page or a module names must exist. Run from the
repository root: python3 tools/site/check_site.py, after the site and docs builds.
The two output folders share one URL space on Pages.
"""
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote, urljoin, urlsplit

import yaml

ROOT = Path(__file__).resolve().parents[2]
SITE = ROOT / "site"
# Vendored libraries are checked by their authors; templates are inputs to site/build_examples.py.
SKIP = {"vendor", "templates", "__pycache__"}
IMPORT = re.compile(r"""(?:\bfrom\s+|\bimport\s*\(\s*)['"](\.{1,2}/[^'"]+)['"]""")
CSS_URL = re.compile(r"""url\(\s*['"]?([^'")\s]+)""", re.I)


class References(HTMLParser):
    """Collect browser links and their possible fragment targets."""

    def __init__(self) -> None:
        super().__init__()
        self.values: list[str] = []
        self.anchors: set[str] = set()

    def handle_starttag(self, tag, attrs):
        for name, value in attrs:
            if not value:
                continue
            if name in ("src", "href", "poster"):
                self.values.append(value)
            elif name == "id" or (tag == "a" and name == "name"):
                self.anchors.add(value)
            elif name == "srcset" and "data:" not in value:
                self.values.extend(item.split()[0] for item in value.split(",") if item.strip())


def check_links(site: Path, docs: Path, home: str) -> list[str]:
    """Resolve the two trees at their deployment URLs, without a network request."""
    base = urlsplit(home)
    pages = {}
    errors = []
    for prefix, root in (("", site), ("docs/", docs)):
        if not (root / "index.html").is_file():
            errors.append(f"Missing {prefix}index.html")
        for page in root.rglob("*.html"):
            rel = page.relative_to(root)
            if "templates" in rel.parts:
                continue
            refs = References()
            refs.feed(page.read_text(encoding="utf-8"))
            pages[prefix + rel.as_posix()] = refs

    for prefix, root in (("", site), ("docs/", docs)):
        for sheet in root.rglob("*.css"):
            refs = References()
            refs.values.extend(CSS_URL.findall(sheet.read_text(encoding="utf-8")))
            pages[prefix + sheet.relative_to(root).as_posix()] = refs

    for name, refs in pages.items():
        for value in refs.values:
            target = urlsplit(urljoin(urljoin(home, name), value))
            if target.netloc != base.netloc or target.scheme not in ("http", "https"):
                continue
            path = unquote(target.path)
            # Other projects on the Pages host have separate deployment trees.
            if not path.startswith(base.path) and urlsplit(value).netloc:
                continue
            if not path.startswith(base.path) or ".." in Path(path).parts or "//" in path:
                errors.append(f"{name}: outside site: {value}")
                continue
            rel = path.removeprefix(base.path)
            file = docs / rel.removeprefix("docs/") if rel.startswith("docs/") else site / rel
            if file.is_dir():
                rel = rel.rstrip("/") + "/index.html" if rel else "index.html"
                file /= "index.html"
            if not file.is_file():
                errors.append(f"{name}: no file for {value}")
            elif target.fragment and rel.endswith(".html") and rel in pages and unquote(target.fragment) not in pages[rel].anchors:
                errors.append(f"{name}: no anchor for {value}")
    print(f"Checked {sum(len(page.values) for page in pages.values())} links in {len(pages)} pages")
    return errors


def site_files(pattern: str) -> list[Path]:
    return sorted(p for p in SITE.rglob(pattern) if not SKIP & set(p.relative_to(SITE).parts))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--docs", type=Path, default=ROOT / "build/wiki-site")
    args = parser.parse_args()
    home = yaml.load((ROOT / "mkdocs.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)["extra"]["homepage"]
    errors = check_links(SITE, args.docs, home)
    if not site_files("*.js"):
        errors.append("No site scripts to parse")

    node = shutil.which("node")
    if node is None:
        errors.append("node is not on PATH, so the scripts were not parsed")
    with tempfile.TemporaryDirectory() as tmp:
        for script in site_files("*.js"):
            text = script.read_text(encoding="utf-8")
            for value in IMPORT.findall(text):
                if not (script.parent / value.split("?", 1)[0]).exists():
                    errors.append(f"{script.relative_to(ROOT)}: no file for import {value}")
            if node is None:
                continue
            # Parsed as a module, as the page loads most of them; a classic script parses the same way.
            copy = Path(tmp) / f"{script.stem}.mjs"
            copy.write_text(text, encoding="utf-8")
            result = subprocess.run([node, "--check", str(copy)], capture_output=True, text=True)
            if result.returncode:
                lines = [line.strip() for line in result.stderr.splitlines() if line.strip()]
                named = [line for line in lines if "Error" in line]
                errors.append(f"{script.relative_to(ROOT)}: {(named or lines or ['does not parse'])[0]}")

    for error in errors:
        print(error, file=sys.stderr)
    checked = len(site_files("*.html")) + len(site_files("*.js"))
    print(f"check_site: {checked} files, {len(errors)} problems")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
