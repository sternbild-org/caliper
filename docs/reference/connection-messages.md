---
kind: reference
---

# Session Messages

This page lists the keys of the messages that open, choose, keep alive, and close a [Caliper Net](wire-protocol.md) version 3 connection.

Each message gives the keys of its metadata. Keys marked optional may be absent. The header of every message follows the [frame layout](wire-frames.md#frame-layout). The [message types](wire-protocol.md#message-types) table gives the type id of each message. All the messages on this page have no section.

## `hello`

<!-- BEGIN checked messages keys Hello -->
| Key | Type | Meaning |
|---|---|---|
| `role` | string | `viewer` or `producer` |
| `capabilities` | array of strings, optional | The [capabilities](wire-protocol.md#versioning) of the client. The default is none. A viewer announces `controls` for controls, `selection` for linked selections and `session_ends` for end reasons and the lost state. |
| `software` | object, optional | `{"name", "version"}` of the client, for display and logs |
| `session` | object, required for a producer | The session identity of the producer: `id` (1 to 63 characters of `A-Z`, `a-z`, `0-9`, `.`, `_`, `-`), `script` (the name of the script), `pid`, and `start_unix_ms` (wall-clock milliseconds when the process started to stream) |
<!-- END checked messages keys Hello -->

## `welcome`

<!-- by hand: No schema declares the WELCOME fields for each peer role. -->
| Key | Type | Meaning |
|---|---|---|
| `role` | string | `producer` (for `caliper.serve()`) or `hub` |
| `capabilities` | array of strings, optional | The capabilities of the server. A producer that reads viewer events announces `events`. A producer or hub can also announce `controls`, `selection` and `session_ends` for the features it supports. |
| `software` | object, optional | `{"name", "version"}` of the server |
| `session` | object, optional | From a producer, its own session identity. From a hub to a producer, the identity with the id the hub chose. Absent from a hub to a viewer |
| `control` | boolean, optional | 3.1, sent to a client that announced `controls`. To a viewer: true when the server accepts CONTROL from this connection. From a hub to a producer: true when the hub forwards the controls of its viewers. Absent means false |

## `bye`

<!-- BEGIN checked messages keys Bye -->
| Key | Type | Meaning |
|---|---|---|
| `reason` | string | `normal` (done), `shutdown` (the owner of the stream or the hub ends without a normal close), `cancelled` (a stop request), `replaced` (a producer resumed its session on a new connection) or `error` (after a fatal error) |
| `message` | string, optional | Human-readable text |
<!-- END checked messages keys Bye -->

The sender closes the WebSocket right after BYE.

## `error`

<!-- BEGIN checked messages keys Error -->
| Key | Type | Meaning |
|---|---|---|
| `code` | string | An [error code](wire-protocol.md#error-codes) |
| `message` | string, optional | Human-readable text |
| `fatal` | boolean, optional | True when the sender closes the connection next. Default false |
| `in_reply_to` | integer, optional | The type of the message that caused the error |
| `request_id` | integer, optional | The ID of the request that failed |
| `sub` | integer, optional | The subscription ID in the message that caused the error |
| `view` | string, optional | The view name in that message |
| `session` | string, optional | The session ID in that message |
<!-- END checked messages keys Error -->

## `ping` and `pong`

<!-- BEGIN checked messages keys Ping -->
| Key | Type | Meaning |
|---|---|---|
| `nonce` | integer (uint32) | Chosen by the sender of PING and echoed by PONG |
<!-- END checked messages keys Ping -->

## `sessions`

<!-- BEGIN checked messages keys Sessions -->
| Key | Type | Meaning |
|---|---|---|
| `sessions` | array of objects | Every session the server holds. From a producer to a hub, its own session |
<!-- END checked messages keys Sessions -->

Each session entry includes the identity of the producer. The Type column gives the JSON type in `registry/messages.toml`. The schema leaves the type of `capabilities` open. Some of these capabilities can change while the producer is connected, as [Capability Change](#capability-change) describes.

<!-- BEGIN checked wire_protocol fields sessions.sessions[] -->
| Key | Type | Meaning |
|---|---|---|
| `id` | string | The ID that identifies this session on the server. |
| `script` | string | The name of the script. |
| `pid` | integer | The process ID of the producer. |
| `start_unix_ms` | integer | The time when the process started to stream, in milliseconds from the Unix epoch. |
| `state` | string | The state of the producer connection. The next table gives the values. |
| `end` | string, optional | With `session_ends`, the BYE reason or `lost` after a disconnect without BYE. The key is absent while the producer stays connected. |
| `views` | integer | The number of views in the session. |
| `capabilities` | any, optional | An array of strings that names the capabilities of the producer. |
| `recording` | object or null, optional | Since [3.2](wire-protocol-3-2.md#recording-messages). The recording ID and the flags `seekable` and `complete`. |
<!-- END checked wire_protocol fields sessions.sessions[] -->

<!-- BEGIN checked messages connections -->
| State | Meaning |
|---|---|
| `live` | The producer has an open connection. |
| `ended` | The session ended. |
| `lost` | The producer disconnected without BYE and the viewer announced `session_ends`. |
<!-- END checked messages connections -->

### Capability Change

The capabilities `programs`, `resources` and `interventions` of a producer can start and end while a connection is open. The producer then sends `sessions` with one entry, its own session, and the full list `capabilities` of this entry replaces the earlier one. A viewer goes by the last list. A producer sends the message to a hub only when the WELCOME of the hub announces `session_capabilities`.

The hub takes only `capabilities` from the entry, and it sends the new list to its viewers. It ignores each other message and answers with a non-fatal ERROR that names this message in `in_reply_to`:

<!-- by hand: No declaration maps the refusals of a producer session list to their causes. -->
| Code | Cause |
|---|---|
| `bad_request` | The list does not have exactly one entry, the identity or the `state` in the entry is not the one that the hub holds for the producer, the entry has a further key, or `capabilities` is not an array of strings |
| `unsupported` | The entry adds or removes another capability. Each other capability counts from the handshake |

The entry of a producer has the identity keys, `state`, `views` and `capabilities`. Thus a producer cannot state a right that the hub decides, such as the right to control.

## `attach`

<!-- BEGIN checked messages keys Attach -->
| Key | Type | Meaning |
|---|---|---|
| `session` | string or null | The session id to attach to, or null to detach. The key is required |
<!-- END checked messages keys Attach -->
