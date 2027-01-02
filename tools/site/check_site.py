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
import urllib.request
from html.parser import HTMLParser
from http.client import HTTPException
from pathlib import Path
from urllib.parse import unquote, urljoin, urlsplit

import yaml

ROOT = Path(__file__).resolve().parents[2]
SITE = ROOT / "site"
# Deploy Pages removes the generator inputs before it uploads the site.
EXCLUDED = {"build_examples.py", "build_lists.py", "templates", "__pycache__"}
# Vendored libraries ship with the site but their authors check the scripts.
SKIP = EXCLUDED | {"vendor"}
IMPORT = re.compile(r"""(?:\bfrom\s+|\bimport\s*\(\s*)['"](\.{1,2}/[^'"]+)['"]""")
CSS_URL = re.compile(r"""url\(\s*['"]?([^'")\s]+)""", re.I)


class CodeBlocks(HTMLParser):
    """Collect the text a reader can copy, including text inside syntax highlights."""

    def __init__(self):
        super().__init__()
        self.blocks: list[str] = []
        self.in_pre = False

    def handle_starttag(self, tag, attrs):
        if tag == "pre":
            self.in_pre = True
            self.blocks.append("")

    def handle_data(self, data):
        if self.in_pre:
            self.blocks[-1] += data

    def handle_endtag(self, tag):
        if tag == "pre":
            self.in_pre = False


def check_move_rules(docs: Path) -> list[str]:
    page = Path("development/setup-and-build/index.html")
    source = Path("examples/documentation/paths.moves.tsv")
    if not (docs / page).is_file():
        return [f"Missing {page}"]
    blocks = CodeBlocks()
    blocks.feed((docs / page).read_text(encoding="utf-8"))
    blocks.close()
    # The move utility needs literal tabs between fields.
    if (ROOT / source).read_text(encoding="utf-8") not in blocks.blocks:
        return [f"{page}: expected a code block with the exact contents of {source}"]
    return []


class References(HTMLParser):
    """Collect browser links and their possible fragment targets."""

    def __init__(self) -> None:
        super().__init__()
        self.values: list[str] = []
        self.anchors: set[str] = set()
        self.in_style = False

    def handle_starttag(self, tag, attrs):
        self.in_style = tag == "style"
        attributes = dict(attrs)
        for name, value in attrs:
            if not value:
                continue
            if name in ("src", "href", "poster", "action", "formaction"):
                self.values.append(value)
            elif tag == "meta" and name == "content" and (
                attributes.get("property") in ("og:image", "og:url") or attributes.get("name") == "twitter:image"
            ):
                self.values.append(value)
            elif tag == "sternbild-product-header" and name in ("home", "icon"):
                self.values.append(value)
            elif tag == "sternbild-footer" and name in ("data-home", "data-license-href"):
                self.values.append(value)
            elif name == "style":
                self.values.extend(CSS_URL.findall(value))
            elif name == "id" or (tag == "a" and name == "name"):
                self.anchors.add(value)
            elif name == "srcset" and "data:" not in value:
                self.values.extend(item.split()[0] for item in value.split(",") if item.strip())

    def handle_data(self, data):
        if self.in_style:
            self.values.extend(CSS_URL.findall(data))

    def handle_endtag(self, tag):
        if tag == "style":
            self.in_style = False


def external_errors(targets: dict[str, dict[str, str]]) -> list[str]:
    """Read each document once, even when several pages link to its fragments."""
    errors = []
    for url, fragments in sorted(targets.items()):
        try:
            with urllib.request.urlopen(url) as response:
                if response.headers.get_content_type() == "text/html" and any(fragments):
                    refs = References()
                    refs.feed(response.read().decode(response.headers.get_content_charset() or "utf-8"))
                    for fragment, page in fragments.items():
                        if fragment and unquote(fragment) not in refs.anchors:
                            errors.append(f"{page}: no anchor for {url}#{fragment}")
        except (OSError, HTTPException, ValueError, LookupError) as error:
            errors.append(f"{next(iter(fragments.values()))}: {url}: {error}")
    return errors


def check_links(site: Path, docs: Path, home: str, *, external: bool = False) -> list[str]:
    """Keep the deployment check offline unless the caller requests external links."""
    outside = {}
    base = urlsplit(home)
    pages = {}
    errors = []
    for prefix, root in (("", site), ("docs/", docs)):
        if not (root / "index.html").is_file():
            errors.append(f"Missing {prefix}index.html")
        for page in root.rglob("*"):
            rel = page.relative_to(root)
            if page.suffix not in (".html", ".css") or (root == site and rel.parts[0] in EXCLUDED):
                continue
            refs = References()
            text = page.read_text(encoding="utf-8")
            if page.suffix == ".css":
                refs.values.extend(CSS_URL.findall(text))
            else:
                refs.feed(text)
            pages[prefix + rel.as_posix()] = refs

    checked = 0
    for name, refs in pages.items():
        for value in refs.values:
            target = urlsplit(urljoin(urljoin(home, name), value))
            if target.scheme not in ("http", "https"):
                continue
            path = unquote(target.path)
            # Other projects on the Pages host have separate deployment trees.
            if target.netloc != base.netloc or (not path.startswith(base.path) and urlsplit(value).netloc):
                if external:
                    url = target._replace(fragment="").geturl()
                    outside.setdefault(url, {}).setdefault(target.fragment, name)
                continue
            checked += 1
            if not path.startswith(base.path) or ".." in Path(path).parts or "//" in path:
                errors.append(f"{name}: outside site: {value}")
                continue
            rel = path.removeprefix(base.path)
            top, _, rest = rel.partition("/")
            if top in EXCLUDED:
                errors.append(f"{name}: no file for {value}")
                continue
            file = docs / rest if top == "docs" else site / rel
            if file.is_dir():
                rel = rel.rstrip("/") + "/index.html" if rel else "index.html"
                file /= "index.html"
            if not file.is_file():
                errors.append(f"{name}: no file for {value}")
            elif target.fragment and rel.endswith(".html") and rel in pages and unquote(target.fragment) not in pages[rel].anchors:
                errors.append(f"{name}: no anchor for {value}")
    if external:
        errors.extend(external_errors(outside))
        print(f"Checked {sum(map(len, outside.values()))} external targets")
    print(f"Checked {checked} local links in {len(pages)} pages and stylesheets")
    return errors


def site_files(pattern: str) -> list[Path]:
    return sorted(p for p in SITE.rglob(pattern) if not SKIP & set(p.relative_to(SITE).parts))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--docs", type=Path)
    parser.add_argument("--external", action="store_true", help="also request targets outside the deployment")
    args = parser.parse_args()
    config = yaml.load((ROOT / "mkdocs.yml").read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
    docs = args.docs or ROOT / config["site_dir"]
    errors = check_links(SITE, docs, config["extra"]["homepage"], external=args.external)
    errors.extend(check_move_rules(docs))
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
