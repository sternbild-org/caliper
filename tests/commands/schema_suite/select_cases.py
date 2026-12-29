"""Rebuild the command fixtures from the pinned JSON Schema Test Suite archive."""

import hashlib
import json
import sys
import tarfile
from decimal import Decimal
from pathlib import Path

from jsonschema import Draft202012Validator

from tools.registry.registry_commands import SCHEMA_KEYWORDS, SUBSET

HERE = Path(__file__).resolve().parent
DATA = HERE / "fixtures"


def draft_2020(compatibility):
    """Apply the ordered constraints in validation/README.md, Compatibility matching."""
    applies = True
    for term in compatibility.split(",") if compatibility else ():
        version = int(term.lstrip("<="))
        if term.startswith("<="):
            applies = 2020 <= version
        elif term.startswith("="):
            applies = 2020 == version
        else:
            applies = 2020 >= version
        if 2020 <= version:
            break
    return applies


def encode(value):
    # A float round trip would turn three different bignum examples into one.
    if isinstance(value, Decimal):
        return str(value)
    if isinstance(value, list):
        return "[" + ", ".join(map(encode, value)) + "]"
    if isinstance(value, dict):
        return "{" + ", ".join(f"{json.dumps(k)}: {encode(v)}" for k, v in value.items()) + "}"
    return json.dumps(value)


def write_table(name, rows):
    text = ",\n".join(f"  {json.dumps(key)}: {encode(row)}" for key, row in rows.items())
    (DATA / name).write_text("{\n" + text + "\n}\n", encoding="utf-8", newline="\n")


def select(archive):
    pin = dict(line.split() for line in (DATA / "pin.txt").read_text().splitlines())
    if hashlib.sha256(archive.read_bytes()).hexdigest() != pin["sha256"]:
        raise SystemExit("The archive does not match pin.txt.")
    root = "JSON-Schema-Test-Suite-" + pin["commit"]
    prefix = root + "/validation/tests/"
    validator = Draft202012Validator(SUBSET)
    inside, outside = {}, {}
    with tarfile.open(archive) as suite:
        notice = suite.extractfile(root + "/LICENSE").read()
        for path in sorted(suite.getnames()):
            if not path.startswith(prefix) or not path.endswith(".json"):
                continue
            name = path.removeprefix(prefix)
            if name.startswith("proposals/"):
                continue  # Proposed keywords do not belong to a published draft.
            groups = json.loads(suite.extractfile(path).read(), parse_float=Decimal)["tests"]
            for index, group in enumerate(groups):
                if not draft_2020(group.get("compatibility")):
                    continue
                key = f"{name}#/tests/{index}"
                schema = group["schema"]
                # jsonschema recognizes integral floats such as 2.0, but not Decimal("2.0").
                # Use its native types for the form check and keep exact decimals for the file.
                error = next(validator.iter_errors(json.loads(encode(schema))), None)
                if error is None:
                    inside[key] = group
                else:
                    reason = error.message
                    if error.validator == "unevaluatedProperties":
                        reason = "unsupported keywords " + ", ".join(sorted(error.instance.keys() - SCHEMA_KEYWORDS))
                    outside[key] = {"cases": len(group["tests"]), "reason": f"{error.json_path}: {reason}",
                                    "schema": schema}
    (DATA / "LICENSE").write_bytes(notice)
    write_table("inside.json", inside)
    write_table("outside.json", outside)


if __name__ == "__main__":
    select(Path(sys.argv[1]))
