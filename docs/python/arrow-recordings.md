---
kind: guide
figure: none
---

# Arrow Recordings

The optional adapter writes named host tensors to an [Arrow IPC file](format.md). Install `pyarrow` in the environment of the script.
The base package does not import it. The adapter uses private interfaces for the prototype.
A session supplies the host values and completed evaluations at a checkpoint, before the step number changes.

## Step Capture

The caller copies the bytes of each tensor in C order and encodes the evaluation options as JSON.
It can reuse the tensors after the call. A worker builds the record batch, compresses it with Zstandard and writes it to a new file.
The caller never waits for a disk write in the loop. A device transfer to host memory can require a separate wait.

Choose `capacity` from the available memory and the largest step. It counts accepted steps that still need a write, including the active write.
Allow extra memory for the Arrow buffers. If no slot is free, `BufferError` identifies the step that the recorder refused.
The caller can stop capture and report the error while the run continues.
Exit the context after the loop to drain accepted steps. A worker error reaches the next submission or the context exit.
