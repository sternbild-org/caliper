---
kind: procedure
figure: none
---

# Arrow Recordings

The optional Python adapter serves a script that hosts its own session. It writes named host tensors to an [Arrow IPC file](format.md).
Version 1 is a draft. Install `pyarrow` in the environment of the script. The base package does not import it.
The adapter uses private interfaces. Caliper App and container sessions need a separate native writer.

## Step Capture

Capture is off by default. Before the run, show the inputs and ask the person who starts the script to select capture.
The session supplies host tensors and completed evaluations at a checkpoint before the step number changes.

The caller copies the bytes of each tensor in C order and encodes the evaluation options as JSON.
It can reuse the tensors after the call. A worker builds the record batch, compresses it with Zstandard and writes it to a new file.
The caller never waits for a disk write in the loop. A device transfer to host memory can require a separate wait.

Choose `capacity` from the available memory and the largest step. It counts accepted steps that still need a write, including the active write.
Allow extra memory for the Arrow buffers. If no slot is free, capture stops and `BufferError` identifies the first refused step.
The worker finishes accepted steps and closes the file. Catch the error and report the reason to let the run continue.
Exit the context after the loop to wait for the worker. A worker error reaches the next submission or the context exit.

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
