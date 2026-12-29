"""The optional recording format and the handoff from the session."""

import json
from threading import Event

import numpy as np
import pyarrow as pa
import pytest

import caliper
from caliper.adapters._arrow import Evaluation, Recorder, Recording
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
            b"caliper:recording:version": b"1-draft",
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
            with pytest.raises(ValueError, match="not open"):
                recorder.submit(2, {})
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


def test_sparse_steps_preserve_shapes_and_empty_steps(tmp_path):
    path = tmp_path / "sparse.arrow"
    with Recorder(path, run="sparse", seed=None, capacity=3) as recorder:
        recorder.submit(3, {"mask": np.array([True, False])})
        recorder.submit(8, {})
        recorder.submit(20, {"empty": np.empty((0, 2)), "scalar": np.array(1j)})
    reader = Recording(path)
    assert reader.names() == ["empty", "mask", "scalar"]
    assert reader.names(3) == ["mask"]
    assert reader.step(20)["empty"].shape == (0, 2)
    assert reader.step(20)["scalar"].shape == ()
    assert list(reader.steps(4, 20)) == [(8, {})]
    with pytest.raises(KeyError):
        reader.step(4)
    assert [n for n, _ in reader.follow()] == [3, 8, 20]
    assert reader.end.closed and reader.end.step == 20
    assert reader.run == "sparse" and reader.seed is None


def test_follow_resumes_inside_a_batch_and_detects_the_footer(tmp_path):
    path = tmp_path / "run.arrow"
    growing = tmp_path / "copy.arrow"
    with Recorder(path, run="live", seed=7, capacity=2) as recorder:
        recorder.submit(0, {"x": np.arange(4)})
        recorder.submit(1, {"x": np.arange(7)})
    reader = Recording(growing)
    data = path.read_bytes()
    full = Recording(path)
    assert [n for n, _ in full.follow()] == [0, 1]
    cut = full.end.offset - 1
    growing.write_bytes(data[:cut])
    assert [n for n, _ in reader.follow()] == [0]
    assert reader.end.offset < reader.end.size == cut
    assert not reader.end.closed
    assert reader.step(0)["x"].tolist() == list(range(4))
    with growing.open("ab") as file:
        file.write(data[cut : full.end.offset])
    assert [n for n, _ in reader.follow()] == [1]
    assert reader.end.offset == reader.end.size and not reader.end.closed
    with growing.open("ab") as file:
        file.write(data[full.end.offset :])
    assert list(reader.follow()) == []
    assert reader.end.closed


def test_unknown_recording_version_refuses_both_read_paths(tmp_path):
    path = tmp_path / "future.arrow"
    schema = pa.schema([], metadata={"caliper:recording:version": "future"})
    with pa.ipc.new_file(path, schema):
        pass
    reader = Recording(path)
    with pytest.raises(ValueError, match="future"):
        list(reader.steps())
    with pytest.raises(ValueError, match="future"):
        list(reader.follow())


def test_recording_example():
    # --8<-- [start:record]
    from pathlib import Path
    from tempfile import TemporaryDirectory

    import numpy as np

    from caliper.adapters._arrow import Recorder, Recording

    with TemporaryDirectory() as folder:
        path = Path(folder) / "loss.arrow"
        with Recorder(path, run="sample", seed=1, capacity=2) as writer:
            writer.submit(0, {"loss": np.float32(0.5)})
            writer.submit(1, {"loss": np.float32(0.25)})
        recording = Recording(path)
        assert recording.names(1) == ["loss"]
        assert recording.step(1)["loss"] == 0.25
    # --8<-- [end:record]
