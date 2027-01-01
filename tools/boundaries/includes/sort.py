"""Check include order in the new native files named on the command line."""

import argparse
import re
import subprocess
from collections import defaultdict
from pathlib import Path

from tools.boundaries.native_source import SOURCE_SUFFIXES

STYLE = Path(__file__).with_name("include-sort.yaml")

# Consume comments and literals before a line inside one can match a directive.
# A trailing comment belongs to the directive, even if it spans several lines.
COMMENT = r"(?>/\*(?s:.*?)\*/)|//[^\r\n]*(?:(?<=\\)\r?\n[^\r\n]*)*"
TOKEN = re.compile(
    r'(?:^|(?<=\A\ufeff))(?<!\\\n)(?<!\\\r\n)[ \t]*#[ \t]*(?:include|import)[ \t]*'
    r'(?P<header>"[^"\r\n]+"|<[^>\r\n]+>)'
    rf'(?:[ \t]*(?:{COMMENT}))*[ \t]*(?=\r?$)'
    rf'|{COMMENT}'
    r'|R"(?P<tag>[^\s()\\]*)\((?s:.*?)\)(?P=tag)"'
    r'|"(?:\\(?:\r\n|(?s:.))|[^"\\\n])*"'
    r"|'(?:\\.|[^'\\\n])*'",
    re.MULTILINE,
)


def blocks(text):
    block = []
    for match in TOKEN.finditer(text):
        if not match["header"]:
            continue
        # A comment, conditional or other source line separates two blocks.
        if block and text[block[-1].end():match.start()].strip():
            yield block
            block = []
        block.append(match)
    if block:
        yield block


def arrange(path, block, newline):
    # clang-format can drop duplicates and reformat comments. Give it one
    # name per header, then restore every original directive in that order.
    directives = defaultdict(list)
    own = set()
    is_source = path.suffix in {".c", ".cc", ".cpp", ".cxx", ".cu", ".m", ".mm"}
    for match in block:
        name = match["header"]
        header = Path(name[1:-1])
        if is_source and header.stem == path.stem and header.suffix in {".h", ".hh", ".hpp", ".hxx", ".cuh"}:
            # LLVM recognizes a main header in quotes. Keep its original brackets below.
            name = f'"{name[1:-1]}"'
            own.add(name)
        directives[name].append(match.group())

    result = subprocess.run(
        ["clang-format", f"--style=file:{STYLE}", f"--assume-filename={path}"],
        input="".join(f"#include {name}\n" for name in directives),
        capture_output=True, text=True, check=True,
    )
    order = [line.removeprefix("#include ") for line in result.stdout.splitlines()]
    if sorted(filter(None, order)) != sorted(directives):
        raise ValueError("clang-format changed the header list")
    if own and order[0] not in own:
        raise ValueError("clang-format did not put the own header first")
    return newline.join(line for name in order for line in (directives[name] if name else [""]))


def ordered(path, source):
    text = source.decode("utf-8")
    result = []
    start = 0
    for block in blocks(text):
        if len(block) == 1:
            continue
        result.append(text[start:block[0].start()])
        newline = "\r\n" if text.startswith("\r\n", block[0].end()) else "\n"
        result.append(arrange(path, block, newline))
        start = block[-1].end()
    result.append(text[start:])
    return "".join(result).encode("utf-8")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", type=Path, nargs="+")
    errors = []
    for path in parser.parse_args(argv).files:
        try:
            if path.suffix not in SOURCE_SUFFIXES:
                raise ValueError("expected a native source file or header")
            source = path.read_bytes()
            if ordered(path, source) != source:
                errors.append(f"{path}: check include order and blank lines between groups")
        except subprocess.CalledProcessError as error:
            errors.append(f"{path}: clang-format failed: {error.stderr.strip()}")
        except (OSError, ValueError) as error:
            errors.append(f"{path}: {error}")
    if errors:
        raise SystemExit("\n".join(errors))


if __name__ == "__main__":
    main()
