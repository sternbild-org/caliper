"""Step records in an Arrow IPC file. Only this optional adapter imports PyArrow."""

from __future__ import annotations

import json
from concurrent.futures import ThreadPoolExecutor
from contextlib import AbstractContextManager
from dataclasses import dataclass
from operator import index
from queue import SimpleQueue
from threading import BoundedSemaphore

import numpy as np
import pyarrow as pa

_VERSION = b"1"
_FIELDS = pa.schema(
    [
        ("step", pa.int64()),
        ("name", pa.string()),
        ("shape", pa.list_(pa.int64())),
        ("dtype", pa.string()),
        ("data", pa.large_binary()),
    ]
)


@dataclass(frozen=True)
class Evaluation:
    """One accepted request, its unexpanded input and the named tensors of its reply."""

    params: dict
    x: np.ndarray
    result: dict
    outputs: dict[str, np.ndarray]
    single: bool = False


def _rows(step, tensors, evaluations):
    rows = []
    names = set()

    def add(name, value):
        if not isinstance(name, str) or not name or name in names:
            raise ValueError(
                f"Invalid or duplicate tensor name at step {step}: {name!r}"
            )
        names.add(name)
        array = np.asarray(value)
        if array.dtype.kind not in "biufc":
            raise TypeError(f"Unsupported dtype for {name}: {array.dtype}")
        rows.append(
            {
                "step": step,
                "name": name,
                "shape": array.shape,
                "dtype": array.dtype.str,
                "data": array.tobytes(),
            }
        )

    for name, value in tensors.items():
        add(name, value)
    for number, evaluation in enumerate(evaluations):
        prefix = f"eval.{number}."
        meta = {
            "params": evaluation.params,
            "result": evaluation.result,
            "single": evaluation.single,
            "roles": list(evaluation.outputs),
        }
        request = json.dumps(meta, separators=(",", ":"), allow_nan=False).encode()
        add(prefix + "request", np.frombuffer(request, np.uint8))
        add(prefix + "x", evaluation.x)
        for role, value in evaluation.outputs.items():
            add(prefix + role, value)
    return rows or [{"step": step}]


class Recorder(AbstractContextManager):
    """Copy host tensors on one producer thread and write them on a worker.

    Capacity counts steps, including the step on disk. A full queue refuses
    the new step immediately. Exit the context to drain all accepted steps
    and report a worker error even if the producer submits no more steps.
    """

    def __init__(self, path, *, run: str, seed: int | None, capacity: int):
        if capacity <= 0:
            raise ValueError("The recorder needs space for at least one step.")
        self._slots = BoundedSemaphore(index(capacity))
        self._pending = SimpleQueue()
        self._last = None
        self._closed = False
        self._path = path
        self._writer = None
        self._schema = _FIELDS.with_metadata(
            {
                "caliper.recording": _VERSION,
                "run": run,
                "seed": "" if seed is None else str(index(seed)),
            }
        )

    def __enter__(self):
        if self._writer is not None:
            raise ValueError("A recorder can only open once.")
        self._executor = ThreadPoolExecutor(
            max_workers=1, thread_name_prefix="Arrow recorder"
        )
        self._writer = self._executor.submit(self._write, self._path, self._schema)
        return self

    def _write(self, path, schema):
        options = pa.ipc.IpcWriteOptions(compression="zstd")
        with (
            open(path, "xb") as file,
            pa.ipc.new_file(file, schema, options=options) as writer,
        ):
            while (rows := self._pending.get()) is not None:
                writer.write_batch(pa.RecordBatch.from_pylist(rows, schema=schema))
                file.flush()
                del rows
                self._slots.release()

    def submit(self, step: int, tensors, evaluations=()):
        """Submit one whole step or raise an error. The caller can reuse the arrays on return."""
        if self._writer is None or self._closed:
            raise ValueError("The recording is not open.")
        if self._writer.done():
            self._writer.result()
        step = index(step)
        if self._last is not None and step <= self._last:
            raise ValueError(f"Step {step} must follow step {self._last}.")
        if not self._slots.acquire(blocking=False):
            raise BufferError(
                f"The recording queue is full. It did not accept step {step}."
            )
        try:
            self._pending.put(_rows(step, tensors, evaluations))
        except BaseException:
            self._slots.release()
            raise
        self._last = step

    def __exit__(self, exc_type, exc_value, traceback):
        self._closed = True
        self._pending.put(None)
        self._executor.shutdown()
        self._writer.result()
