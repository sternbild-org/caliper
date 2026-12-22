"""Reject boundary violations, and reject a platform condition that the base does not have."""

import argparse
from importlib import import_module
from pathlib import Path

from tools.git_base import tree_files

# The suffixes of C, C++, Objective-C and CUDA sources, headers and inline files.
NATIVE = {".c", ".cc", ".cpp", ".cu", ".cuh", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inc", ".inl", ".m", ".mm"}


def sources(root, folders):
    for name in tree_files(root):
        path = Path(name)
        if path.parts[0] in folders and path.suffix in NATIVE and (root / path).is_file():
            yield path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    folder = Path(__file__).parent
    parser.add_argument("name", choices=sorted(path.parent.name for path in folder.glob("*/check.py")))
    platform = parser.add_mutually_exclusive_group()
    platform.add_argument("--base", help="compare the platform conditions with this commit "
                                         "(default: the merge base of HEAD and origin/main)")
    platform.add_argument("--list", action="store_true", help="list the files that hold platform conditions")
    args = parser.parse_args()
    tool = import_module(f"tools.boundaries.{args.name}.check")
    root = Path(".")
    if hasattr(tool, "scan"):
        # This check rejects every violation, thus it has no base and nothing remains to list.
        if args.base or args.list:
            parser.error("--base and --list apply only to the platform check")
        errors = [f"{path}: {detail}" for path, detail in tool.scan(root)]
        print(f"{args.name}: {len(errors)} violations")
    elif args.list:
        print("\n".join(tool.uses(root)))
        return
    else:
        try:
            errors = tool.check(root, args.base)
        except ValueError as error:
            parser.error(str(error))
    if errors:
        raise SystemExit("\n".join(errors))


if __name__ == "__main__":
    main()
