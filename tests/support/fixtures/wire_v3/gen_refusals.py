"""Shared refusals of the codecs and producers, for generate.py.

Caliper Py declares each text. Caliper JS checks the cases without ``native``.
The native reader gives the same codes, and the same texts for its cases except
those that tests/commands/test_net_wire_32.cpp lists.

  refusals.json    a list of cases, each with a ``name``, the refused input and
                   the ``refusal``: the code of the refusal and its text. The
                   input is one of these:

                   ``frames``  messages of one connection, in order. The last one
                               is refused. Each has its ``type`` id, its ``meta``
                               and its ``sections``. A section has a ``name``, a
                               ``dtype``, a ``shape`` and the ``values`` of the
                               array, which is all zeros without them. ``pad`` is
                               the length of one more metadata text, ``pad``.
                               ``encoding`` is the encoding id of a section that
                               is not raw.
                   ``file``    a frame of the folder ``invalid``
                   ``hex``     the bytes of a frame
                   ``encode``  the fields of a message that the encoder refuses,
                               with the name of its type under ``type``
                   ``view``    the listed entry of a scene, with the data view
                               ``request`` that is refused for it

                   ``producer`` a valid PROGRAM frame with a new digest. The producer
                                checks the digest against the source after decode.

                   A case with ``native`` is for Caliper Py and C++ alone.

Where a text shows the refused value, the value is an integer or an empty list,
because the codecs write other values in the form of their own language.
"""
from __future__ import annotations

from types import SimpleNamespace

import numpy as np

from caliper import _wire as w

F32, I64, I32, U8, U16 = (int(t) for t in (w.DType.F32, w.DType.I64, w.DType.I32, w.DType.U8, w.DType.U16))
T = w.MsgType
_NUMPY = {F32: np.float32, I64: np.int64, I32: np.int32, U8: np.uint8, U16: np.uint16}
_SHA = "0" * 64

# A message that each reader accepts, for each type that a case changes.
_META = {
    T.HELLO: {"role": "viewer"},
    T.WELCOME: {"role": "hub"},
    T.ERROR: {"code": "limit"},
    w.Sessions.TYPE: w.Sessions([]).to_meta(),
    T.ATTACH: {"session": None},
    w.Views.TYPE: {"views": []},
    T.SUBSCRIBE: {"sub": 1, "view": "v", "request_id": 1},
    w.ViewRequest.TYPE: {"request_id": 1, "sub": 1, "view": "v", "data_view": {}},
    w.ViewReply.TYPE: {"request_id": 1, "sub": 1, "view": "v", "data_view": {}},
    T.SNAPSHOT: {"sub": 1, "view": "v", "seq": 1, "stamp_ns": 1, "kind": 1, "data_view": {}},
    T.SERIES: {"sub": 1, "view": "v", "start": 0, "total": 2, "stamp_ns": 1},
    T.EVENT: {"view": "v", "type": "select", "detail": {}},
    T.CONTROLS: {"run": {"state": "running"}, "params": [], "actions": []},
    T.CONTROL: {"request_id": 1, "op": "pause"},
    T.CONTROL_REPLY: {"request_id": 1, "op": "pause", "status": "ok"},
    T.SELECTION: {"space": "test", "items": []},
    T.SCENE_UPDATE: {"sub": 1, "view": "s", "seq": 1, "stamp_ns": 1, "path": "a", "part": "points"},
    T.SCENE_TRANSFORMS: {"sub": 1, "view": "s", "seq": 1, "stamp_ns": 1, "paths": ["a"]},
    T.SCENE_CLASSES: {"sub": 1, "view": "s", "seq": 1, "stamp_ns": 1, "classes": []},
    T.SCENE_CLEAR: {"sub": 1, "view": "s", "seq": 1, "stamp_ns": 1, "path": "a"},
    T.TEXT: {"sub": 1, "view": "log", "start": 0, "total": 1, "stamp_ns": 1},
    T.RECORDING_OPEN: {"request_id": 1, "recording": "r"},
    T.CURSOR: {"request_id": 1, "op": "pause"},
    T.TIME_STATE: {"session": "s", "generation": 1, "state": "following", "timeline": "step",
                   "ranges": {}, "live": True},
    T.PROGRAM: {"request_id": 1, "op": "set", "id": "p", "sha256": _SHA,
                "declaration": {"output": {"kind": "pixels", "width": 1, "height": 1}}},
    T.PROGRAM_STATE: {"programs": []},
    T.RESOURCE: {"program": "p", "resource": "r", "step": 1, "count": 1, "stride": 4},
}
_CLOUD = {"positions": (F32, [2, 3])}
_LINES = {"part": "lines", "mode": "segments"}


def _frame(type_, change=None, sections=None, omit=(), pad=0) -> dict:
    """One message: the accepted metadata of its type with ``change``, without the keys ``omit``."""
    meta = {k: v for k, v in {**_META[type_], **(change or {})}.items() if k not in omit}
    rows = [dict(zip(("name", "dtype", "shape", "values"), (name, *s)))
            for name, s in (sections or {}).items()]
    return {"type": int(type_), "meta": meta, "sections": rows, **({"pad": pad} if pad else {})}


def _wrong(prefix: str, type_, keys: dict, sections=None, **base) -> dict:
    """A case for each of ``keys``: the message of ``type_`` with only that key changed to a refused value."""
    return {f"{prefix} {key}": [_frame(type_, {**base, key: value}, sections)] for key, value in keys.items()}


def _frame_cases() -> dict:
    """Frames that are not well formed, or that the encoder refuses."""
    def raw(meta: bytes, sections: list[bytes] = ()) -> bytearray:
        head = w.HEADER_BYTES + 4 * len(sections) + len(meta)
        body = b"".join(sections)
        start = (head + 7) & ~7 if sections else head
        out = bytearray(start + len(body))
        w.HEADER.pack_into(out, 0, w.MAGIC, w.MAJOR, w.MINOR, int(T.SERIES), 0, len(out), len(meta), len(sections), 0)
        table = b"".join(len(s).to_bytes(4, "little") for s in sections)
        out[w.HEADER_BYTES:head] = table + meta
        out[start:] = body
        return out

    entry = b'{"dtype":5,"name":"a","shape":[8]}'
    table = raw(b"{}")
    w.HEADER.pack_into(table, 0, w.MAGIC, w.MAJOR, w.MINOR, int(T.SERIES), 0, len(table), 2, w.MAX_SECTIONS, 0)
    cases = {
        "a section descriptor that is a number": raw(b'{"sections":[1]}', [bytes(8)]),
        "two sections of one name": raw(b'{"sections":[' + entry + b"," + entry + b"]}", [bytes(8), bytes(8)]),
        "sections without a payload": raw(b'{"sections":[' + entry + b"]}"),
        "a section table past the end": table,
    }
    out = {name: {"hex": bytes(b).hex()} for name, b in cases.items()}
    out.update({f"the frame {name}": {"file": f"{name}.bin"} for name in (
        "short", "major_4", "header_only", "frame_too_big", "meta_too_big", "too_many_sections", "truncated",
        "layout_mismatch", "meta_not_object", "meta_too_deep", "sections_missing")})
    out["metadata over its limit"] = {"frames": [_frame(w.Sessions.TYPE, pad=w.MAX_META_BYTES)]}
    return out


def _session_cases() -> dict:
    snapshot = {"data": (F32, [1, 1])}
    series = {"values": (F32, [2])}
    audio = {"kind": int(w.Kind.AUDIO), "sample_rate": 8000}
    return {
        "an attach without a session": [_frame(T.ATTACH, omit=("session",))],
        "a view reply without an answer": [_frame(w.ViewReply.TYPE, omit=("data_view",))],
        "a message without a key": [_frame(T.SUBSCRIBE, omit=("sub",))],
        **_wrong("hello", T.HELLO, {"role": 0, "capabilities": 0, "software": 0, "session": 0}),
        **_wrong("welcome", T.WELCOME, {"role": 0, "session": 0}),
        **_wrong("error", T.ERROR, {"code": 0, "in_reply_to": -1}),
        **_wrong("session list", w.Sessions.TYPE, dict.fromkeys(_META[w.Sessions.TYPE], 0)),
        **_wrong("attach", T.ATTACH, {"session": 0}),
        **_wrong("views", w.Views.TYPE, {"views": 0, "session": 0, "timelines": 0}),
        **_wrong("subscribe", T.SUBSCRIBE, {"sub": -1, "view": 0, "max_rate": 0}),
        **_wrong("view request", w.ViewRequest.TYPE, {"view": 0, "data_view": 0}),
        **_wrong("view reply", w.ViewReply.TYPE, {"view": 0, "error": 0}),
        **_wrong("snapshot", T.SNAPSHOT, {"kind": [], "view": 0, "seq": -1, "colormap": [], "vmin": [], "vmax": [],
                                          "stats": 0, "axes": 0, "points_dims": 4}, snapshot),
        "a snapshot without data": [_frame(T.SNAPSHOT)],
        "an empty snapshot with a section": [_frame(T.SNAPSHOT, {"empty": True}, snapshot)],
        "an image of three channels": [_frame(T.SNAPSHOT, {"kind": int(w.Kind.IMAGE)}, {"data": (U8, [1, 1, 3])})],
        "points of four dimensions": [_frame(T.SNAPSHOT, {"kind": int(w.Kind.POINTS)}, {"data": (F32, [1, 4])})],
        "points with a short aux": [_frame(T.SNAPSHOT, {"kind": int(w.Kind.POINTS)},
                                           {"data": (F32, [2, 2]), "aux": (F32, [1])})],
        "a bar chart without bars": [_frame(T.SNAPSHOT, {"kind": int(w.Kind.BARS)}, {"data": (F32, [0])})],
        "bars with labels": [_frame(T.SNAPSHOT, {"kind": int(w.Kind.BARS), "labels": 0}, {"data": (F32, [2])})],
        "audio at a low rate": [_frame(T.SNAPSHOT, {**audio, "sample_rate": 1}, snapshot)],
        "audio with one statistic": [_frame(T.SNAPSHOT, {**audio, "stats": [0]}, snapshot)],
        "a series without values": [_frame(T.SERIES)],
        "a series past its total": [_frame(T.SERIES, {"start": 1}, series)],
        "a series with indices alone": [_frame(T.SERIES, {}, {**series, "indices": (I64, [2])})],
        **_wrong("series", T.SERIES, {"view": 0, "decimated": 0}, series),
        **_wrong("event", T.EVENT, {"view": 0, "detail": 0}),
        "an event with a negative index": [_frame(T.EVENT, {"detail": {"indices": [-1]}})],
    }


def _control_cases() -> dict:
    result = {"trace": 1}
    request = {"version": 1, "method": "trace.status", "params": {}}
    return {
        **_wrong("controls", T.CONTROLS, {"run": 0, "params": 0, "actions": 0, "interventions": 0, "control": 0}),
        **_wrong("control", T.CONTROL, {"request_id": -1, "op": 0, "name": 0}),
        **_wrong("control set", T.CONTROL, {"value": []}, op="set", name="lr"),
        **_wrong("control step", T.CONTROL, {"count": 0}, op="step"),
        **_wrong("control interpret", T.CONTROL, {"interpretation": 0}, op="interpret"),
        "a set without a name": [_frame(T.CONTROL, {"op": "set", "value": 1})],
        "a pause with an interpretation": [_frame(T.CONTROL, {"interpretation": request})],
        **_wrong("control_reply", T.CONTROL_REPLY, {"request_id": -1, "op": 0, "status": 0, "error": 0, "name": 0,
                                                    "value": [], "message": 0}),
        "a queued pause reply": [_frame(T.CONTROL_REPLY, {"status": "queued"})],
        "an error reply without an error": [_frame(T.CONTROL_REPLY, {"status": "error"})],
        "a pause reply with a result": [_frame(T.CONTROL_REPLY, {"result": result})],
        "an interpretation reply without a result": [_frame(T.CONTROL_REPLY, {"op": "interpret"})],
        "an encoded pause with an interpretation": {
            "encode": {"type": "control", "request_id": 1, "op": "pause", "interpretation": request}},
        "an encoded interpretation that is a number": {
            "encode": {"type": "control", "request_id": 1, "op": "interpret", "interpretation": 0}},
        "an encoded pause reply with a result": {
            "encode": {"type": "control_reply", "request_id": 1, "op": "pause", "status": "ok", "result": result}},
        "an encoded interpretation result that is a number": {
            "encode": {"type": "control_reply", "request_id": 1, "op": "interpret", "status": "ok", "result": 0}},
        **_wrong("selection", T.SELECTION, {"space": 0, "items": 0, "view": 0, "truncated": 0, "details": 0,
                                            "details_error": 0}),
    }


def _native_cases() -> dict:
    """Refusals that Caliper Py and the native reader state, and Caliper JS does not."""
    encoded = _frame(T.SNAPSHOT, {"kind": int(w.Kind.AUDIO), "sample_rate": 8000}, {"data": (F32, [1, 1])})
    encoded["sections"][0]["encoding"] = int(w.Encoding.ARROW_IPC)
    given = {
        "a producer without a session": [_frame(T.HELLO, {"role": "producer"})],
        "an event with items alone": [_frame(T.EVENT, {"detail": {"items": [1]}})],
        "a pause with an input": [_frame(T.CONTROL, sections={"input": (F32, [1])})],
        "audio that is not raw": [encoded],
    }
    return {name: {"native": True, "frames": frames} for name, frames in given.items()}


def _scene_cases() -> dict:
    def update(change: dict, sections: dict | None = None) -> list:
        return [_frame(T.SCENE_UPDATE, change, sections)]

    def lines(change: dict, sections: dict) -> list:
        return update({**_LINES, **change}, {**_CLOUD, **sections})

    points, items = w.MAX_BATCH_POINTS, w.MAX_BATCH_ITEMS
    camera = {"part": "camera", "fx": 1, "fy": 1, "cx": 0, "cy": 0, "width": 1, "height": 1}
    image = {"pixels": (U8, [1, 1, 4])}
    triangle = {"positions": (F32, [3, 3])}
    strips = {"mode": "strips"}
    edges = {"mode": "edges"}
    edge = {"indices": (I32, [1, 2])}
    piece = {"program": "scene.1", "piece": {"name": "points", "version": 1}, "resources": {"positions": 1},
             "arrays": ["positions"]}
    return {
        **_wrong("scene_update", T.SCENE_UPDATE, {
            "sub": -1, "view": 0, "seq": -1, "path": 0, "part": 0, "static": 0, "cursor": -1, "axes": 0,
            "items": 0, "split": 0, "color": 0, "radius": 0, "labels": 0, "stats": 0,
            "vmin": [], "vmax": []}, _CLOUD),
        **_wrong("scene_update", T.SCENE_UPDATE, {"mode": 0, "color_per": 0}, _CLOUD, part="lines"),
        **_wrong("image", T.SCENE_UPDATE, {"form": 0, "opacity": 2, "scale": 0, "cloud": 0, "format": 0},
                 image, part="image"),
        **_wrong("camera", T.SCENE_UPDATE, {"fx": 0, "cx": [], "cy": [], "width": 0, "height": 0,
                                            "convention": 0, "plane_distance": 0}, **camera),
        "a point part without positions": update({}),
        "positions of the wrong type": update({}, {"positions": (I32, [3])}),
        "colors with values": update({}, {**_CLOUD, "colors": (U8, [2, 4]), "values": (F32, [2])}),
        "two labels for three points": update({"labels": ["a", "b"]}, triangle),
        "too many points": update({}, {"positions": (F32, [points + 1, 2])}),
        "a line part without a mode": update({"part": "lines"}, _CLOUD),
        "segments with indices": lines({}, edge),
        "an odd number of segment vertices": update(_LINES, triangle),
        "segments with strip lengths": lines({}, {"strip_lengths": (I32, [1])}),
        "segments with a color for each strip": lines({"color_per": "strip"}, {}),
        "strips without lengths": lines(strips, {}),
        "too many strips": lines(strips, {"strip_lengths": (I32, [items + 1])}),
        "a strip of no vertices": lines(strips, {"strip_lengths": (I32, [2], [2, 0])}),
        "strip lengths of another sum": lines(strips, {"strip_lengths": (I32, [1], [3])}),
        "strips with a color for each edge": lines({**strips, "color_per": "edge"}, {"strip_lengths": (I32, [1], [2])}),
        "edges with strip lengths": lines(edges, {**edge, "strip_lengths": (I32, [1])}),
        "edges without indices": lines(edges, {}),
        "too many edges": lines(edges, {"indices": (I32, [points + 1, 2])}),
        "edges with a color for each strip": lines({**edges, "color_per": "strip"}, edge),
        "too many triangles": update({"part": "mesh"}, {**triangle, "indices": (I32, [points + 1, 3])}),
        "a mesh of four vertices": update({"part": "mesh"}, {"positions": (F32, [4, 3])}),
        "a mesh with uvs alone": update({"part": "mesh"}, {**triangle, "uvs": (F32, [3, 2])}),
        "a mesh with uvs and colors": update({"part": "mesh"}, {
            **triangle, "uvs": (F32, [3, 2]), "texture": (U8, [1, 1, 4]), "colors": (U8, [3, 4])}),
        "a flat box with a rotation": update({"part": "boxes"}, {
            "centers": (F32, [1, 2]), "half_sizes": (F32, [1, 2]), "rotations": (F32, [1, 4])}),
        "an image without a form": update({"part": "image"}, image),
        "an encoded image over its limit": update({"part": "image", "form": "encoded", "format": "png"},
                                                  {"pixels": (U8, [w.MAX_ENCODED_BYTES + 1])}),
        "an encoded image without a format": update({"part": "image", "form": "encoded"}, {"pixels": (U8, [1])}),
        "a camera without a focal length": [_frame(T.SCENE_UPDATE, camera, omit=("fx",))],
        **_wrong("piece form", T.SCENE_UPDATE, {"program": 0, "piece": 0, "resources": 0, "arrays": 0}, **piece),
        "a piece form that is split": update({**piece, "split": {}}),
        "a piece form with a section": update(piece, _CLOUD),
        "a point part of another piece": update({**piece, "piece": {"name": "path", "version": 1}}),
        "a color image of the depth piece": update({**piece, "part": "image", "form": "color",
                                                    "piece": {"name": "depth", "version": 1},
                                                    "resources": {"pixels": 1}, "arrays": ["pixels"]}),
        "a static part with a stamp": update({"static": True}, {**_CLOUD, "stamp": (I64, [1])}),
        "a part of an unknown name": update({"part": "voxels"}, _CLOUD),
        "transforms without matrices": [_frame(T.SCENE_TRANSFORMS)],
        "transforms of one entity twice": [_frame(T.SCENE_TRANSFORMS, {"paths": ["a", "a"]}, {
            "matrices": (F32, [2, 16])})],
        "transforms with two forms of stamps": [_frame(T.SCENE_TRANSFORMS, {}, {
            "matrices": (F32, [1, 16]), "stamp": (I64, [1]), "stamps": (I64, [1, 1])})],
        "classes out of order": [_frame(T.SCENE_CLASSES, {"classes": [
            {"id": i, "label": "c", "color": [0, 0, 0, 0]} for i in (2, 1)]})],
        **_wrong("scene_clear", T.SCENE_CLEAR, {"path": 0, "recursive": 0, "parts": 0, "reset": 0}),
        "a reset of an entity": [_frame(T.SCENE_CLEAR, {"reset": True})],
        "a scene view with its own default": {
            "view": {"id": 1, "name": "s", "kind": int(w.Kind.SCENE), "sources": [], "default": {"budget": {}}},
            "request": None},
        "a scene view with a request": {
            "view": {"id": 1, "name": "s", "kind": int(w.Kind.SCENE), "sources": []}, "request": {"budget": {}}},
    }


def _split_cases() -> dict:
    def piece(number: int, first: dict, sections: dict, change: dict | None = None, **split) -> dict:
        key = {"update": 1, "pieces": 2, "piece": number, "first": first, **split}
        if number == 0:
            key.setdefault("rows", {"positions": 4})
        return _frame(T.SCENE_UPDATE, {**(change or {}), "split": key}, sections)

    first, rows = {"positions": 0}, {"positions": 4}
    head = piece(0, first, _CLOUD)
    whole = {"update": 1, "pieces": 2, "piece": 0, "first": first, "rows": rows}
    out = {f"split {key}": [_frame(T.SCENE_UPDATE, {"split": {**whole, key: value}}, _CLOUD)]
           for key, value in {"update": -1, "pieces": 1, "piece": 2, "first": 0, "rows": 0}.items()}
    out.update({
        "a later piece with rows": [piece(1, first, _CLOUD, rows=rows)],
        "a piece of an encoded array": [_frame(T.SCENE_UPDATE, {"split": whole}, {"positions": (F32, [])})],
        "a split that names another array": [piece(0, first, _CLOUD, rows={**rows, "x": 1})],
        "a first piece past its rows": [piece(0, first, _CLOUD, rows={"positions": 1})],
        "a piece of another sequence": [head, piece(1, {"positions": 2}, _CLOUD, {"seq": 2})],
        "a piece that comes twice": [piece(0, first, _CLOUD, pieces=3), piece(1, {"positions": 2}, _CLOUD, pieces=3),
                                     piece(1, {"positions": 2}, _CLOUD, pieces=3)],
        "a piece of an array without rows": [head, piece(1, {"colors": 0}, {"colors": (U8, [2, 4])})],
        "a piece of an unknown type": [_frame(T.SCENE_UPDATE, {"split": whole}, {"positions": (99, [2, 0])})],
        "a split update over its limit": [piece(0, first, _CLOUD, rows={"positions": w.MAX_UPDATE_BYTES})],
        "pieces of two shapes": [head, piece(1, {"positions": 2}, {"positions": (F32, [2, 2])})],
        "a piece past the rows": [head, piece(1, {"positions": 3}, _CLOUD)],
        "two pieces of the same rows": [head, piece(1, {"positions": 1}, _CLOUD)],
        "pieces that end early": [head, piece(1, {"positions": 2}, {"positions": (F32, [1, 3])})],
    })
    return out


def _text_cases() -> dict:
    lines = {"text": (U8, [2]), "offsets": (I32, [2], [0, 2]), "levels": (U8, [1])}

    def text(change: dict | None = None, **sections) -> list:
        return [_frame(T.TEXT, change, {k: v for k, v in {**lines, **sections}.items() if v})]

    two = {"offsets": (I32, [3], [0, 3, 2]), "levels": (U8, [2])}
    line = w._wire_recordings.TEXT_LINE_MAX
    most = w._wire_recordings.TEXT_MAX_LINES
    return {
        "a text without its bytes": text(text=None),
        "a text without offsets": text(offsets=None),
        "a text without levels": text(levels=None),
        "a text of too many lines": text(offsets=(I32, [most + 2]), levels=(U8, [most + 1])),
        "a text past its total": text({"start": 1}),
        "offsets that end early": text(offsets=(I32, [2], [0, 1])),
        "offsets that decrease": text({"total": 2}, **two),
        "a line over its limit": text(text=(U8, [line + 1]), offsets=(I32, [2], [0, line + 1])),
        "an unknown level": text(levels=(U8, [1], [9])),
        "a line that is not UTF-8": text(text=(U8, [2], [255, 255])),
        **_wrong("text", T.TEXT, {"view": 0}, lines),
        **_wrong("recording_open", T.RECORDING_OPEN, {"recording": 0}),
        **_wrong("cursor", T.CURSOR, {"op": 0}),
        "a seek without a timeline": [_frame(T.CURSOR, {"op": "seek"})],
        "a seek with a number for its timeline": [_frame(T.CURSOR, {"op": "seek", "timeline": 0})],
        "a seek to a number": [_frame(T.CURSOR, {"op": "seek", "timeline": "step", "value": 0})],
        "a step of zero": [_frame(T.CURSOR, {"op": "step", "timeline": "step", "count": 0})],
        **_wrong("play", T.CURSOR, {"speed": 0, "pace": 0, "loop": 0}, op="play", timeline="step"),
        **_wrong("time_state", T.TIME_STATE, {"session": 0, "state": 0, "timeline": 0, "cursor": 0, "speed": 0,
                                              "pace": 0, "loop": 0, "ranges": 0, "live": 0}),
        "a paused time state without a cursor": [_frame(T.TIME_STATE, {"state": "paused"})],
    }


def _program_cases() -> dict:
    source = {"wgsl": (U8, [1], [32])}
    piece = {"piece": {"name": "path", "version": 1, "hash": "sha256:" + _SHA}, "manifest": {}}
    pixels = _META[T.PROGRAM]["declaration"]["output"]
    geometry = {"kind": "geometry", "part": "points", "max_count": 1, "arrays": ["positions"]}

    def declared(change: dict) -> list:
        return [_frame(T.PROGRAM, {"declaration": {"output": pixels, **change}}, source)]

    def output(base: dict, key: str, value) -> list:
        return declared({"output": {**base, key: value}})

    def instance(change: dict, sections: dict | None = None) -> list:
        return [_frame(T.PROGRAM, {**piece, **change}, sections, omit=("declaration", "sha256"))]

    limits = {f"program limit {key}": declared({"limits": {key: 0}}) for key in ("time_ms", "memory_mb", "every")}
    return {
        **_wrong("program", T.PROGRAM, {"op": 0, "id": 0, "declaration": 0, "scene": 0, "sha256": 0}, source),
        **{f"program {key}": declared({key: 0}) for key in ("output", "inputs", "limits", "workgroups", "entry",
                                                            "params", "builtin")},
        **limits,
        **{f"program pixels {key}": output(pixels, key, 0) for key in ("kind", "width", "format")},
        **{f"program geometry {key}": output(geometry, key, 0) for key in ("part", "max_count", "arrays", "entity")},
        "a program output without a kind": declared({"output": {}}),
        "a geometry program without a scene name": [
            _frame(T.PROGRAM, {"declaration": {"output": geometry}, "scene": 0}, source)],
        "a tensor program of no shape": declared({"output": {"kind": "tensor", "shape": 0}}),
        "a tensor program with a width": declared({"output": {"kind": "tensor", "shape": [1], "width": 1}}),
        "a program without a source": [_frame(T.PROGRAM)],
        "a program with an empty source": [_frame(T.PROGRAM, {}, {"wgsl": (U8, [0])})],
        "a program source that is not UTF-8": [_frame(T.PROGRAM, {}, {"wgsl": (U8, [1], [255])})],
        "a params change with a declaration": [_frame(T.PROGRAM, {"op": "params", "params": {"a": 1}})],
        "a params change with a section": [_frame(T.PROGRAM, {"op": "params", "params": {"a": 1}}, source,
                                                  omit=("declaration",))],
        "a params change without values": [_frame(T.PROGRAM, {"op": "params", "params": 0}, omit=("declaration",))],
        "a piece with a declaration": [_frame(T.PROGRAM, piece)],
        **{f"piece {key}": instance({key: 0}) for key in ("piece", "manifest", "bind", "params", "panel", "segments")},
        "a piece without a source": instance({}),
        "a piece with an empty source": instance({}, {"derive": (U8, [0])}),
        "a piece with a source of numbers": instance({}, {"derive": (F32, [1])}),
        "a piece source that is not UTF-8": instance({}, {"derive": (U8, [1], [255])}),
        **_wrong("program_state", T.PROGRAM_STATE, {"programs": 0, "step": -1, "step_ms": -1}),
    }


def _resource_cases() -> dict:
    word = {"resource": (U8, [4])}

    def resource(change: dict, sections: dict | None = word, omit=()) -> dict:
        return _frame(T.RESOURCE, change, sections, omit)

    def part(number: int, first: int, rows: int, parts: int = 3, **change) -> dict:
        return resource({"count": 4, **change, "split": {"version": 1, "part": number, "parts": parts, "first": first}},
                        {"resource": (U8, [4 * rows])})

    split = {"version": 1, "part": 0, "parts": 2, "first": 0}
    texture = {"width": 1, "height": 1}
    head = part(0, 0, 1)
    buffer, over = w._wire_programs.RESOURCE_VERSION_MAX_BYTES, w._wire_programs.RESOURCE_MAX_BYTES
    return {
        **_wrong("resource", T.RESOURCE, {"program": 0, "resource": 0, "step": -1, "count": -1, "stride": 0,
                                          "width": 0, "height": 0, "format": 0, "element": 0, "elements": -1,
                                          "split": 0}, word),
        **{f"resource split {key}": [resource({"split": {**split, key: value}})]
           for key, value in {"version": -1, "parts": 1, "part": 2, "first": -1}.items()},
        "a texture without a height": [resource({"width": 1})],
        "a buffer with a format": [resource({"format": "r8unorm"})],
        "a texture of two words": [resource({**texture, "count": 2})],
        "a texture of narrow elements": [resource({**texture, "element": "u8", "elements": 4})],
        "a narrow buffer without a count": [resource({"element": "u8"})],
        "a narrow buffer of two words": [resource({"element": "u8", "elements": 4, "count": 2})],
        "a resource over its limit": [resource({"count": over // 4 + 1})],
        "a resource in parts over its limit": [resource({"count": buffer // 4 + 1, "split": split})],
        "a resource without its bytes": [resource({}, None)],
        "a resource of a wrong length": [resource({"count": 2})],
        "a first part that starts late": [part(0, 1, 1)],
        "a part past the count": [part(1, 4, 1)],
        "a part of half an element": [resource({"count": 4, "split": {**split, "part": 1, "first": 1}},
                                               {"resource": (U8, [2])})],
        "a part of another step": [head, part(1, 1, 1, step=2)],
        "a part out of order": [head, part(2, 2, 2)],
        "a last part that ends early": [part(0, 0, 1, parts=2), part(1, 1, 1, parts=2)],
        "a middle part that ends at the count": [head, part(1, 1, 3)],
    }


def _section(row: dict) -> w.Section:
    """A section of a case: its values, or zeros. A type that numpy does not name carries no bytes."""
    if row["dtype"] not in _NUMPY:
        return w.Section(row["name"], row["dtype"], tuple(row["shape"]), b"")
    values = row.get("values")
    kind = _NUMPY[row["dtype"]]
    array = np.zeros(row["shape"], kind) if values is None else np.array(values, kind).reshape(row["shape"])
    encoding = row.get("encoding", w.Encoding.RAW)
    return w.Section(row["name"], row["dtype"], tuple(row["shape"]), array.tobytes(), encoding)


def read(case: dict, files: dict[str, bytes]) -> None:
    """Give the input of ``case`` to the codec, which raises WireError or MessageError for it."""
    if "encode" in case:
        fields = {k: v for k, v in case["encode"].items() if k != "type"}
        w.encode({"control": w.Control, "control_reply": w.ControlReply}[case["encode"]["type"]](**fields))
    elif "view" in case:
        w.resolve_data_view(case["view"], case["request"])
    elif "file" in case:
        w.decode(files[f"invalid/{case['file']}"])
    elif "hex" in case:
        w.decode(bytes.fromhex(case["hex"]))
    else:
        joined = {int(T.SCENE_UPDATE): w.SplitUpdates(), int(T.RESOURCE): w.SplitResources()}
        for row in case["frames"]:
            meta = {**row["meta"], **({"pad": "x" * row["pad"]} if "pad" in row else {})}
            message = w.decode(w.encode_frame(row["type"], meta, [_section(s) for s in row["sections"]]))
            if getattr(message, "split", None) is not None:
                joined[row["type"]].add(message)


def _program_digest(files: dict[str, bytes]) -> dict:
    """Caliper C++ checks the same PROGRAM reply in test_wire_posix.cpp."""
    from caliper import _net_programs as programs

    frame = "v3_2/program_set_pixels.bin"
    message = w.decode(files[frame])
    message.sha256 = _SHA
    replies = []
    link = SimpleNamespace(caps={w.CAP_PROGRAMS}, queue=replies.append)
    port = programs.ProgramsPort(SimpleNamespace(may_control=lambda peer: True))
    programs.enable()
    try:
        port.on_program(link, message)
    finally:
        port.close()
        programs.disable()
    error, = replies
    if not isinstance(error, w.Error) or error.code != w.ERR_BAD_REQUEST or error.request_id != message.request_id:
        raise AssertionError("expected the refusal of a PROGRAM with the wrong digest")
    return {"name": "a program with the wrong source digest", "native": True,
            "producer": {"file": frame, "sha256": _SHA}, "refusal": f"{error.code}: {error.message}"}


def cases(files: dict[str, bytes]) -> list:
    """Every case with the refusal that Caliper Py states for it. ``files`` holds the frames of ``invalid``."""
    out = []
    for group in (_frame_cases, _session_cases, _control_cases, _native_cases, _scene_cases, _split_cases, _text_cases,
                  _program_cases, _resource_cases):
        for name, given in group().items():
            case = {"name": name, **(given if isinstance(given, dict) else {"frames": given})}
            try:
                read(case, files)
            except (w.WireError, w.MessageError) as e:
                out.append({**case, "refusal": str(e)})
            else:
                raise AssertionError(f"the codec accepts the case {name!r}")
    out.append(_program_digest(files))
    return out
