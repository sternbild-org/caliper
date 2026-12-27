#!/usr/bin/env python3
"""Compare manual reference tables with public declarations.

Read source files without imports of the packages or a build. Each check owns
its rows and raises ValueError on the first difference. Descriptions, runtime
behavior and tables that the documentation build generates are outside this check.
"""

import argparse
import ast
import re
import sys
from collections import Counter
from pathlib import Path

if __package__:
    from . import check_api_reference as api
    from .generate_piece_reference import eval_cpp_expr
else:
    import check_api_reference as api
    from generate_piece_reference import eval_cpp_expr

ROOT = Path(__file__).resolve().parents[2]
C = api.load_hook(ROOT)


def table(root, page, *columns, section=None):
    """Read one pipe table by its first columns, outside examples and generated blocks."""
    text = api.outside_fences((root / page).read_text(encoding="utf-8"))
    text = re.sub(r"<!-- BEGIN generated .*?<!-- END generated .*?-->", "", text, flags=re.S)
    rows = None
    heading = None
    for block in re.findall(r"^## .*$|(?:^\|.*(?:\n|$))+", text, re.M):
        if block.startswith("## "):
            heading = block[3:].strip()
            continue
        if section and heading != section:
            continue
        cells = [tuple(cell.strip() for cell in line[1:].rstrip().removesuffix("|").split("|"))
                 for line in block.splitlines()]
        if cells[0][:len(columns)] != columns:
            continue
        if rows is not None or not cells[2:] or not all(re.fullmatch(r":?-+:?", s) for s in cells[1]):
            raise ValueError(f"{page}: duplicate or invalid table for {columns}")
        rows = cells[2:]
        if any(len(row) < len(columns) for row in rows):
            raise ValueError(f"{page}: incomplete row for {columns}")
    if rows is None:
        raise ValueError(f"{page}: no table for {columns} in {section or 'page'}")
    return rows


def compare(where, expected, actual):
    # The pages group related rows, and some orders differ from declaration order.
    source, page = Counter(expected), Counter(actual)
    if not source or source != page:
        raise ValueError(f"{where}: missing {list((source - page).elements())}, "
                         f"unexpected {list((page - source).elements())}")


def check_events(root):
    header = C.parse_header(str(root / "sdk/c/include/caliper/embed.h"))
    events = [m.name for d in header.of("enum") if d.name == "CaliperEventType" for m in d.members]
    page = "docs/cpp/frame-loop.md"
    rows = table(root, page, "`CaliperEventType`")
    compare(page, (f"`{event}`" for event in events), (row[0] for row in rows))


def check_services(root):
    services = []
    for path in sorted((root / api.SERVICES).glob("*.h")):
        header = C.parse_header(str(path))
        for macro in header.of("macro"):
            if re.fullmatch(r"CALIPER_\w+_V\d+(?:_\d+)*", macro.name):
                services.append((Path("services") / path.name, f"`{ast.literal_eval(macro.value)}`"))
    names = [name for _, name in services]
    catalog = "docs/instruments/services/service-catalog.md"
    compare(catalog, names, (r[0] for r in table(root, catalog, "Id")))

    # Host Services abbreviates later revisions after the first full id in a row.
    host = "docs/cpp/host-services.md"
    documented = []
    for cell, header, *_ in table(root, host, "Service ID", "Header and Struct"):
        pattern = re.match(r"`(services/[\w*]+\.h)`", header)
        if not pattern:
            raise ValueError(f"{host}: invalid service header {header}")
        first, *revisions = re.split(r",\s*", cell)
        prefix = first.rsplit(".", 1)[0]
        ids = [first, *(rev.replace("`", prefix + ".", 1) for rev in revisions)]
        compare(f"{host} {pattern[1]}", (name for path, name in services if path.match(pattern[1])), ids)
        documented.extend(ids)
    compare(host, names, documented)


def field_default(kind, value, constants):
    if value is None:
        if kind.startswith("std::optional<"):
            return "unset"
        if kind == "std::string" or kind.startswith(("std::vector<", "std::map<")):
            return "empty"
        raise ValueError(f"Unknown default for {kind}")
    if value in constants:
        # The reference gives the count, without the C++ cast or the MiB annotation.
        expr = re.sub(r"size_t\((\d+)\)", r"\1", constants[value])
        value = eval_cpp_expr(expr).split(" (")[0].replace(",", "")
    return f"`{value}`"


def check_fields(root, header, page_name, owner):
    """Read plain data structs only. Reject unsupported members instead of dropping them."""
    page = f"docs/cpp/{page_name}.md"
    columns = [f"Field in `{owner}`", "Type"]
    if owner != "ConnectionEnd":
        columns.append("Default")
    rows = table(root, page, *columns)
    body = re.search(rf"\bstruct\s+{owner}\s*\{{([^{{}}]*)\}}\s*;", header)
    if not body:
        raise ValueError(f"Cannot read struct {owner}")
    constants = dict(re.findall(r"\bconstexpr\s+\w+\s+(\w+)\s*=\s*([^;]+);", header))
    fields = []
    for declaration in body[1].split(";"):
        if not declaration.strip():
            continue
        field = re.fullmatch(r"(.+?)\s+(\w+)(?:\s*=\s*(.+))?", declaration.strip())
        if not field:
            raise ValueError(f"{owner}: unsupported member {declaration.strip()}")
        kind, name, value = field.groups()
        row = (f"`{name}`", f"`{kind}`")
        if "Default" in columns:
            row += (field_default(kind, value, constants),)
        fields.append(row)
    documented = [(name, *row[1:len(columns)]) for row in rows for name in re.split(r",\s*", row[0])]
    compare(f"{page} {owner}", fields, documented)


def check_attributes(root, module, owner):
    source = (root / f"sdk/js/{module}.ts").read_text(encoding="utf-8")
    source = re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.S)
    tags = re.findall(rf"""customElements\.define\(\s*['"]([\w-]+)['"]\s*,\s*{owner}\s*\)""", source)
    if len(tags) != 1:
        raise ValueError(f"{module}.ts: expected one element registration for {owner}")
    tag = tags[0]
    # Each exported element declares its own literal list. The page groups attributes by tag.
    body = re.search(rf"^export\s+class\s+{owner}\s+extends\s+HTMLElement\s*\{{(.*?)^}}", source, re.M | re.S)
    match = body and re.search(
        r"^\s*static\s+get\s+observedAttributes\(\)\s*:\s*string\[\]\s*\{\s*"
        r"return\s*(\[[^\]]*\])\s*;?\s*}", body[1], re.M)
    if not match:
        raise ValueError(f"{module}.ts: cannot read {owner}.observedAttributes")
    names = ast.literal_eval(match[1])
    page = "docs/web/browser-elements.md"
    rows = table(root, page, "Attribute", section=f"`<{tag}>`")
    compare(f"{page} {tag}", (f"`{name}`" for name in names), (row[0] for row in rows))


def check_arguments(root):
    page = "docs/python/data-view-calls.md"
    rows = table(root, page, "Argument", "Type", "Default")
    tree = ast.parse((root / api.PACKAGE / "__init__.py").read_text(encoding="utf-8"))
    public = api.module_all(tree)
    functions = {node.name: node.args for node in tree.body if isinstance(node, ast.FunctionDef)}
    for name in ("show", "points", "histogram", "offer"):
        if name not in public or name not in functions:
            raise ValueError(f"{page}: missing public function caliper.{name}")
        args = functions[name]
        # Positional defaults align with the last parameters. Keyword-only defaults align by index.
        defaults = dict(zip(reversed(args.args), reversed(args.defaults)))
        defaults.update(zip(args.kwonlyargs, args.kw_defaults))
        expected = [(f"`{arg.arg}`", f"`{ast.unparse(value)}`") for arg, value in defaults.items()
                    if arg.arg in ("dims", "data_view") and value is not None]
        compare(f"{page} caliper.{name}", expected, ((r[0], r[2]) for r in rows))


def check(root):
    check_events(root)
    check_services(root)
    abi = C.parse_header(str((root / api.SERVICES).parent / "abi.h"))
    page = "docs/instruments/instrument-contract.md"
    symbols = [ast.literal_eval(d.value) for d in abi.of("macro") if d.name == "CALIPER_DESCRIPTOR_SYMBOL"]
    compare(page, (f"`{name}`" for name in symbols), (r[0] for r in table(root, page, "Call")))

    header = (root / "sdk/cpp/include/caliper/caliper.hpp").read_text(encoding="utf-8")
    code, _ = C._strip_comments(header)
    for page, structs in (
        ("view-calls", ("ShowOptions", "PointsOptions")),
        ("scene-calls", ("SceneOptions", "SceneCameraOptions")),
        ("run-control-calls", ("ParamOptions",)),
        ("transport-calls", ("ConnectionEnd", "LocalOptions", "ServeOptions", "ConnectOptions")),
    ):
        for owner in structs:
            check_fields(root, code, page, owner)

    check_attributes(root, "element", "CaliperView")
    check_attributes(root, "controls", "CaliperControls")
    check_attributes(root, "docs-embed", "CaliperReplay")
    check_arguments(root)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", required=True)
    parser.add_argument("--root", type=Path, default=ROOT)
    try:
        check(parser.parse_args().root)
    except (OSError, SyntaxError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    print("Manual interface tables match the selected public declarations.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
