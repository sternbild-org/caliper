"""Compare the metadata that Caliper Py sends with its packaged JSON Schema.

Each case uses a golden frame or an independent example for optional fields.
The frame codec owns section descriptors, outside the message declarations.
"""

import json
from copy import deepcopy
from importlib.resources import files
from pathlib import Path

from jsonschema import Draft202012Validator
from referencing import Resource

from caliper import _net_ring, _programs
from caliper import _wire as wire

FIXTURES = Path(__file__).resolve().parents[3] / "tests/support/fixtures/wire_v3"


def optional_fields():
    """Exercise fields that the golden frames omit, with the original payloads."""
    def frame(name, **changes):
        example = wire.decode_frame((FIXTURES / f"{name}.bin").read_bytes())
        example.meta.update(changes)
        return example

    key = wire.Sessions.TYPE.name.lower()
    runs = frame(key)
    runs.meta[key][1].update(end="completed", capabilities=[wire.CAP_AUDIO])
    yield runs
    yield frame("error", session=runs.meta[key][0]["id"])

    audio = frame("v3_2/audio_snapshot")
    dims = [{"name": name, "size": size} for name, size in zip(("frame", "channel"), audio.sections[0].shape, strict=True)]
    yield frame("views", views=[{"id": 1, "name": audio.meta["view"], "kind": audio.meta["kind"],
                                 "sample_rate": audio.meta["sample_rate"],
                                 "sources": [{"name": "samples", "dtype": "f32", "dims": dims}]}])

    view = frame("views").meta["views"][0]
    tiled = wire.resolve_data_view(view, {"index": {}, "tile": "head"})
    yield frame("subscribe", data_view=tiled)
    scene = frame("v3_2/views_scene").meta["views"][0]
    yield frame("subscribe", view=scene["name"], data_view=wire.resolve_data_view(scene, None))
    yield frame("event", data_view=tiled)
    yield frame("snapshot", tile=wire.payload_layout(view, tiled)["tile"],
                cadence=_programs._views_status(_net_ring.NetRing(), floor=False))
    yield frame("v3_1/selection_clear", truncated=True, details_error="Unavailable")
    yield frame("v3_1/control_pause", op="interpret",
                interpretation={"version": 1, "method": "trace.status", "params": {}})
    yield frame("v3_1/control_reply_done", op="interpret", result={})

    state = frame("v3_2/time_state_paused")
    state.meta["loop"] = state.meta["ranges"][state.meta["timeline"]]
    yield state
    cursor = state.meta["generation"]
    yield frame("v3_2/scene_classes", cursor=cursor, state=True)
    yield frame("v3_2/scene_clear", cursor=cursor, static=True)
    yield frame("v3_2/scene_transforms", cursor=cursor)
    yield frame("v3_2/scene_update_points", cursor=cursor, items="test", axes=frame("snapshot_points").meta["axes"])
    program = frame("v3_2/program_set_piece")
    program.meta["piece"]["from"] = "library"
    yield program


def examples():
    for path in sorted(FIXTURES.rglob("*.bin")):
        name = path.relative_to(FIXTURES)
        if "invalid" in name.parts or name.stem == "unknown_type":
            continue
        frame = wire.decode_frame(path.read_bytes())
        # These messages have no shared declaration.
        if frame.type not in (wire.MsgType.WELCOME, wire.MsgType.CONTROLS):
            yield str(name), frame
    for frame in optional_fields():
        yield f"optional {wire.MsgType(frame.type).name}", frame


def test_encoder_fields_match_the_packaged_schema(subtests):
    document = json.loads(files("caliper").joinpath("_wire_messages.gen.json").read_text(encoding="utf-8"))
    Draft202012Validator.check_schema(document)
    # A newer peer can add keys. The local encoder must use declared names even for optional fields.
    outgoing = deepcopy(document)

    def close_records(resource):
        schema = resource.contents
        if isinstance(schema, dict) and "properties" in schema:
            schema.setdefault("additionalProperties", False)
        for child in resource.subresources():
            close_records(child)

    close_records(Resource.from_contents(outgoing))
    observed = {}
    for name, frame in examples():
        kind = wire.MsgType(frame.type).name
        with subtests.test(message=kind, example=name):
            ref = {"$ref": f"#/$defs/{kind}"}
            expected = dict(frame.meta)
            expected.pop("sections", None)
            Draft202012Validator(document | ref).validate(expected)
            data = wire.encode_frame(frame.type, expected, frame.sections, minor=frame.minor)
            sent = wire.decode_frame(wire.encode(wire.decode(data), minor=frame.minor))
            assert sent.type == frame.type
            sent.meta.pop("sections", None)
            Draft202012Validator(outgoing | ref).validate(sent.meta)
            if name == "ping_future.bin":
                del expected["future_key"]
            assert sent.meta == expected
            observed.setdefault(kind, set()).update(sent.meta)

    definitions = document["$defs"]
    assert observed.keys() == {key for key in definitions if key.isupper()}
    for kind, keys in observed.items():
        schema = definitions[kind]
        if "$ref" in schema:
            schema = definitions[schema["$ref"].removeprefix("#/$defs/")]
        assert keys == schema["properties"].keys(), kind
