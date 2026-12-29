"""Report each pair from jscpd that includes a line the pull request adds or changes."""

import ast
import json
import os
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.parse import quote

from tools.colors.shared_colors import FULL_TARGETS
from tools.registry.registry import HANDLERS
from tools.shaders.generate import GENERATED, REPO


def scan():
    # The CLI replaces the ignore option. Keep the exclusions in the config and
    # add whole files from the generators. Files with only generated sections still contain source.
    ignore = json.loads(Path(".jscpd.json").read_text())["ignore"]
    ignore.extend(t.rel for handler in HANDLERS.values() for t in handler.full_targets)
    ignore.extend(name for name, _ in FULL_TARGETS)
    ignore.append(f"{GENERATED.relative_to(REPO)}/**")
    with TemporaryDirectory() as output:
        command = ["npm", "run", "--silent", "jscpd", "--", "--ignore", ",".join(ignore), "--output", output]
        subprocess.run(command, check=True)
        return json.loads((Path(output) / "jscpd-report.json").read_text())


def changed_lines(diff):
    # With no context, the new range of a hunk contains only changed lines.
    # A different marker for additions keeps source text distinct from the +++ header.
    changes = defaultdict(list)
    for line in diff.decode(errors="replace").split("\n"):
        if line.startswith("+++ "):
            name = line[4:].removesuffix("\t")
            if name.startswith('"'):
                name = ast.literal_eval(name)
        elif match := re.match(r"@@ -[\d,]+ \+(\d+)(?:,(\d+))? @@", line):
            start, count = map(int, match.groups("1"))
            if count:
                changes[name].append(range(start, start + count))
    return changes


def changed_line(place, changes):
    for span in changes.get(place["name"], ()):
        line = max(place["start"], span.start)
        if line <= place["end"] and line < span.stop:
            return line
    return None


def new_blocks(blocks, changes):
    for block in blocks:
        first, second = block["firstFile"], block["secondFile"]
        for place, other in ((first, second), (second, first)):
            line = changed_line(place, changes)
            if line is not None:
                yield block["lines"], place, other, line
                break  # One notice even if the change adds both copies.


def link(place, revision):
    name, start, end = place["name"], place["start"], place["end"]
    label = name.replace("`", "%60").replace("\n", "%0A").replace("\r", "%0D")
    return f"[`{label}:{start}-{end}`]({revision}/{quote(name)}#L{start}-L{end})"


def report(result, changes, revision, summary):
    files = result["statistics"]["total"]["sources"]
    if not files:
        raise ValueError("jscpd read no files")
    print("## Repeated Code\n", file=summary)
    blocks = list(new_blocks(result["duplicates"], changes))
    if not blocks:
        print(f"No new repeated blocks. jscpd read {files} files.", file=summary)
        return

    print("GitHub limits annotations per step. This summary lists every new block.\n", file=summary)
    # GitHub workflow commands escape line breaks and percent signs in data,
    # and also commas and colons in properties.
    data = str.maketrans({"%": "%25", "\r": "%0D", "\n": "%0A"})
    properties = str.maketrans({",": "%2C", ":": "%3A"})
    for lines, place, other, line in blocks:
        print(f"- {lines} lines in {link(place, revision)} and {link(other, revision)}", file=summary)
        name = place["name"].translate(data).translate(properties)
        source = other["name"].translate(data)
        print(f"::notice file={name},line={line}::{lines} lines also in {source}:{other['start']}-{other['end']}")


def main():
    base = sys.argv[1]
    diff = subprocess.check_output([
        "git", "-c", "core.quotePath=false", "diff", "--merge-base", base, "HEAD",
        "--no-prefix", "--unified=0", "--output-indicator-new=>", "--no-color",
    ])
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    revision = f"{os.environ['GITHUB_SERVER_URL']}/{os.environ['GITHUB_REPOSITORY']}/blob/{head}"
    with Path(os.environ["GITHUB_STEP_SUMMARY"]).open("a") as summary:
        report(scan(), changed_lines(diff), revision, summary)


if __name__ == "__main__":
    main()
