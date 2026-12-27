"""Read public view calls and their kinds without loading Caliper Py."""

import ast
import re
from pathlib import Path

from tools.docs.check_api_reference import PACKAGE, module_all
from tools.docs.readers import Table

API = f"{PACKAGE}/__init__.py"
WIRE = f"{PACKAGE}/_wire_frame.py"


def _view_call(args: ast.arguments) -> bool:
    # A direct view call supplies a default view name and a rate for that view.
    positional = args.posonlyargs + args.args
    optional = {arg.arg for arg, _ in zip(reversed(positional), reversed(args.defaults))}
    optional.update(arg.arg for arg, default in zip(args.kwonlyargs, args.kw_defaults) if default is not None)
    return {"name", "rate"} <= optional


def read(name: str, root: Path) -> Table:
    if name != "view functions":
        raise ValueError(f"unknown Python table {name!r}")

    api = ast.parse((root / API).read_text(encoding="utf-8"), filename=API)
    wire = ast.parse((root / WIRE).read_text(encoding="utf-8"), filename=WIRE)
    kinds = [
        target.id.lower()
        for enum in wire.body if isinstance(enum, ast.ClassDef) and enum.name == "Kind"
        for member in enum.body if isinstance(member, ast.Assign)
        for target in member.targets if isinstance(target, ast.Name)
    ]
    calls = {node.name: node for node in api.body if isinstance(node, ast.FunctionDef) and _view_call(node.args)}
    rows = []
    for call in module_all(api):
        if call not in calls:
            continue
        # The summary of show declares its alternatives. The input selects one at run time.
        if call == "show":
            summary = (ast.get_docstring(calls[call]) or "").partition("\n\n")[0]
            words = set(re.findall(r"\w+", summary.lower()))
            outputs = [kind for kind in kinds if kind in words]
        else:
            outputs = [kind for kind in kinds if kind == call]
        if not outputs:
            raise ValueError(f"{API}: no view kind for {call} in {WIRE}")
        rows.append((f"caliper.{call}()", " or ".join(kind.capitalize() for kind in outputs)))
    if not rows:
        raise ValueError(f"{API}: no public view functions")
    return Table(("Call", "View Kind"), rows, [API, WIRE], code={"Call"})
