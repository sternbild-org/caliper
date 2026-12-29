"""Common files for the Python writer and the native session.

Run this file with --write DIR to create a fresh set, or --check DIR to
read another writer's set. Both modes use the same language-neutral cases.
"""

import argparse
import json
from pathlib import Path

import numpy as np
import pyarrow as pa
import pytest

from caliper.adapters._arrow import Evaluation, Recorder, Recording

FILES = Path(__file__).resolve().parents[3] / "tests/support/fixtures/arrow_recording"
CASES = json.loads((FILES / "cases.json").read_text(encoding="utf-8"))
SCHEMA = pa.schema(
    [
        ("step", pa.int64()),
        ("name", pa.string()),
        ("shape", pa.list_(pa.int64())),
        ("dtype", pa.string()),
        ("data", pa.large_binary()),
    ]
)


def _tensor(row):
    return np.frombuffer(bytes.fromhex(row["hex"]), row["dtype"]).reshape(row["shape"])


def _offsets(path):
    with path.open("rb") as stream:
        stream.seek(8)
        pa.ipc.read_message(stream)  # schema
        for _ in CASES["steps"]["batches"]:
            message = pa.ipc.read_message(stream)
            yield stream.tell(), message.body.size


def _write(folder):
    folder.mkdir(parents=True, exist_ok=True)
    for name, case in CASES.items():
        with Recorder(
            folder / f"{name}.arrow",
            run=case["run"],
            seed=case["seed"],
            capacity=len(case["batches"]),
        ) as writer:
            for batch in case["batches"]:
                rows = batch["rows"]
                tensors = {r["name"]: _tensor(r) for r in rows if "hex" in r}
                evaluations = []
                for row in rows:
                    if "json" in row:
                        desc = row["json"]
                        prefix = row["name"].removesuffix("request")
                        x = tensors.pop(prefix + "x")
                        outputs = {role: tensors.pop(prefix + role) for role in desc["roles"]}
                        evaluations.append(
                            Evaluation(desc["params"], x, desc["result"], outputs, desc["single"])
                        )
                writer.submit(batch["step"], tensors, evaluations)

    steps = folder / "steps.arrow"
    end, size = list(_offsets(steps))[-1]
    (folder / "interrupted.arrow").write_bytes(steps.read_bytes()[:end - size // 2])

    with pa.ipc.open_file(folder / "evaluation.arrow") as source:
        meta = {**source.schema.metadata, b"caliper:recording:version": b"1"}
        schema = source.schema.with_metadata(meta)
        options = pa.ipc.IpcWriteOptions(compression="zstd")
        with pa.ipc.new_file(folder / "unmarked.arrow", schema, options=options) as out:
            out.write_batch(source.get_batch(0).replace_schema_metadata(meta))


def _check_batch(values, expected):
    assert list(values) == [row["name"] for row in expected]
    for row in expected:
        value = values[row["name"]]
        if "json" in row:
            assert value.dtype == np.uint8 and value.ndim == 1
            assert json.loads(value.tobytes()) == row["json"]
        else:
            assert value.dtype.str == row["dtype"]
            assert list(value.shape) == row["shape"]
            assert value.tobytes().hex() == row["hex"]


def _check(folder):
    for name, case in CASES.items():
        path = folder / f"{name}.arrow"
        with pa.ipc.open_file(path) as file:
            assert file.schema == SCHEMA
            with path.open("rb") as stream:
                stream.seek(8)
                front = pa.ipc.read_schema(stream)
                assert front.equals(file.schema, check_metadata=True)
            assert file.schema.metadata == {
                b"caliper:recording:version": b"1-draft",
                b"run": case["run"].encode(),
                b"seed": b"" if case["seed"] is None else str(case["seed"]).encode(),
            }
        reader = Recording(path)
        for batches in (reader.steps(), reader.follow()):
            for (n, values), batch in zip(batches, case["batches"], strict=True):
                assert n == batch["step"]
                _check_batch(values, batch["rows"])
            assert (reader.run, reader.seed) == (case["run"], case["seed"])
        assert reader.end.closed

    partial = folder / "interrupted.arrow"
    data = partial.read_bytes()
    steps = folder / "steps.arrow"
    assert steps.read_bytes().startswith(data)
    (offset, _), (end, size) = list(_offsets(steps))[-2:]
    assert end - size < len(data) < end
    reader = Recording(partial)
    complete = CASES["steps"]["batches"][:-1]
    for (n, values), batch in zip(reader.follow(), complete, strict=True):
        assert n == batch["step"]
        _check_batch(values, batch["rows"])
    assert reader.end.step == complete[-1]["step"] and not reader.end.closed
    assert reader.end.offset == offset and reader.end.size == len(data)
    with pytest.raises(KeyError):
        reader.step(CASES["steps"]["batches"][-1]["step"])

    unknown = Recording(folder / "unmarked.arrow")
    for read in (unknown.steps, unknown.follow, unknown.names):
        with pytest.raises(ValueError, match="Unknown recording version"):
            list(read())


def test_shared_recordings(tmp_path):
    _check(FILES)
    _write(tmp_path)
    _check(tmp_path)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--write", type=Path)
    target.add_argument("--check", type=Path)
    args = parser.parse_args()
    if args.write:
        _write(args.write)
    _check(args.write or args.check)
