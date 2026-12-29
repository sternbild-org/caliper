"""Caliper Net metadata in shared examples and the output of all three encoders."""

import json
import subprocess
from copy import deepcopy
from pathlib import Path

import pytest
from jsonschema import Draft202012Validator, ValidationError
from referencing import Resource

from caliper import _wire as wire
from tools.registry import registry

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "tests/support/fixtures/wire_v3"
HARNESS = ROOT / "tests/support/wire_messages"
# These two messages have no declaration yet.
EXCLUDED = {"welcome", "controls"}


def examples():
    for path in sorted(FIXTURES.rglob("*.bin")):
        name = path.relative_to(FIXTURES)
        if "invalid" in name.parts or name.stem == "unknown_type":
            continue
        frame = wire.decode_frame(path.read_bytes())
        yield name, wire.MsgType(frame.type).name.lower()


def encode_messages(folder, cases):
    """Use the same inputs and minor versions for the three typed encoders."""
    esbuild = ROOT / "node_modules/.bin/esbuild"
    if not esbuild.is_file():
        pytest.fail("Run `npm ci` at the repository root to install esbuild for the Caliper JS encoder.", pytrace=False)

    build = folder / "build"
    subprocess.run(["cmake", "-S", HARNESS, "-B", build, "-G", "Ninja"], check=True)
    subprocess.run(["cmake", "--build", build, "--target", "encode_messages"], check=True)
    script = build / "encode.mjs"
    subprocess.run([esbuild, HARNESS / "encode.ts", "--bundle",
                    "--platform=node", "--format=esm", f"--outfile={script}"], check=True)
    for name in cases:
        for language in ("cpp", "js", "py"):
            (folder / language / name.parent).mkdir(parents=True, exist_ok=True)
        data = (FIXTURES / name).read_bytes()
        encoded = wire.encode(wire.decode(data), minor=wire.decode_frame(data).minor)
        (folder / "py" / name).write_bytes(encoded)
    files = "".join(f"{path.as_posix()}\n" for path in cases)
    for command in ([build / "encode_messages", folder / "cpp"], ["node", script, folder / "js"]):
        subprocess.run(command, input=files, text=True, check=True, cwd=FIXTURES)


def encoder_validator(document):
    """Present encoders must name declared fields. Future peers can add fields."""
    def close_objects(resource):
        schema = resource.contents
        if isinstance(schema, dict) and "properties" in schema:
            schema.setdefault("additionalProperties", False)
        for child in resource.subresources():
            close_objects(child)

    schema = deepcopy(document)
    close_objects(Resource.from_contents(schema))
    return Draft202012Validator(schema)


def check_messages(schemas, folder, cases):
    assert set(schemas) == {kind.name.lower() for kind in wire.MsgType} - EXCLUDED
    assert set(cases.values()) == set(schemas)
    incoming = {kind: Draft202012Validator(schema) for kind, schema in schemas.items()}
    outgoing = {kind: encoder_validator(schema) for kind, schema in schemas.items()}
    for path in sorted(FIXTURES.rglob("*.json")):
        if "invalid" in path.relative_to(FIXTURES).parts:
            continue
        example = json.loads(path.read_text(encoding="utf-8"))
        # Some files contain lists of method arguments or refusals, outside the frame format.
        if isinstance(example, dict) and example.get("type_name") and example["type_name"] not in EXCLUDED:
            kind = example["type_name"]
            check_fields(incoming[kind], example["meta"], kind, path.name, "fixture")
    for name, kind in cases.items():
        for language in ("cpp", "js", "py"):
            frame = wire.decode_frame((folder / language / name).read_bytes())
            assert wire.MsgType(frame.type).name.lower() == kind, (name, language)
            check_fields(outgoing[kind], frame.meta, kind, name, language)


def check_fields(validator, meta, kind, name, language):
    # The frame owns the section descriptors.
    fields = dict(meta)
    fields.pop("sections", None)
    try:
        validator.validate(fields)
    except ValidationError as error:
        raise AssertionError(f"{kind} {name} ({language}) {error.json_path}: {error.message}") from error


def test_message_fields(tmp_path):
    cases = {name: kind for name, kind in examples() if kind not in EXCLUDED}
    encode_messages(tmp_path, cases)
    check_messages(registry.load_registry(ROOT, "messages"), tmp_path, cases)
