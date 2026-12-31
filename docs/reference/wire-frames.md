---
kind: reference
---

# Wire Frames

This page defines the binary frame that carries every message of the [Caliper Net](wire-protocol.md) version 3 and [Caliper Net 3.2](wire-protocol-3-2.md).

## Frames

Every WebSocket message is one binary **frame**. All integers in it are little-endian.

WebSocket can split a message into fragments. Each fragment has a WebSocket header outside `frame_len`. The native sender counts all these headers against the queue limit. If the message would exceed the limit, the sender refuses it before it queues any fragment.

### Frame Layout

The fixed header starts at byte 0. The offsets and sizes in the table are in bytes. `CaliperNetFrameHeader` in `sdk/c/include/caliper/live_net.h` declares the fields.

<!-- BEGIN generated wire_frames header -->
| Offset | Size | Type | Field |
|---|---|---|---|
| 0 | 4 | u32 | `magic` |
| 4 | 2 | u16 | `major` |
| 6 | 2 | u16 | `minor` |
| 8 | 2 | u16 | `type` |
| 10 | 2 | u16 | `flags` |
| 12 | 4 | u32 | `frame_len` |
| 16 | 4 | u32 | `meta_len` |
| 20 | 2 | u16 | `section_count` |
| 22 | 2 | u16 | `reserved` |
<!-- END generated wire_frames header -->

The first four bytes spell `CALW` (`magic` = `0x574C4143`). The `major` field is 3. The `minor` field is 0 for version 3.0, 1 for version 3.1 and 2 for the version 3.2 golden frames. The `type` field gives the [message type](wire-protocol.md#message-types). Versions 3.1 and 3.2 define no flags. The sender writes 0 to `flags` and `reserved`, and the receiver ignores `reserved`.

The `frame_len` field gives the size of the complete frame in bytes. The `section_count` field gives the number of payload sections, from 0 to 8. One unsigned 32-bit integer per section follows the fixed header. Each integer `section_len[i]` gives the size of section i in bytes. The next `meta_len` bytes contain one JSON object in UTF-8.

Section i starts at the first offset that is a multiple of 8, counted from the first byte of the frame, at or after the end of the part before it. The part before section 0 is the metadata. The sender writes zero bytes in the gaps, and the receiver ignores them. `frame_len` is the end of the last section, or the end of the metadata when there is no section. No bytes follow. Because every section starts at a multiple of 8, a browser that receives the frame as an `ArrayBuffer` can wrap a section in a `Float32Array` or `Uint8Array` without a copy.

### Metadata

The metadata is one JSON object (RFC 8259) in UTF-8. It is at least 2 bytes long, has no byte order mark, and nests objects and arrays at most 16 deep. It holds no `NaN` or `Infinity`, which JSON cannot express. A sender never repeats a key in an object.

The sender writes `null` for a non-finite value. An optional key can use `null` for an absent value. Omit `encoding` for a raw section because [receivers differ](#frame-decoding) on `null`.

The largest safe integer in JavaScript is 2<sup>53</sup> − 1. A JavaScript number can represent 2<sup>53</sup> exactly, but it cannot distinguish that value from the next integer. The monotonic clock `stamp_ns` can exceed this range. Binary sections store timeline stamps as signed 64-bit integers. The minimum value, −2<sup>63</sup>, means that the timeline has no stamp. A conversion to a JavaScript number can thus change the latency display by a few nanoseconds.

A receiver accepts keys in any order and any whitespace. The Python frame encoder (`sdk/python/caliper/_wire_frame.py`, re-exported by `sdk/python/caliper/_wire.py`) and golden frames write canonical JSON: no whitespace, sorted keys, and raw UTF-8. The TypeScript encoder (`sdk/js/protocol/frame.ts`) sorts keys. The C++ golden frame checks compare the complete encoded bytes.

### Sections

When `section_count` is not 0, the metadata key `sections` is an array with one descriptor per section, in order. When the count is 0, the sender can omit `sections`. The key `sections` is reserved in every message.

<!-- by hand: The codecs select the metadata keys. No wire schema declares the keys, types and optional fields of a section descriptor. -->
| Key | Type | Meaning |
|---|---|---|
| `name` | string | The name of the section, unique in the frame. Each message names its sections |
| `dtype` | integer | A dtype id from the table below |
| `shape` | array of integers | The shape of the array, row-major |
| `encoding` | integer, optional | 0 selects a raw array by default. Version 3 reserves 1 for Arrow IPC and does not use it. |

A raw section holds the product of `shape` times the item size bytes, little-endian, row-major.

The item size is in bytes. The NumPy column gives the view that Caliper Py uses. NumPy has no native `bf16` type, thus Caliper Py reads the raw bits as unsigned 16-bit integers.

<!-- BEGIN checked wire_frames dtypes -->
| Id | Name | Item Size | NumPy | TypedArray |
|---|---|---|---|---|
| 0 | `f32` | 4 | `<f4` | `Float32Array` |
| 1 | `f16` | 2 | `<f2` | `Float16Array` where available |
| 2 | `bf16` | 2 | `<u2` | `Uint16Array` for the raw bits |
| 3 | `i64` | 8 | `<i8` | `BigInt64Array` |
| 4 | `i32` | 4 | `<i4` | `Int32Array` |
| 5 | `u8` | 1 | `u1` | `Uint8Array` |
| 6 | `u16` | 2 | `<u2` | `Uint16Array` (added in [Caliper Net 3.2](wire-protocol-3-2.md#dtype-u16)) |
<!-- END checked wire_frames dtypes -->

Producers of 3.1 send `f32` and `u8` payloads. Version 3.2 messages also carry `i32`, `i64`, and `u16` sections for scene indices, stamps, depth images, and segmentation masks. The remaining ids let a receiver name unsupported dtypes.

### Frame Decoding

The protocol specifies this order for the checks. The receivers differ for a section descriptor with `"encoding": null`. The JavaScript receiver reads a raw array, but the Python and C++ receivers reject the frame with code 4000.

<!-- by hand: No declaration pairs each decoder check with its position and close code. The codecs implement the order. -->
| Step | Check | Close Code |
|---|---|---|
| 1 | Fewer than 8 bytes | 4000 |
| 2 | `magic` is not `0x574C4143` | 4000 |
| 3 | `major` is not 3 | 4001 |
| 4 | Fewer than 24 bytes | 4000 |
| 5 | `frame_len` over 64 MiB, `meta_len` over 1 MiB, or `section_count` over 8 | 1009 |
| 6 | The message length is not `frame_len` | 4000 |
| 7 | The layout does not end exactly at `frame_len` | 4000 |
| 8 | The metadata is not a JSON object as described above | 4000 |
| 9 | A frame with sections lacks `sections`, the count differs, a descriptor is invalid, or the raw length disagrees with the shape and known dtype | 4000 |

`minor`, `flags`, `reserved` and the padding bytes are never grounds to reject a frame. A frame that passes every check is **well formed**. A well-formed frame can hold an invalid message with a missing field, an unknown view or a bad data view. The receiver answers with an ERROR message and keeps the connection open.

The error code depends on the message. For example, a RESOURCE message with an `f32` section in place of `u8` causes `bad_request`. In Caliper Py, `Section.array()` reports `unsupported` for an encoding or dtype that it cannot read.

## Worked Example

The golden frame `tests/support/fixtures/wire_v3/series.bin` holds the first three values of the series `loss` for subscription 3. The values are 2.5, 1.25 and 0.75. The frame comes from a 3.0 sender, thus its minor version is 0. A 3.1 sender writes 1 there, and 3.2 golden frames in `tests/support/fixtures/wire_v3/v3_2` write 2 ([Caliper Net 3.2](wire-protocol-3-2.md#golden-frames)).

<!-- output: Hex dump of the golden fixture tests/support/fixtures/wire_v3/series.bin. -->
```text
0000  43 41 4c 57 03 00 00 00 31 00 00 00 a4 00 00 00
0010  7a 00 00 00 01 00 00 00 0c 00 00 00 7b 22 73 65
0020  63 74 69 6f 6e 73 22 3a 5b 7b 22 64 74 79 70 65
0030  22 3a 30 2c 22 6e 61 6d 65 22 3a 22 76 61 6c 75
0040  65 73 22 2c 22 73 68 61 70 65 22 3a 5b 33 5d 7d
0050  5d 2c 22 73 74 61 6d 70 5f 6e 73 22 3a 38 31 32
0060  33 34 35 36 37 38 39 31 31 32 33 2c 22 73 74 61
0070  72 74 22 3a 30 2c 22 73 75 62 22 3a 33 2c 22 74
0080  6f 74 61 6c 22 3a 33 2c 22 76 69 65 77 22 3a 22
0090  6c 6f 73 73 22 7d 00 00 00 00 20 40 00 00 a0 3f
00a0  00 00 40 3f
```

The table pairs the frame bytes with the values in `tests/support/fixtures/wire_v3/series.json`. The padding moves the start of the section to the next multiple of 8.

<!-- BEGIN generated wire_frames series -->
| Offset | Bytes | Field | Value |
|---|---|---|---|
| 0 | `43 41 4c 57` | `magic` | CALW |
| 4 | `03 00` | `major` | 3 |
| 6 | `00 00` | `minor` | 0 |
| 8 | `31 00` | `type` | 0x0031, series |
| 10 | `00 00` | `flags` | 0 |
| 12 | `a4 00 00 00` | `frame_len` | 164 |
| 16 | `7a 00 00 00` | `meta_len` | 122 |
| 20 | `01 00` | `section_count` | 1 |
| 22 | `00 00` | `reserved` | 0 |
| 24 | `0c 00 00 00` | `section_len[0]` | 12 |
| 28 | `7b 22 … 22 7d` | `metadata` | 122 bytes, next offset 150 |
| 150 | `00 00` | `padding` | up to offset 152 |
| 152 | `00 00 20 40` | `values[0]` | 2.5 |
| 156 | `00 00 a0 3f` | `values[1]` | 1.25 |
| 160 | `00 00 40 3f` | `values[2]` | 0.75 |
<!-- END generated wire_frames series -->

The metadata, in canonical form:

<!-- output: Caliper Net decoder, SERIES frame metadata -->
```json
{"sections":[{"dtype":0,"name":"values","shape":[3]}],"stamp_ns":81234567891123,"start":0,"sub":3,"total":3,"view":"loss"}
```

The values section starts at offset 152, so a browser reads it as `new Float32Array(buffer, 152, 3)`.
