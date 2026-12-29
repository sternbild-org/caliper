"""Step records in an Arrow IPC file. Only this optional adapter imports PyArrow."""

from __future__ import annotations

import json
from concurrent.futures import ThreadPoolExecutor
from contextlib import AbstractContextManager
from dataclasses import dataclass
from io import FileIO
from operator import index
from queue import SimpleQueue
from threading import BoundedSemaphore

import numpy as np
import pyarrow as pa

_VERSION = b"1-draft"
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

    Capacity counts steps, including the step on disk. A full queue stops
    capture immediately. The worker drains accepted steps. Context exit
    waits for the worker and reports any write error.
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
                "caliper:recording:version": _VERSION,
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
            self._stop()
            raise BufferError(
                f"The recording queue is full. Capture stopped before step {step}."
            )
        try:
            self._pending.put(_rows(step, tensors, evaluations))
        except BaseException:
            self._slots.release()
            raise
        self._last = step

    def _stop(self):
        if not self._closed:
            self._closed = True
            self._pending.put(None)

    def __exit__(self, exc_type, exc_value, traceback):
        self._stop()
        self._executor.shutdown()
        self._writer.result()


@dataclass(frozen=True)
class End:
    """Last complete step, its end offset, observed file size and footer status."""

    step: int | None
    offset: int
    size: int
    closed: bool


_MAGIC = b"ARROW1"
_PREFIX = _MAGIC + b"\0\0"


class _Source(FileIO):
    """Read only the bytes present when this scan starts."""

    def __init__(self, path):
        super().__init__(path, "rb")
        self.size = self.seek(0, 2)
        self.seek(0)

    def message(self):
        self.short = False
        try:
            return pa.ipc.read_message(self)
        except EOFError:
            # Arrow also uses EOF for the end marker before the footer.
            return None
        except (OSError, pa.ArrowInvalid):
            if not self.short:
                raise
            return None

    def read(self, size=-1):
        remaining = self.size - self.tell()
        data = super().read(remaining if size < 0 else min(size, remaining))
        self.short = len(data) < size
        return data

    def indexed(self, options=None):
        if self.size <= len(_PREFIX):
            return None
        self.seek(self.size - len(_MAGIC))
        if self.read() != _MAGIC:
            return None
        self.seek(0)
        try:
            return pa.ipc.open_file(self, options=options)
        except pa.ArrowInvalid:
            # A partial body can itself end with the magic bytes.
            return None


def _metadata(schema):
    meta = schema.metadata or {}
    version = meta.get(b"caliper:recording:version")
    if version != _VERSION:
        raise ValueError(f"Unknown recording version: {version!r}")
    if schema != _FIELDS or b"run" not in meta or b"seed" not in meta:
        raise ValueError("Invalid recording schema.")
    return meta[b"run"].decode(), int(meta[b"seed"]) if meta[b"seed"] else None


def _number(batch):
    if not batch.num_rows:
        raise ValueError("The batch has no step number.")
    step = batch.column("step")[0].as_py()
    if step is None:
        raise ValueError("The step number is null.")
    return step


def _unpack(batch):
    step = _number(batch)
    tensors = {}
    for number, name, shape, dtype, data in zip(*batch.columns, strict=True):
        key = name.as_py()
        if (
            batch.num_rows == 1
            and key is None
            and not any(x.is_valid for x in (shape, dtype, data))
        ):
            break
        if number.as_py() != step or not key or key in tensors:
            raise ValueError(f"Invalid tensor row at step {step}.")
        axes = shape.as_py()
        if (
            not dtype.is_valid
            or not data.is_valid
            or axes is None
            or any(n is None or n < 0 for n in axes)
        ):
            raise ValueError(f"Invalid tensor fields for {key}.")
        kind = np.dtype(dtype.as_py())
        if kind.kind not in "biufc":
            raise ValueError(f"Unsupported dtype for {key}: {kind}")
        tensors[key] = np.frombuffer(data.as_buffer(), kind).reshape(axes)
    return step, tensors


def _batches(reader, start):
    # Dense runs start at zero. Try the exact ordinal before a sparse search.
    lo, hi = 0, reader.num_record_batches
    if start is not None:
        i = start if 0 <= start < hi else hi // 2
        while lo < hi:
            batch = reader.get_batch(i)
            number = _number(batch)
            if number == start:
                yield batch
                lo = i + 1
                break
            if number < start:
                lo = i + 1
            else:
                hi = i
            i = (lo + hi) // 2
    for i in range(lo, reader.num_record_batches):
        yield reader.get_batch(i)


class Recording:
    """Read a step, a half-open range or the next complete batches of a growing file."""

    def __init__(self, path):
        self.path = path
        self.end = End(None, 0, 0, False)
        self.run = self.seed = None

    def follow(self):
        """Yield new steps once. Call again after a file change to resume at the last whole message."""
        with _Source(self.path) as file:
            offset = self.end.offset
            last = self.end.step
            self.end = End(last, offset, file.size, False)
            prefix = file.read(len(_PREFIX))
            if not _PREFIX.startswith(prefix) or file.size < offset:
                raise ValueError("Invalid or shortened Arrow recording.")
            if len(prefix) < len(_PREFIX) or (message := file.message()) is None:
                return
            schema = pa.ipc.read_schema(message)
            self.run, self.seed = _metadata(schema)
            offset = offset or file.tell()
            file.seek(offset)
            while (message := file.message()) is not None:
                step, values = _unpack(pa.ipc.read_record_batch(message, schema))
                if last is not None and step <= last:
                    raise ValueError(f"Step {step} does not follow step {last}.")
                last, offset = step, file.tell()
                self.end = End(last, offset, file.size, False)
                yield step, values
            self.end = End(last, offset, file.size, file.indexed() is not None)

    def steps(self, start=None, stop=None):
        """Yield (number, tensors) for start <= number < stop without moving the follow cursor."""
        with _Source(self.path) as file:
            reader = file.indexed()
            if reader is not None:
                self.run, self.seed = _metadata(reader.schema)
                for batch in _batches(reader, start):
                    if stop is not None and _number(batch) >= stop:
                        break
                    yield _unpack(batch)
                return
        scan = Recording(self.path)
        for number, tensors in scan.follow():
            self.run, self.seed = scan.run, scan.seed
            if stop is not None and number >= stop:
                break
            if start is None or number >= start:
                yield number, tensors

    def step(self, number):
        """Return the tensors of one exact step or raise KeyError."""
        found = next(self.steps(number, number + 1), None)
        if found is None:
            raise KeyError(number)
        return found[1]

    def names(self, number=None):
        """Return the sorted names at one step or in the whole recording."""
        if number is not None:
            return sorted(self.step(number))
        with _Source(self.path) as file:
            options = pa.ipc.IpcReadOptions(
                included_fields=[_FIELDS.get_field_index("name")]
            )
            reader = file.indexed(options)
            if reader is not None:
                # A projected schema omits the tensor fields. Check the full schema first.
                self.run, self.seed = _metadata(file.indexed().schema)
                names = set()
                for i in range(reader.num_record_batches):
                    names.update(reader.get_batch(i).column("name").to_pylist())
                names.discard(None)
                return sorted(names)
        return sorted({name for _, values in self.steps() for name in values})
