---
kind: reference
---

# Session Messages

This page lists the keys of the messages that open, choose, keep alive, and close a [Caliper Net](wire-protocol.md) version 3 connection.

Each message gives the keys of its metadata. Keys marked optional may be absent. The header of every message follows the [frame layout](wire-frames.md#frame-layout). The [message types](wire-protocol.md#message-types) table gives the type id of each message. All the messages on this page have no section.

## `hello`

| Key | Type | Meaning |
|---|---|---|
| `role` | string | `viewer` or `producer` |
| `capabilities` | array of strings, optional | The [capabilities](wire-protocol.md#versioning) of the client. Default: none. A 3.1 viewer announces `controls` for controls, `selection` for linked selections, and `session_ends` for end reasons |
| `software` | object, optional | `{"name", "version"}` of the client, for display and logs |
| `session` | object, required for a producer | The session identity of the producer: `id` (1 to 63 characters of `A-Z`, `a-z`, `0-9`, `.`, `_`, `-`), `script` (the name of the script), `pid`, and `start_unix_ms` (wall-clock milliseconds when the process started to stream) |

## `welcome`

| Key | Type | Meaning |
|---|---|---|
| `role` | string | `producer` (for `caliper.serve()`) or `hub` |
| `capabilities` | array of strings, optional | The capabilities of the server. A producer that reads viewer events announces `events`. A 3.1 producer or hub announces `controls` and `selection` for what it implements, and a hub echoes `session_ends` |
| `software` | object, optional | `{"name", "version"}` of the server |
| `session` | object, optional | From a producer, its own session identity. From a hub to a producer, the identity with the id the hub chose. Absent from a hub to a viewer |
| `control` | boolean, optional | 3.1, sent to a client that announced `controls`. To a viewer: true when the server accepts CONTROL from this connection. From a hub to a producer: true when the hub forwards the controls of its viewers. Absent means false |

## `bye`

| Key | Type | Meaning |
|---|---|---|
| `reason` | string | `normal` (done), `shutdown` (exit without normal close), or `cancelled` (stop request). Also `replaced` (producer reconnect or hub replacement) or `error` (script exception or encode failure) |
| `message` | string, optional | Human-readable text |

The sender closes the WebSocket right after BYE.

## `error`

| Key | Type | Meaning |
|---|---|---|
| `code` | string | An [error code](wire-protocol.md#error-codes) |
| `message` | string, optional | Human-readable text |
| `fatal` | boolean, optional | True when the sender closes the connection next. Default false |
| `in_reply_to` | integer (uint32), optional | The type of the message that caused the error |
| `request_id`, `sub` | integer (uint32), optional | The request or subscription ID of the message that failed |
| `view`, `session` | string, optional | The view or session name of the message that failed |

## `ping` and `pong`

| Key | Type | Meaning |
|---|---|---|
| `nonce` | integer (uint32) | Chosen by the sender of PING and echoed by PONG |

## `sessions`

| Key | Type | Meaning |
|---|---|---|
| `sessions` | array of objects | Every session the server holds |

Each session object has the identity keys `id`, `script`, `pid` and `start_unix_ms`, and these keys:

| Key | Type | Meaning |
|---|---|---|
| `state` | string | `live`, `ended`, or `lost` after a disconnect without BYE when the viewer announces `session_ends` |
| `end` | string, optional | Absent when `state` is `live`. Required and equal to `lost` when `state` is `lost`. Optional string with the BYE reason when `state` is `ended` |
| `views` | integer | The number of views the session has |
| `capabilities` | array of strings, optional | The capabilities of the producer |

## `attach`

| Key | Type | Meaning |
|---|---|---|
| `session` | string or null | The session id to attach to, or null to detach. The key is required |
