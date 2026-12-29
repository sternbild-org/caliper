"""Write integer limits into the native declarations that the registry checks.

Run python3 -m tools.registry.write_limit_copies LIMIT_ID ... from the repository root.
Only a native copy with a single decimal value group can change. The usual registry command
writes the Python constants and the reference page.
"""

import argparse
import re
from pathlib import Path

from tools.registry.registry import load_registry


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("limits", nargs="+")
    args = parser.parse_args()
    root = Path.cwd()
    limits = load_registry(root, "limits")["limit"]
    outputs: dict[Path, str] = {}
    for name in args.limits:
        entry = limits.get(name)
        if not entry or entry["status"] != "active" or not isinstance(entry.get("value"), int):
            parser.error(f"{name} is not an active integer limit")
        native = [copy for copy in entry["copies"] if copy["file"].endswith((".cpp", ".mm", ".h", ".hpp"))]
        if not native:
            parser.error(f"{name} has no native declaration")
        for copy in native:
            path = (root / copy["file"]).resolve()
            if not path.is_relative_to(root):
                parser.error(f"{name} has a copy outside the repository")
            pattern = re.compile(copy["pattern"], re.MULTILINE)
            if "value" not in pattern.groupindex:
                parser.error(f"{name} needs a value group in {copy['file']}")
            if path not in outputs:
                outputs[path] = path.read_text(encoding="utf-8")
            text = outputs[path]
            matches = list(pattern.finditer(text))
            if not matches:
                parser.error(f"{name} has no declaration in {copy['file']}")
            for match in reversed(matches):
                start, end = match.span("value")
                if start < 0 or not text[start:end].isdecimal():
                    parser.error(f"{name} needs decimal digits in {copy['file']}")
                text = text[:start] + str(entry["value"]) + text[end:]
            outputs[path] = text
    for path, text in outputs.items():
        if text != path.read_text(encoding="utf-8"):
            path.write_text(text, encoding="utf-8")


if __name__ == "__main__":
    main()
