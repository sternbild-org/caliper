"""Caliper Net metadata in shared examples, encoder output and decoder refusals."""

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
    codecs = {"cpp": [build / "encode_messages"], "js": ["node", script]}
    for language, command in codecs.items():
        subprocess.run([*command, folder / language], input=files, text=True, check=True, cwd=FIXTURES)
    return codecs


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


def refused_examples():
    """Change one field of each accepted frame and preserve its sections."""
    def frame(name):
        return wire.decode_frame((FIXTURES / f"{name}.bin").read_bytes())

    request = frame(wire.ViewRequest.TYPE.name.lower())
    del request.meta["data_view"]
    yield request, "data_view"

    views = frame("v3_2/views_timelines")
    # The timeline list starts with step and time. Keep only step.
    del views.meta["timelines"][1:]
    yield views, "timelines"

    transforms = frame("v3_2/scene_transforms")
    transforms.meta["paths"].clear()
    yield transforms, "paths"

    clear = frame("v3_2/scene_clear")
    clear.meta["parts"].clear()
    yield clear, "parts"

    classes = frame("v3_2/scene_classes")
    classes.meta["classes"][0]["color"].pop()
    yield classes, "color"


def test_message_fields(tmp_path, subtests):
    cases = {name: kind for name, kind in examples() if kind not in EXCLUDED}
    codecs = encode_messages(tmp_path, cases)
    schemas = registry.load_registry(ROOT, "messages")
    check_messages(schemas, tmp_path, cases)

    for frame, field in refused_examples():
        kind = wire.MsgType(frame.type).name.lower()
        with subtests.test(message=kind, field=field):
            data = wire.encode_frame(frame.type, frame.meta, frame.sections, flags=frame.flags, minor=frame.minor)
            with pytest.raises(wire.MessageError) as refusal:
                wire.decode(data)
            assert refusal.value.code == wire.ERR_BAD_REQUEST
            path = tmp_path / f"{kind}.bin"
            path.write_bytes(data)
            for command in codecs.values():
                subprocess.run([*command, "--reject"], input=f"{path}\n", text=True, check=True)

            fields = wire.decode_frame(data).meta
            fields.pop("sections", None)
            error = next(Draft202012Validator(schemas[kind]).iter_errors(fields), None)
            assert error is not None, f"{kind} schema accepted invalid {field}"
            assert field in error.path or field in error.message, (kind, field, error)
