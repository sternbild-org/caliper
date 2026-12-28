"""Read the stage names for the load report without importing the benchmark."""

import ast
from pathlib import Path

from tools.docs.readers import Table

SOURCE = "tools/bench/bench_load.py"


def read(name: str, root: Path) -> Table:
    if name != "intervals":
        raise ValueError(f"unknown load stage table {name!r}")
    try:
        module = ast.parse((root / SOURCE).read_text(encoding="utf-8"), filename=SOURCE)
    except SyntaxError as error:
        raise ValueError(f"{SOURCE}: {error}") from error

    declarations = {
        target.id: node.value
        for node in module.body if isinstance(node, ast.Assign)
        for target in node.targets if isinstance(target, ast.Name)
    }

    def elements(key):
        value = declarations.get(key)
        if not isinstance(value, ast.Tuple):
            raise ValueError(f"{SOURCE}: expected a tuple for {key}")
        return value.elts

    rows = []
    for stage in elements("STAGES"):
        # The benchmark expands its view states in place with *VIEW.
        if isinstance(stage, ast.Starred) and isinstance(stage.value, ast.Name):
            items = elements(stage.value.id)
        else:
            items = [stage]
        for item in items:
            if not isinstance(item, ast.Constant) or not isinstance(item.value, str):
                raise ValueError(f"{SOURCE}:{item.lineno}: expected a literal stage name")
            rows.append((item.value,))
    return Table(("Stage",), rows, (SOURCE,), code={"Stage"})
