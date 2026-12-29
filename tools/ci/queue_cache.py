#!/usr/bin/env python3
"""Preserve cache paths, hidden files, links and executable bits across an artifact transfer."""
import json
import os
import sys
import tarfile
from pathlib import Path


def pack(folder, paths, roots):
    folder.mkdir()
    entries = []
    for pattern in paths.splitlines():
        # actions/cache accepts workspace paths, home paths and absolute runner paths.
        path = Path(pattern).expanduser().absolute()
        name, root = next((name, root) for name, root in roots.items() if path.is_relative_to(root))
        relative = path.relative_to(root)
        # The artifact action omits hidden files by default and loses modes. Tar preserves both and symbolic links.
        with tarfile.open(folder / f"{len(entries)}.tar", "w") as archive:
            for match in root.glob(str(relative)):
                archive.add(match, arcname=match.relative_to(root))
        # The actions/cache version includes the literal path list, including globs, tildes and order.
        # Preserve the separator after runner.temp even when the Windows workflow uses a forward slash.
        absolute = Path(pattern).is_absolute()
        entries.append((name, absolute, pattern[len(str(root)):] if absolute else pattern))
    (folder / "paths.json").write_text(json.dumps(entries))


def unpack(folder, roots):
    paths = []
    for index, (name, absolute, pattern) in enumerate(json.loads((folder / "paths.json").read_text())):
        root = roots[name]
        # Python tarfile's data filter rejects members and links that leave the destination.
        with tarfile.open(folder / f"{index}.tar") as archive:
            archive.extractall(root, filter="data")
        paths.append(str(root) + pattern if absolute else pattern)
    return paths


def main():
    temp = Path(os.environ["RUNNER_TEMP"])
    folder = temp / "queue-cache"
    # Match the specific roots first. The workspace and temporary directory can both be under home.
    roots = {"temp": temp, "workspace": Path.cwd(), "home": Path.home()}
    # The merge group packs the cache. The push job restores it under the paths of the new runner.
    if sys.argv[1] == "pack":
        pack(folder, os.environ["CACHE_PATHS"], roots)
    else:
        # GitHub workflow commands require a delimiter for a multiline output such as the Cargo path list.
        with open(os.environ["GITHUB_OUTPUT"], "a") as output:
            print("paths<<END_PATHS", *unpack(folder, roots), "END_PATHS", sep="\n", file=output)


if __name__ == "__main__":
    main()
