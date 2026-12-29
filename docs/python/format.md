---
kind: reference
figure: none
---

# Arrow Recording Format

**Version 1 is a draft.** It stays provisional until the Python and native writers can each read the file of the other.
A script that hosts its own session uses the Python writer. Caliper App and a container need the native writer.

## Common Rules for Both Writers

1. Write an Arrow IPC file with Zstandard compression. Use the same UTF-8 schema metadata at the start and in the footer.
   Set `caliper:recording:version` to `1-draft`, `run` to the run ID and `seed` to a decimal integer or an empty string for an unknown seed.
   Readers reject a missing or unknown version before they return data. This includes the unmarked value `1`.
2. Write one batch per step in strictly increasing order. Gaps are valid. Repeat the step number on each row.
   Use the nullable fields below in this order. A step without tensors has one row with only `step` present.
3. Flush each complete batch. Close with the Arrow footer. After a process stops without a footer, read the stream from byte 8.
   Return only complete batches. Report the last step, the offset after its batch, the file size and the absence of a valid footer.
   Resume at that offset if more bytes arrive. Never substitute another step.

<!-- by hand: The field descriptions specify the representation of each tensor. -->
| Field | Arrow Type | Value |
|---|---|---|
| `step` | int64 | Step number |
| `name` | utf8 | Nonempty, unique name within the step |
| `shape` | list<int64> | Axis lengths in order, or `[]` for a scalar |
| `dtype` | utf8 | NumPy `dtype.str` with byte order, type and size |
| `data` | large_binary | C-order bytes, zero bytes for an empty tensor |

Use Boolean, integer, floating-point or complex values. Preserve the byte order in `dtype`.
For example, `>i2` identifies a big-endian signed integer of two bytes.

## Evaluation Rows

After the named tensors, write each evaluation under `eval.N.`. Start at zero in each step.
The `request` row holds UTF-8 JSON as a uint8 vector. It contains the options in `params`, the `result` metadata,
the Boolean `single` and the ordered output names in `roles`.
Write the input before expansion as `x`, then one tensor per role in that order. Use the same prefix for all these rows.

## Shared Test Files

The folder `tests/support/fixtures/arrow_recording` contains recordings from the Python writer and `cases.json`.
The JSON lists each run, batch and row. Decode `hex` as bytes. Encode each `json` object as a UTF-8 request vector.
Read these files with the native reader. Then use the same cases to write a new set for the Python reader.

- `steps.arrow` has steps 3, 8 and 20. Step 8 has no tensors.
- `evaluation.arrow` has an unknown seed, an input, options and two ordered outputs.
- `interrupted.arrow` ends inside the body of step 20 of the same writer's `steps.arrow`. Recover steps 3 and 8.
- `unmarked.arrow` uses the evaluation batch with version `1`. Both readers must reject it.

Use a new directory for each writer. Compare the schema, metadata, ordered rows, tensor bytes and JSON values.
Compressed bytes and file offsets can differ between writers. Each reader must report the correct offset for the file it reads.

<!-- recipe -->
```sh
PYTHONPATH=sdk/python python sdk/python/tests/test_arrow_recording_files.py --write python-files
PYTHONPATH=sdk/python python sdk/python/tests/test_arrow_recording_files.py --check native-files
```
