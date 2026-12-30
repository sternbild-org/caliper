"""Match each retained Python constant to its declaration and Vulture report."""

import ast
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def assignments(path):
    # A local variable with the same name cannot replace a module constant.
    for node in ast.parse(path.read_bytes(), filename=str(path)).body:
        if isinstance(node, ast.Assign):
            for target in node.targets:
                if isinstance(target, ast.Name):
                    yield target.id, target.lineno
        elif isinstance(node, ast.AnnAssign) and node.value and isinstance(node.target, ast.Name):
            yield node.target.id, node.target.lineno


def problems(reports, root=ROOT):
    with (root / "tools/ci/unused_code.toml").open("rb") as file:
        reasons = tomllib.load(file)
    if reasons.keys() - {"vulture"}:
        raise ValueError("Only Vulture reports can have a reason.")
    definitions = {}
    for row in reasons.get("vulture", []):
        if row.keys() != {"Name", "File", "Class", "Reason", "Caller"} or not all(
            isinstance(value, str) and value.strip() for value in row.values()
        ):
            raise ValueError(f"Incomplete unused code entry: {row}")
        path = root / row["File"]
        name = row["Name"]
        if path not in definitions:
            definitions[path] = dict(assignments(path)) if path.is_file() else {}
        line = definitions[path].get(name)
        if line is None:
            yield f"{row['File']}: missing definition {name}"
        elif (path, line, name) not in reports:
            yield f"{row['File']}: Vulture no longer reports {name}"
