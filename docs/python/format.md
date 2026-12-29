---
kind: reference
figure: none
---

# Arrow Recording Format

Version 1 uses an Arrow IPC file with Zstandard compression. The schema metadata holds three UTF-8 strings.
`caliper:recording:version` is `1`, `run` identifies the run, and `seed` is a decimal integer or an empty string for an unknown seed.
A reader rejects an absent or unknown version before it returns data.

Each record batch holds one step. Step numbers increase and can have gaps. Each tensor has one row with five fields.

<!-- by hand: The fields define the file format. -->
| Field | Arrow Type | Value |
|---|---|---|
| `step` | int64 | Step number |
| `name` | utf8 | Unique name within the step |
| `shape` | list<int64> | Axis lengths in order, or an empty list for a scalar |
| `dtype` | utf8 | NumPy `dtype.str` for a Boolean, integer, floating-point or complex value, including byte order |
| `data` | large_binary | C-order bytes, including zero bytes for an empty tensor |

A step without tensors has one row with only `step` present. The other four fields are null.

Each evaluation has a prefix `eval.N.` with a zero-based index within the step. The `x` row holds the input before expansion.
The `request` row holds UTF-8 JSON as a vector of uint8 values. It contains the request options in `params`, the `result` metadata,
the `single` flag and the ordered output names in `roles`. Each role has one tensor row with the same prefix.

The footer indexes complete batches. Before close, a reader starts at byte 8, after the Arrow signature and padding.
It reads the schema and complete batches as a stream. It reports the end of the last complete message and the file size.
A valid footer marks the end of the file.
