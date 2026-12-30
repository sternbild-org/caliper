"""Reject every boundary violation in the source tree or a configured native build.

No check permits an exception or compares violations with a base commit.
"""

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
    commands = parser.add_subparsers(dest="name", required=True)
    for path in sorted(folder.glob("*/check.py")):
        name = path.parent.name
        command = commands.add_parser(name)
        if name == "links":
            command.add_argument("root", metavar="build", type=Path)
        else:
            command.set_defaults(root=Path("."))
    args = parser.parse_args()
    tool = import_module(f"tools.boundaries.{args.name}.check")
    errors = [f"{path}: {detail}" for path, detail in tool.scan(args.root)]
    print(f"{args.name}: {len(errors)} violations")
    if errors:
        raise SystemExit("\n".join(errors))


if __name__ == "__main__":
    main()
