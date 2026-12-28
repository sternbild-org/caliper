"""Reject every boundary violation. No check has a list of exceptions or a base commit."""

import argparse
from importlib import import_module
from pathlib import Path

from tools.boundaries.git_base import tree_files
from tools.boundaries.native_source import SOURCE_SUFFIXES


def sources(root, folders):
    for name in tree_files(root):
        path = Path(name)
        if path.parts[0] in folders and path.suffix in SOURCE_SUFFIXES and (root / path).is_file():
            yield path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    folder = Path(__file__).parent
    parser.add_argument("name", choices=sorted(path.parent.name for path in folder.glob("*/check.py")))
    args = parser.parse_args()
    tool = import_module(f"tools.boundaries.{args.name}.check")
    errors = [f"{path}: {detail}" for path, detail in tool.scan(Path("."))]
    print(f"{args.name}: {len(errors)} violations")
    if errors:
        raise SystemExit("\n".join(errors))


if __name__ == "__main__":
    main()
