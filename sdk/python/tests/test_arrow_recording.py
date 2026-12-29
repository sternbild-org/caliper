"""The optional recording format and the handoff from the session."""

import json
from threading import Event

import numpy as np
import pyarrow as pa
import pytest

import caliper
from caliper.adapters._arrow import Evaluation, Recorder
from caliper.adapters._recording import record_step


def test_checkpoint_owns_the_input_options_and_outputs(tmp_path, monkeypatch):
    path = tmp_path / "run.arrow"
    x = np.arange(6, dtype=">i2").reshape(2, 3).T
    params = {"expand": {"occlude": {"size": 2}}}
    reply = np.array(0.5, np.float32)
    monkeypatch.setattr(caliper._CTL, "n", 9)
    with Recorder(path, run="first", seed=1, capacity=1) as recorder:
        record_step(recorder, {}, [Evaluation(params, x, {}, {"reply": reply})])
        x.fill(0)
        reply.fill(0)
        params.clear()
    with pa.ipc.open_file(path) as reader:
        assert reader.num_record_batches == 1
        assert reader.schema.metadata == {
            b"caliper.recording": b"1",
            b"run": b"first",
            b"seed": b"1",
        }
        request, inputs, outputs = reader.get_batch(0).to_pylist()
    assert request["step"] == 9
    assert json.loads(request["data"]) == {
        "params": {"expand": {"occlude": {"size": 2}}},
        "result": {},
        "single": False,
        "roles": ["reply"],
    }
    assert inputs["name"] == "eval.0.x"
    assert inputs["shape"] == [3, 2]
    assert np.frombuffer(inputs["data"], inputs["dtype"]).tolist() == [0, 3, 1, 4, 2, 5]
    assert outputs["shape"] == []
    assert outputs["data"] == np.float32(0.5).tobytes()


def test_busy_writer_refuses_the_whole_next_step(tmp_path, monkeypatch):
    # Hold the worker before it can release the only slot.
    release = Event()
    new_file = pa.ipc.new_file

    def held(*args, **kwargs):
        release.wait()
        return new_file(*args, **kwargs)

    monkeypatch.setattr(pa.ipc, "new_file", held)
    path = tmp_path / "run.arrow"
    with Recorder(path, run="busy", seed=None, capacity=1) as recorder:
        try:
            recorder.submit(0, {})
            with pytest.raises(BufferError, match="step 1"):
                recorder.submit(1, {"x": np.ones(1)})
        finally:
            release.set()
    with pa.ipc.open_file(path) as reader:
        assert reader.num_record_batches == 1
        assert reader.get_batch(0).column("step").to_pylist() == [0]


def test_worker_failure_reaches_the_owner_on_close(tmp_path):
    path = tmp_path / "existing.arrow"
    path.write_bytes(b"existing")
    with (
        pytest.raises(FileExistsError),
        Recorder(path, run="new", seed=None, capacity=1),
    ):
        pass
    assert path.read_bytes() == b"existing"
