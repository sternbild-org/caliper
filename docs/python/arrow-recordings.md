---
kind: procedure
figure: none
---

# Arrow Recordings

The optional adapter writes named host tensors to an [Arrow IPC file](format.md). Install `pyarrow` in the environment of the script.
The base package does not import it. The adapter uses private interfaces for the prototype.
A session supplies tensors from host memory and completed evaluations at a checkpoint, before the step number changes.

## Step Capture

The caller copies the bytes of each tensor in C order and encodes the evaluation options as JSON.
It can reuse the tensors after the call. A worker builds the record batch, compresses it with Zstandard and writes it to a new file.
The caller never waits for a disk write in the loop. A device transfer to host memory can require a separate wait.

Choose `capacity` from the available memory and the largest step. It counts accepted steps that still need a write, including the active write.
Allow extra memory for the Arrow buffers. If no slot is free, `BufferError` identifies the step that the recorder refused.
The caller can stop capture and report the error while the run continues.
Exit the context after the loop to drain accepted steps. A worker error reaches the next submission or the context exit.

## File Access

This example uses two slots for two steps. It needs no model or active session.

```python
--8<-- "sdk/python/tests/test_arrow_recording.py:record"
```

Use `steps(start, stop)` for a range. The result includes the start and excludes the stop.
Use `names()` for the complete list of tensor names. A request for an absent step raises `KeyError`.
On a closed file the reader uses the Arrow index. On a file without a footer it reads complete batches in order.

Call `follow()` after a file change and read its iterator to the end. The next call resumes after the last complete batch.
Check `end.step`, `end.offset` and `end.size` for the last step, its end byte and the observed file size.
If `end.closed` is false, the file can still grow. A reader cannot distinguish a stalled writer from a dead one.
The adapter does not play data into an instrument or change the [Caliper Web format](../web/recording-replay.md).
