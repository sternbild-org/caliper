"""Count retired terms in the Markdown source after the registry verifies its tables."""

import json
import re
import shutil
import subprocess
import tempfile
from collections import Counter, defaultdict
from collections.abc import Iterator
from pathlib import Path
from typing import Any

from tools.registry.vale_platform.install import VERSION


def _literal(text: str) -> str:
    return re.escape(text).replace(r"\ ", " ")


def term_pattern(term: str) -> str:
    """Use the same plural and path boundaries in pages and interface strings."""
    literal = _literal(term)
    if term.endswith("."):
        return r"(?<![A-Za-z0-9_-])" + literal
    return r"(?<![A-Za-z0-9_./-])" + literal + r"s?(?![A-Za-z0-9_/-]|\.[A-Za-z0-9_])"


def _exact(name: str) -> str:
    # A letter, digit or underscore needs a token boundary. Punctuation can start or end a prefix.
    left = r"(?<![A-Za-z0-9_-])" if re.match(r"\w", name[0]) else ""
    right = r"(?![A-Za-z0-9_-])" if re.match(r"\w", name[-1]) else ""
    return left + _literal(name) + right


def _style(root: Path, retired: dict[str, Any]) -> None:
    style = root / "styles/Retired"
    style.mkdir(parents=True)
    (root / ".vale.ini").write_text(
        "StylesPath = styles\nMinAlertLevel = warning\n\n[*.md]\nBasedOnStyles = Retired\n",
        encoding="utf-8",
    )
    for key, entry in retired.items():
        names = entry.get("names")
        # Source scopes retain destinations and file includes. Exact names also count in code.
        rule = {
            "extends": "existence",
            "message": "Retired term '%s'.",
            "level": "warning" if entry.get("renaming") else "error",
            "scope": "raw" if names else ["raw & ~doc(pre.fenced) & ~code & ~comment", "raw & frontmatter"],
            "ignorecase": not entry["case_sensitive"],
            "nonword": True,
            "raw": ["(?:" + "|".join(map(_exact, names)) + ")" if names else term_pattern(entry["term"])],
        }
        # JSON scalars and arrays preserve quotes and backslashes in YAML.
        yaml = "".join(f"{k}: {json.dumps(v)}\n" for k, v in rule.items())
        (style / f"{key}.yml").write_text(yaml, encoding="utf-8")


def executable() -> str:
    """Require the pinned release even when the checkout has no pages."""
    vale = shutil.which("vale")
    setup = f"Vale {VERSION} is required on PATH. See docs/development/code-conventions.md#naming."
    if not vale:
        raise ValueError(setup)
    # The linter runs in a temporary folder even when PATH contains a relative directory.
    vale = str(Path(vale).resolve())
    version = subprocess.run([vale, "--version"], text=True, capture_output=True)
    if version.returncode or version.stdout.strip() != f"vale version {VERSION}":
        raise ValueError(f"{setup} Found {version.stdout.strip()!r}.")
    return vale


def matches(
    pages: dict[str, str], retired: dict[str, Any], vale: str
) -> Iterator[tuple[str, int, str, str]]:
    """Yield the source path, line, entry and registered name of each occurrence."""
    if not pages or not retired:
        return
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        _style(root, retired)
        # Flat names keep the command independent of path length, separators and hidden folders.
        paths = {f"{i}.md": path for i, path in enumerate(pages)}
        for file, path in paths.items():
            (root / file).write_bytes(pages[path].encode())
        output = subprocess.check_output(
            [vale, "--no-global", "--no-skip", "--no-exit", "--output=JSON", "--config=.vale.ini", *paths],
            cwd=root,
        )
    for file, alerts in json.loads(output).items():
        for alert in alerts:
            key = alert["Check"].removeprefix("Retired.")
            entry = retired[key]
            name = entry["term"]
            if names := entry.get("names"):
                match = alert["Match"]
                name = match if entry["case_sensitive"] else next(
                    n for n in names if n.casefold() == match.casefold()
                )
            yield paths[file], alert["Line"], key, name


def counts(
    pages: dict[str, str], retired: dict[str, Any], vale: str
) -> Iterator[tuple[str, str, Counter[str], list[int]]]:
    """Count repeated uses on a line, but show each line only once in diagnostics."""
    groups = defaultdict(list)
    for path, line, key, name in matches(pages, retired, vale):
        groups[key, path].append((name, line))
    for (key, path), hits in groups.items():
        yield key, path, Counter(name for name, _ in hits), sorted({line for _, line in hits})
