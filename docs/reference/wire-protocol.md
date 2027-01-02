# Caliper Net

Caliper Net is the wire protocol (version 3) that carries live data from a training process to viewers over one WebSocket. The viewers are Caliper JS, a Jupyter widget, the hub, and Caliper App. From version 3.1, the stream also carries viewer controls back to the script. The [Header Listing](#header-listing) embeds `sdk/c/include/caliper/live_net.h`, which defines the constants and the frame header. The [golden frames](#golden-frames) give test data for every implementation.

!!! note "Status"
    Version 3.1 adds [controls](run-control-messages.md#controls) and [linked selection](linked-selection-messages.md#linked-selection) to 3.0. [Caliper Net 3.2](wire-protocol-3-2.md) defines minor version 2 extensions: scenes, GPU programs, piece resources, `text_params`, `interpretation`, and all 16 shared colormaps. The stream works on loopback only with a session token. [Network Streaming](../python/network-streaming.md) explains the design behind it.

The [local live protocol](../development/platform-and-memory.md#versions) (`caliper/live.h`, shared memory) is a separate zero-copy path between two processes on the same machine. Caliper Net sends copies of reduced snapshots over a socket. A producer reduces each snapshot on its own device before it sends it, so the copy is small.

## Command Events

Caliper App publishes jobs, approvals and app state through [`events.wait`](../agents/run-control-and-events.md#events) in Caliper API.
The app window, Caliper Web, scripts and agents read the same sequence.
These records stay in the workspace because a script producer has no access to host commands.
The binary [viewer event](data-messages.md) carries input to a producer.

Request `{"snapshot":true,"kinds":["job","app","approval"]}` when you connect.
The reply contains each job in the tray, the current app state and every pending approval.
The ring reads the records from their owners and copies the cursor under one lock.
Thus a change during transfer has a later sequence number.

Each workspace session numbers its events from 1.
To follow changes, send the `session` and `cursor` from the last reply with the same kinds and `"follow":true`.
If a cursor lacks the current session ID, the command returns `events.other_session` with the current ID in `error.session`.
After this refusal or a positive `lost` count, request a new snapshot without `session` or `cursor`.

A command that needs review returns `command.needs_approval` and `error.approval` at once.
The registry owns the request and publishes an `approval` event with that ID and `state` set to `requested`.
The snapshot includes the request until the registry publishes one final event.
The final state is `allowed`, `denied` or `cancelled`.
A denial or cancellation includes a `reason`.
The card has no time limit.

Cancellation of the command or closure of its session cancels the request.
If the content changes and needs a new review, the cancellation names the new ID in `replacement`.
An allowed command can still fail.
Read its response with `approval.result`. The [HTTP resource](../agents/http-api.md#get-v0approvalsid) supplies the review and state.
The event omits the output because it can contain a large document.

A [command with a `job_result` schema](mcp-commands.md) returns `{"job":id}` in its `result`.
After approval, `approval.result` supplies this same response.
Read the job snapshot first because the job can finish before the response arrives.
Pass the `session` and `cursor` from that snapshot with `"follow":true` to follow the job.
Set `job` to the ID in both requests. The event names the `command`.
Only a `done` event has a `result`, with the `job_result` schema of that command.
A failed or cancelled command reports its `code`, `reason` and `where`.
These four fields go only to the [connection that submitted the command](../agents/run-control-and-events.md#answer-owner) and to the person in Caliper App.
Another client reads the same job states without them, and its `label` is the name of the command alone.
The same connection and the person can use `job.cancel` to request cancellation. If the job already committed its changes, the request cannot reverse them.

A job holds the resources of its command from its admission to its end.
A second job that needs the loader store or the workspace files of the first waits behind it as a job, with its own receipt.
An immediate command that needs a resource of an open job returns `command.busy` at once, and `error.job` is the ID of the job that holds the resource.
Follow the end event of that job, and then submit the command again.
`history.undo` and `history.redo` return `{"job":id}` when a step holds a loader change or a saved instrument change. They return their result directly for other steps.
No command waits for the history. During such a history job, each command that changes the workspace returns `command.busy`, also a job command. `history.undo` and `history.redo` return `command.busy` when an open job holds a resource that their steps need.

Caliper App assigns a job ID before it starts a worker.
A job reports `accepted`, then `started`, then `progress` when the worker reports it.
Before the worker starts, a refusal goes directly from `accepted` to `failed`, and cancellation of a command job goes directly from `accepted` to `cancelled`.
Exactly one of `done`, `failed` and `cancelled` ends the job.
A cancel request alone cannot confirm an end because the worker can still fail.
For a host or instrument job, a worker that returns without a cancellation check reports `done` unless it fails. For a command job, cancellation before commit ends the job as `cancelled` even without a cancellation check.
A session close waits for each worker to report its end.
A clear or eviction sends `removed` because the tray no longer contains that job.

A new progress value replaces the previous one for that job and gets a new sequence number.
Thus a slow reader sees the latest progress, and a reader of the previous value sees the change.
Replacement leaves a gap in sequence numbers but causes no history loss.
Each kind keeps its own history because frequent reports must leave other kinds available.
A child process can also combine progress reports between updates.

The app reports the page, workspace name, instrument and attachment together.
An attachment can remain active on another page.
The app window and the browser session use `app.detach` to end that attachment.
The `run` event reports `attached` as false and `end` as `normal`.
The producer can continue to send data to other viewers.
The workspace name excludes the local path because every command client can read the stream.

<!-- BEGIN generated state events -->
| Kind | Field | Meaning |
|---|---|---|
| `approval` | `approval` | approval: the approval's id. |
| `approval` | `command` | Command that needs consent. |
| `approval` | `state` | Decision on the request. Values are `requested`, `allowed`, `denied`, `cancelled`. |
| `approval` | `target` | approval of a run command: the parameter or the action it names. |
| `approval` | `reason` | Cause of denial or cancellation. Empty for consent. |
| `approval` | `replacement` | New approval ID after a change to the reviewed content. Empty without a replacement. |
| `job` | `job` | Job ID. Caliper App reserves zero for submissions without an ID. |
| `job` | `label` | Job name in the tray. For a command job, only the submitter of the command and the person receive the ID in it. Other readers receive the name of the command. |
| `job` | `state` | Phase of this job. Values are `accepted`, `started`, `progress`, `done`, `failed`, `cancelled`, `removed`. |
| `job` | `progress` | Fraction complete, as caliper.jobs.v1 specifies. Zero before the first report. |
| `job` | `message` | Last progress message from the job. |
| `job` | `reason` | Cause of failure or cancellation. Empty on success. For a command job, only the submitter of the command and the person receive it. |
| `job` | `end` | Why the job, managed run or session ended. Empty before the end of a job. Values are `normal`, `cancelled`, `shutdown`, `replaced`, `error`, `lost`. |
| `job` | `command` | Name of the command for a command job. |
| `job` | `result` | Output of a successful command job. Only the submitter of the command and the person receive it. The command table defines its schema in job_result. |
| `job` | `code` | Refusal code if the command failed or was cancelled. Only the submitter of the command and the person receive it. |
| `job` | `where` | Location of the command error, if known. Only the submitter of the command and the person receive it. |
| `app` | `page` | Page on display. Values are `landing`, `instrument`, `live`, `blueprint`. |
| `app` | `workspace` | Workspace name without the local path. |
| `app` | `instrument` | Instrument ID of the open blueprint or app page. Empty outside an instrument. For pick, select, control and state: the instrument of the panel or input. For program: the instrument that has the program, and a program that instruments share gives one event for each. Absent for an unsaved blueprint, a run control and a view outside an instrument. |
| `app` | `attached` | True while a live source is attached, even before it sends its session ID. |
| `app` | `attachment` | Attachment ID, or an empty string when absent. |
| `app` | `run` | ID of the managed run of the attachment. Empty without a managed run. |
<!-- END generated state events -->

## Roles and Terms

<!-- BEGIN checked wire_protocol roles -->
| Role | Participant | Function |
|---|---|---|
| `viewer` | A Caliper JS element, the Jupyter widget, or the app's `NetSource` | Draws what it receives. It computes nothing |
| `producer` | The training process, through `caliper.serve()` in Caliper Py | Owns the tensors, computes every data view on its own device, and sends snapshots and series values |
| `hub` | `caliper serve`, a Caliper CLI subcommand | Accepts producers and viewers, holds several sessions and forwards between them |
<!-- END checked wire_protocol roles -->

The side that opens a connection is its **client**. The side that accepts it is its **server**. A connection has one of three kinds:

<!-- by hand: The role constants in sdk/c/include/caliper/live_net.h name the participants. The connection paths in live_net_source.mm, caliper.serve and hub.cpp determine which side opens each connection. -->
| Connection | Client | Server |
|---|---|---|
| Viewer to producer | A viewer | `caliper.serve()` |
| Viewer to hub | A viewer | The hub |
| Producer to hub | A producer | The hub |

`caliper.serve(port=0)` listens on 127.0.0.1. Its link is `http://127.0.0.1:<port>/?token=<token>`, with the watch token. It prints this link when `CALIPER_RUN_LINK_FILE` is not set, outside a [managed run](../agents/managed-runs.md#logs-and-files). The viewer page reads the token from its own address. It then connects to `ws://<same host>/v3/stream?token=<token>`. A viewer written for `caliper.serve()` works against the hub unchanged, because a server that holds exactly one session attaches a new viewer to it.

The pages use these terms with one meaning each:

- A **session** is the stream of one producer process. A **session id** such as `clp-4242-a1b2c3` names it in lists. The session id is not secret. (The local live protocol calls the same string the session token.)
- The **session token** is the secret of one server. A client must present it to open a connection. The server of a run has two: the **watch token** gives the right to watch, and the **control token** gives the right to watch and to control the run.
- A **view** is one named stream of a producer, such as `fc1.weight` or `loss`, of one kind.
- A **live view** decides how the viewer draws a view. The kind of a view names its live view, and [View Kinds](data-messages.md#view-kinds) lists every base and 3.2 kind.
- A **data view** decides which data travels: a source, an index selection, a reduction and a size budget. [Data Views](data-view-messages.md#data-views) defines it.
- A **subscription** is a request of a viewer for one view under one data view. The viewer chooses its number, `sub`.
- A **snapshot** is the reduced payload of a view at one moment, sent for one subscription.

## Connection Setup

### Upgrade Request

A client opens a connection with a WebSocket upgrade (RFC 6455) of `GET /v3/stream?token=<session token>`. The token is a query parameter because a browser cannot set headers on a WebSocket. Before the upgrade, the server makes these checks in this order:

<!-- by hand: No declaration lists the checks of an upgrade with their order and answers. -->
| Check | Rule | Answer when it fails |
|---|---|---|
| Path | The path is exactly `/v3/stream` | HTTP 404 |
| Host | The `Host` header is `127.0.0.1:<port>` or `localhost:<port>`, where `<port>` is the port the server listens on. The hostname is not case-sensitive. When the server listens on port 80, the forms without a port are also accepted. This stops DNS rebinding attacks | HTTP 403 |
| Origin | The `Origin` header is absent or accepted by the rule below | HTTP 403 |
| Token | The `token` parameter is present and equal to a session token of the server, compared in constant time. The server of a run accepts its watch token and its control token, and the Caliper API hub accepts tokens of its own ([Control Permissions](run-control-messages.md#control-permissions)) | HTTP 403 |

The server accepts the `Origin` header when its value is one of these:

1. The literal `null`, which sandboxed frames and some notebook front ends send.
2. An origin `<scheme>://<host>` or `<scheme>://<host>:<port>` with the scheme `http` or `https`, any port, and the hostname `127.0.0.1`, `localhost`, or `[::1]`. The hostname is not case-sensitive. This covers the page of the server itself and notebook front ends on loopback, such as JupyterLab at `http://localhost:8888`.
3. `vscode-webview://` followed by any authority, the origin of the webviews that show notebook output in VS Code.

The server refuses any other value, including an origin with a path or user information. A missing `Origin` means a client that is not a browser, such as the Python producer or the native app. When the origin is `null` or absent, the session token is the only protection.

The token decides the right of the connection, and the connection keeps this right until it closes. No message changes it. A viewer that receives another token opens a new connection with it.

The server answers a refused upgrade with the status above and closes the TCP connection. It never logs the token. The upgrade uses no subprotocol. A client sends no `Sec-WebSocket-Protocol` header, and the server declines `permessage-deflate`. Every message after the upgrade is binary. A receiver closes with code 1003 when it gets a text message.

The server may serve plain HTTP on the same port, such as the viewer page at `/`. This specification does not cover those requests, but they get the same Host check.

A session token has 22 to 128 characters of `A-Z`, `a-z`, `0-9`, `_` and `-`. It comes from at least 128 random bits, for example from `secrets.token_urlsafe(16)`. The viewer page should remove the token from its address bar after it reads it.

### Handshake

After the upgrade, the client sends HELLO and the server answers WELCOME. Neither side sends anything else before them, except BYE. A server closes with code 4003 if HELLO does not arrive within 10 seconds of the upgrade. A client closes with code 4003 if WELCOME does not arrive within 10 seconds after it sends HELLO. For the first attachment, Caliper App waits for a reply, a connection failure or Cancel without a deadline. Each side learns the minor version of the other from the header of HELLO or WELCOME. A viewer can wait for a session after WELCOME.

<!-- by hand: No declaration maps each server to the roles that it accepts. -->
| Server | Accepts | Refuses |
|---|---|---|
| `caliper.serve()` | Viewers | Producers, with close code 4002 |
| The hub | Viewers and producers | Nothing by role |
| The Caliper API hub | Viewers, and producers with the session token | Producers on a token that may only watch ([Control Permissions](run-control-messages.md#control-permissions)), with close code 4002 |

A server at its connection limit [closes the connection](#close-codes). Either peer can send an ERROR with `fatal` true to explain a refusal.

### Session Choice

Right after WELCOME on a viewer connection, the server sends SESSIONS, the list of the sessions it holds. It sends the list again whenever the list changes, also when the [capabilities of a session](connection-messages.md#capability-change) change. `caliper.serve()` lists exactly one session, its own.

A viewer that has not sent ATTACH follows the default of the server. Whenever the viewer is not attached to a live session and the server holds exactly one live session, the server attaches the viewer to it. Thus a viewer of `caliper.serve()` is attached right after WELCOME, and a viewer of the hub follows a notebook kernel that restarts. A viewer that sends ATTACH chooses for itself from then on.

ATTACH names a session id. The server answers with VIEWS for that session, which confirms the attachment. If the session is unknown, it answers with ERROR `unknown_session` and the viewer stays as it was. ATTACH with `session` null detaches the viewer. The server then ends the subscriptions of the viewer and sends VIEWS with `session` null and no views. Attaching to another session ends every subscription of the previous one.

`caliper.serve()` counts a viewer as attached before it sends the VIEWS that confirms the attachment. Thus a view call that the script makes after the viewer receives that VIEWS finds the viewer attached.

For the effect of a connection close on the session, see [Close Codes](#close-codes).

### Producer Connection

A producer that connects to a hub sends HELLO with the role `producer` and its session identity: `id`, `script`, `pid` and `start_unix_ms`. The hub keeps the proposed id unless a live session of another process holds it. In that case, the hub appends `-2`, `-3` and so on. WELCOME carries the identity with the id the hub chose.

A producer that reconnects with the same id, pid and start time resumes its session. The hub [replaces the old connection](#close-codes) if it is still open.

After WELCOME, the producer sends VIEWS. On this connection the hub acts as the one viewer of the producer. It sends SUBSCRIBE, UNSUBSCRIBE, VIEW_REQUEST and EVENT, and the producer answers with VIEW_REPLY, SNAPSHOT and SERIES. The hub does these things:

- It rewrites `sub` and `request_id` between its viewer connections and its producer connection.
- It shares one producer subscription among viewers whose resolved data views are equal, at the largest `max_rate` among them.
- It keeps the latest snapshot of every producer subscription and the retained series values, so a viewer that subscribes late gets them at once.
- It forwards every event of the viewers to the producer.
- From 3.1, it forwards the controls of the viewers it allows to the producer. It forwards the CONTROLS and SELECTION of the producer to the viewers of the session ([Hub Forwarding](run-control-messages.md#hub-forwarding)).
- It resubscribes after a producer resumes its session.

### Keepalive and Closing

A peer sends PING every 20 seconds after the opening exchange. Caliper App starts its probes after it accepts the first stream. The other peer answers with PONG and copies the nonce from PING. The sender allows 20 seconds for that PONG after the PING leaves its output queue. The sender handles available replies before it checks the deadline. If the matching PONG does not arrive in time, the sender closes with code 4004. A responsive peer can stay connected while it waits for a session or data.

The protocol uses application PING because browsers cannot send WebSocket control pings. Caliper App and Caliper Viewer use the same exchange to measure round-trip time. See [Session Timing](../python/viewer.md#session-timing).

When a peer sends [BYE](connection-messages.md#bye), it closes the WebSocket next. See [Close Codes](#close-codes) for the reason and the viewer response.

## Message Types

Every message is one frame, and [Wire Frames](wire-frames.md) defines the frame.

<!-- BEGIN checked messages types -->
| Id | Name | Direction | Sections | Answer |
|---|---|---|---|---|
| `0x0001` | `hello` | client to server | none | `welcome` |
| `0x0002` | `welcome` | server to client | none | |
| `0x0003` | `bye` | either | none | |
| `0x0004` | `error` | either | none | |
| `0x0005` | `ping` | either | none | `pong` |
| `0x0006` | `pong` | either | none | |
| `0x0010` | `sessions` | server to viewer, producer to hub | none | |
| `0x0011` | `attach` | viewer to server | none | `views` or `error` |
| `0x0020` | `views` | producer to viewer or hub, hub to viewer | none | |
| `0x0021` | `subscribe` | viewer to producer or hub, hub to producer | none | `view_reply` |
| `0x0022` | `unsubscribe` | viewer to producer or hub, hub to producer | none | |
| `0x0023` | `view_request` | viewer to producer or hub, hub to producer | none | `view_reply` |
| `0x0024` | `view_reply` | producer to viewer or hub, hub to viewer | none | |
| `0x0030` | `snapshot` | producer to viewer or hub, hub to viewer | `data`, then optionally `aux` | |
| `0x0031` | `series` | producer to viewer or hub, hub to viewer | `values` | |
| `0x0040` | `event` | viewer to producer or hub, hub to producer | none | |
| `0x0050` | `controls` | producer to viewer or hub, hub to viewer | none | |
| `0x0051` | `control` | viewer to producer or hub, hub to producer | none | `control_reply` |
| `0x0052` | `control_reply` | producer to viewer or hub, hub to viewer | none | |
| `0x0060` | `selection` | producer to viewer or hub, hub to viewer | none | |
<!-- END checked messages types -->

The types from `0x0050` are additions of 3.1. A sender sends CONTROLS, CONTROL and CONTROL_REPLY only to a peer that announced the capability `controls`. It sends SELECTION only to a peer that announced `selection` ([Versioning](#versioning)). Type 0 is never sent. A known message sent in the wrong direction, or before HELLO and WELCOME, is a protocol error (4000). A receiver ignores a message of an unknown type.

These pages define the messages:

- [Session Messages](connection-messages.md): `hello`, `welcome`, `bye`, `error`, `ping`, `pong`, `sessions` and `attach`.
- [Data Messages](data-messages.md): `views`, `snapshot`, `series` and `event`, and the rules for events.
- [Data View Messages](data-view-messages.md): `subscribe`, `unsubscribe`, `view_request` and `view_reply`, and the rules for data views.
- [Run Control Messages](run-control-messages.md): `controls`, `control` and `control_reply`, and the rules for controls.
- [Linked Selection Messages](linked-selection-messages.md): `selection` and the rules for item spaces.
- [Caliper Net 3.2](wire-protocol-3-2.md): scenes, GPU programs, programmable graphics resources, `text_params`, and `interpretation`.

## Flow Control

A slow viewer cannot block a producer, and a connection never blocks training. These rules apply:

- A producer takes no snapshot of a view that no subscription names. With no subscription at all, a call costs one check, as in the local live protocol.
- `caliper.serve()` keeps the last published snapshot for each [resolved data view](data-view-messages.md#subscribe) of a source. A new subscriber can receive it before the next training step.
- A producer retains appended series values whether or not anyone subscribes, so a late viewer receives the whole curve as backfill. It does not synchronize with its device to do this. It retains at least 4096 values per series.
- A sender hands one data message (SNAPSHOT or SERIES) at a time to its socket. It chooses the next message only after the previous one drains. A message that is not yet handed over is pending.
- Per connection, a sender keeps at most one pending snapshot per subscription, and a newer snapshot replaces it. A viewer with one subscription per view has one pending snapshot per view.
- Series values merge into one pending SERIES message per subscription, and no value is dropped. A message that would exceed 262,144 values is split.
- Control messages, which are every type but SNAPSHOT and SERIES, go in order and before pending data. Among pending data, series go before snapshots, and subscriptions take turns.
- A newer CONTROLS replaces an unsent older one. A newer SELECTION of an item space replaces an unsent older one of the same space.
- A producer sends at most `max_rate` messages per second for each subscription. The data of a step at which the run holds goes out at once.
- A hub applies the same rules on each viewer connection, so one slow viewer does not slow the others or the producer.

## Resource Limits

<!-- BEGIN checked wire_protocol base-resource-limits -->
| Constant | Value | Meaning |
|---|---|---|
| `CALIPER_NET_MAX_FRAME_BYTES` | 67,108,864 (64 MiB) | The largest frame |
| `CALIPER_NET_MAX_META_BYTES` | 1,048,576 (1 MiB) | The largest metadata |
| `CALIPER_NET_MAX_SECTIONS` | 8 | Sections in a frame |
| `CALIPER_NET_MAX_JSON_DEPTH` | 16 | Nesting of the metadata |
| `CALIPER_NET_NAME_MAX` | 63 | Bytes of a view, source or dim name |
| `CALIPER_NET_SESSION_ID_MAX` | 63 | Bytes of a session id |
| `CALIPER_NET_TOKEN_MIN` | 22 | Characters of a session token, at least |
| `CALIPER_NET_TOKEN_MAX` | 128 | Characters of a session token, at most |
| `CALIPER_NET_MAX_VIEWS` | 256 | Views in a session |
| `CALIPER_NET_MAX_SOURCES` | 64 | Sources of a view |
| `CALIPER_NET_MAX_DIMS` | 8 | Dims of a source |
| `CALIPER_NET_MAX_SUBSCRIPTIONS` | 256 | Subscriptions on a connection |
| `CALIPER_NET_MAX_STATS` | 64 | Entries of `stats` |
| `CALIPER_NET_DEFAULT_MAX_EXTENT` | 512 | Default `max_extent` |
| `CALIPER_NET_LIMIT_MAX_EXTENT` | 4,096 | Largest `max_extent` |
| `CALIPER_NET_DEFAULT_MAX_POINTS` | 100,000 | Default `max_points` |
| `CALIPER_NET_LIMIT_MAX_POINTS` | 1,000,000 | Largest `max_points` |
| `CALIPER_NET_MAX_BINS` | 65,536 | Bins of a histogram |
| `CALIPER_NET_SERIES_RETAIN_MIN` | 4,096 | Series values a producer retains, at least |
| `CALIPER_NET_SERIES_MAX_VALUES` | 262,144 | Values in one SERIES message |
| `CALIPER_NET_MAX_EVENT_INDICES` | 32,768 | Entries of an event's index list |
| `CALIPER_NET_DEFAULT_RATE_HZ` | 60 | Default `max_rate` |
| `CALIPER_NET_LIMIT_RATE_HZ` | 240 | Largest `max_rate` |
| `CALIPER_NET_MAX_QUEUED_EVENTS` | 256 | Unread events a producer keeps per open connection and in one shared queue for closed connections |
| `CALIPER_NET_HANDSHAKE_TIMEOUT_MS` | 10,000 | Wait for HELLO or WELCOME |
| `CALIPER_NET_PING_INTERVAL_MS` | 20,000 | Interval between PING messages |
| `CALIPER_NET_PONG_TIMEOUT_MS` | 20,000 | Wait for the matching PONG |
| `CALIPER_NET_IDLE_TIMEOUT_MS` | 30,000 | Legacy default for callers |
| `CALIPER_NET_MAX_PARAMS` | 64 | Parameters of a session (3.1) |
| `CALIPER_NET_MAX_ACTIONS` | 64 | Actions of a session (3.1) |
| `CALIPER_NET_MAX_CHOICES` | 64 | Choices of a `choice` parameter (3.1) |
| `CALIPER_NET_TEXT_MAX` | 1,024 | Bytes of a `help` text, a reply's `message` or `details_error` (3.1) |
| `CALIPER_NET_PARAM_TEXT_MAX` | 4,096 | UTF-8 bytes of a free-text parameter value under `text_params` |
| `CALIPER_NET_CONTROL_RATE_HZ` | 30 | `set` requests a viewer sends per parameter per second, at most (3.1) |
| `CALIPER_NET_ACTION_WAIT_MS` | 600,000 | A queued action that has not started by then is answered `timeout` (3.1) |
| `CALIPER_NET_MAX_ITEM_SPACES` | 16 | Item spaces of a session (3.1) |
| `CALIPER_NET_MAX_DETAIL_ITEMS` | 32 | Items in a selection's details (3.1) |
| `CALIPER_NET_MAX_DETAIL_FIELDS` | 16 | Fields in a selection's details (3.1) |
| `CALIPER_NET_DETAIL_TEXT_MAX` | 256 | Bytes of a string in a selection's details (3.1) |
| `CALIPER_NET_DETAILS_TIMEOUT_MS` | 2,000 | The time the details function of the script has (3.1) |
| `CALIPER_NET_REPLY_WAIT_MS` | 60,000 | A hub answers a CONTROL `timeout` when the producer has not answered it by then (3.1) |
| `CALIPER_NET_RELEASE_GRACE_MS` | 10,000 | Legacy constant. By default, a route holds a pause until resume or route removal. |
| `CALIPER_NET_ORDER_WAIT_MS` | 2,000 | Legacy constant. Earlier data precedes pause without an elapsed limit. |
| `CALIPER_NET_INTERPRET_MAX_BYTES` | 262,144 | Serialized JSON byte cap for an `interpretation` request or result object |
| `CALIPER_NET_INTERPRET_STRING_MAX` | 4,096 | UTF-8 bytes of a string inside an `interpretation` payload |
<!-- END checked wire_protocol base-resource-limits -->

With the defaults, a heatmap snapshot is at most 1 MiB, an image snapshot is at most 1 MiB, and a 2-D points snapshot with values is at most 1.2 MB.

When a viewer connection closes, the producer moves its unread events into one shared queue for closed connections with their arrival order. That queue holds at most `CALIPER_NET_MAX_QUEUED_EVENTS` (256) events and drops the oldest event by arrival order when full. A script reads unread events from open connections and from the closed queue in arrival order.

## Versioning

The major version is 3. The default wire minor version is 1 (`CALIPER_NET_PROTOCOL_MINOR`), and minor version 2 (`CALIPER_NET_MINOR_3_2`) covers the 3.2 extensions in [Caliper Net 3.2](wire-protocol-3-2.md). Both numbers sit in the header of every frame. These rules apply:

- A receiver that sees another major version closes with code 4001 and sends nothing else. The close reason may say which major version it speaks.
- Within major 3, a receiver ignores message types, metadata keys, capabilities, frame flags and sections it does not know. A minor version only adds such things and never changes the meaning of existing ones.
- A sender uses an addition only when the peer knows it. The peer announces support with its capabilities in HELLO or WELCOME. A flag that changes how a frame decodes goes out only after a capability announced it.
- Capabilities are strings in HELLO, WELCOME and the session list. Version 3.0 defines `events` and reserves `arrow_ipc`. Version 3.1 defines `controls` and `selection`. [Caliper Net 3.2](wire-protocol-3-2.md) defines the 3.2 capabilities from the [Header Listing](#header-listing).
- A viewer and a hub announce what they understand. A producer and a hub announce what they implement.
- A capability counts for a connection from its handshake. Only the capabilities `programs`, `resources` and `interventions` of a producer can start and end later, and the session list states the [change](connection-messages.md#capability-change). A peer keeps what it announced at the handshake, thus the other peer needs no new announcement from it.

Version 3.1 adds two groups of features:

- [Controls](run-control-messages.md#controls), under the capability `controls`: the messages CONTROLS, CONTROL and CONTROL_REPLY, and the key `control` of WELCOME.
- [Linked selection](linked-selection-messages.md#linked-selection), under the capability `selection`: the message SELECTION, the key `items` of a source dim and of a series view in VIEWS, and the keys `space` and `items` in the detail of a select event.

Version 3.2 extends controls with four capabilities over `CONTROLS`, `CONTROL`, and `CONTROL_REPLY` frames ([Caliper Net 3.2](wire-protocol-3-2.md#control-extensions)):

- `text_params`: Adds parameter type `text` (`CALIPER_NET_PARAM_TEXT`) for valid UTF-8 strings up to `CALIPER_NET_PARAM_TEXT_MAX` (4,096 bytes) without NUL characters.
- `interpretation`: Adds `CONTROL` op `interpret` (`CALIPER_NET_OP_INTERPRET`) with structured metadata `interpretation = {version: 1, method, params}` and `CONTROL_REPLY` `result` objects capped at `CALIPER_NET_INTERPRET_MAX_BYTES` (262,144 bytes). A producer returns `queued` at once and sends one deferred `ok` or `error` reply with the same `request_id`.
- `finished_runs`: Adds run state `finished` to CONTROLS. A sender uses `paused` instead when its peer or hub path does not announce this capability.
- `session_control`: Adds the key `control` to [CONTROLS](run-control-messages.md#control-permissions). The value false tells a viewer that its session refuses control, also behind a hub that allows it. A sender omits the key when its peer does not announce this capability.

## Wire Colormaps

Snapshots and scene updates select colormaps by integer ID. The live entries in `tools/colors/shared_colors.json` match the `CALIPER_NET_COLORMAP_*` constants in `sdk/c/include/caliper/live_net.h`.

<!-- BEGIN generated wire_protocol live-wire-colormaps -->
| Id | Name | Constant |
|---|---|---|
| 0 | `viridis` | `CALIPER_NET_COLORMAP_VIRIDIS` |
| 1 | `magma` | `CALIPER_NET_COLORMAP_MAGMA` |
| 2 | `rdbu` | `CALIPER_NET_COLORMAP_RDBU` |
| 3 | `greys` | `CALIPER_NET_COLORMAP_GREYS` |
| 4 | `cividis` | `CALIPER_NET_COLORMAP_CIVIDIS` |
| 5 | `inferno` | `CALIPER_NET_COLORMAP_INFERNO` |
| 6 | `plasma` | `CALIPER_NET_COLORMAP_PLASMA` |
| 7 | `turbo` | `CALIPER_NET_COLORMAP_TURBO` |
| 8 | `twilight` | `CALIPER_NET_COLORMAP_TWILIGHT` |
| 9 | `coolwarm` | `CALIPER_NET_COLORMAP_COOLWARM` |
| 10 | `batlow` | `CALIPER_NET_COLORMAP_BATLOW` |
| 11 | `vik` | `CALIPER_NET_COLORMAP_VIK` |
| 12 | `roma` | `CALIPER_NET_COLORMAP_ROMA` |
| 13 | `oslo` | `CALIPER_NET_COLORMAP_OSLO` |
| 14 | `lajolla` | `CALIPER_NET_COLORMAP_LAJOLLA` |
| 15 | `berlin` | `CALIPER_NET_COLORMAP_BERLIN` |
<!-- END generated wire_protocol live-wire-colormaps -->

It also adds the error codes `forbidden`, `unknown_control`, `bad_value`, `timeout` and `action_failed`, which only CONTROL_REPLY carries. A peer uses each addition, including the new keys of 3.0 messages, only with a peer that announced its capability. A peer decides by capabilities and never by the minor version alone. Thus an implementation may report minor 1 before it implements both capabilities.

Every 3.0 message keeps its meaning and its encoding. As a result, a 3.0 peer and a 3.1 peer work together in both directions without the additions:

<!-- by hand: The Versioning rules for HELLO and WELCOME determine these examples. The capability names come from sdk/c/include/caliper/live_net.h. -->
| Viewer | Server | What happens |
|---|---|---|
| 3.0 | `caliper.serve()` of 3.1 | The viewer announces neither capability, so it receives no CONTROLS or SELECTION and no `items` in VIEWS |
| 3.1 | `caliper.serve()` of 3.0 | WELCOME announces neither capability, so the viewer shows no controls and sends no item ids |
| 3.1 | A 3.0 hub with a 3.1 producer | The WELCOME of the hub announces neither capability, so neither the viewer nor the producer uses the additions. The session list may name the capabilities of the producer, but a viewer goes by the WELCOME of the server it is connected to |

## Error Codes

<!-- BEGIN checked wire_protocol base-errors -->
| Code | Meaning |
|---|---|
| `bad_request` | A field is missing or has the wrong type |
| `unknown_session` | ATTACH named a session the server does not hold |
| `unknown_view` | A message named a view the session does not have |
| `unknown_subscription` | VIEW_REQUEST named a `sub` that is not open |
| `bad_data_view` | A data view did not resolve |
| `not_attached` | A viewer of a hub subscribed, or sent CONTROL, before it was attached |
| `unsupported` | A known feature the receiver does not support, such as a section encoding, a pause of a script without a checkpoint, or a CONTROL for a session whose producer lacks `controls` or has ended |
| `limit` | A limit was reached, such as the number of subscriptions |
| `internal` | The producer failed while it computed a data view |
| `forbidden` | The connection may not control: it has a watch token, the hub runs without `--allow-control`, or the server refuses controls |
| `unknown_control` | A CONTROL named a parameter or an action that the script has not registered |
| `bad_value` | A `set` value of the wrong type, a fraction for an `integer`, or a choice that is not listed |
| `timeout` | A queued action did not start within `CALIPER_NET_ACTION_WAIT_MS` |
| `action_failed` | The action raised an error, and the message gives its text |
<!-- END checked wire_protocol base-errors -->

## Security

Network streaming stays on the local machine, on the loopback interface and with the session token. A server listens on 127.0.0.1 only. Before every upgrade, it checks the `Host` header, the `Origin` header, and the session token. The token appears in a URL, so it can reach the history of a browser. It protects against other pages and other users on the machine, but not against someone who can read the files of the user. The server of a run makes its watch token and its control token independently, thus nobody can compute one from the other. `caliper serve` makes its control token and the watch token of its printed link in the same way. A connection with the watch token changes nothing in the run. A connection with the control token may control it, unless the script turns controls off.

The stream carries data, viewer events and, from 3.1, control requests. It never carries host commands or the command layer, and no message carries code. In version 3.1, a `set` or `run` CONTROL names only a parameter or an action that the script registered, matched exactly. The producer checks and clamps every value, and a registered action takes no argument from the viewer. Under 3.2 capabilities, CONTROL also accepts intervention and interpretation requests with bounded parameters and optional binary inputs ([Control Extensions](wire-protocol-3-2.md#control-extensions)). The producer runs registered actions, interventions, model evaluation, and interpretation work at checkpoints on the training thread.

One exception exists in the 3.2 draft: PROGRAM, under the capability `programs`, carries the WGSL source of a GPU program. A producer that announces `programs` runs the program only on the GPU after sandbox checks, never on the CPU. It binds every tensor read-only ([Caliper Net 3.2](wire-protocol-3-2.md#gpu-programs-and-interventions)). A hub forwards controls only when it starts with `--allow-control`, only from a connection with its control token, and only to the producer of the session of the viewer.

## Golden Frames

The folder `tests/support/fixtures/wire_v3` holds test data that every codec implementation decodes in its own tests:

- **C++ (`NetSource` and hub):** `src/protocol/net/wire.cpp`, `src/protocol/net/wire_controls.cpp`, `src/protocol/net/wire_programs.cpp`, `src/protocol/net/wire_scene.cpp`, and `src/protocol/net/wire_timelines.cpp`.
- **Caliper Py (`caliper`):** `sdk/python/caliper/_wire.py`, `sdk/python/caliper/_wire_frame.py`, `sdk/python/caliper/_wire_messages.py`, `sdk/python/caliper/_wire_dataview.py`, `sdk/python/caliper/_wire_controls.py`, `sdk/python/caliper/_wire_scenes.py`, `sdk/python/caliper/_wire_programs.py`, and `sdk/python/caliper/_wire_recordings.py`.
- **Caliper JS** uses `sdk/js/protocol/` for `codec.ts`, `frame.ts`, `messages.ts`, `controls.ts`, `param-text.ts`, `scenes.ts`, `programs.ts` and `timelines.ts`.

<!-- by hand: The generator docstrings in tests/support/fixtures/wire_v3/gen*.py list the fixture families. -->
| File | Contents |
|---|---|
| `<name>.bin` | The bytes of one frame of a 3.0 sender, with minor 0 in its header |
| `<name>.json` | What a decoder must find: the header fields, `section_lengths`, `meta_offset`, the metadata object, and for each section its name, dtype, shape, offset, length and values |
| `ping_future.bin, unknown_type.bin` | Frames from a later minor version, with unknown flags, keys and type, which a 3.0 decoder accepts and partly ignores |
| `v3_1/<name>.bin, v3_1/<name>.json` | The frames that 3.1 adds, with minor 1: one for each new message type and op, and 3.0 messages with the keys that 3.1 adds |
| `v3_2/<name>.bin, v3_2/<name>.json` | The frames that 3.2 adds, with minor 2 ([Caliper Net 3.2](wire-protocol-3-2.md#golden-frames)) |
| `section_encoding/<name>.bin` | One SERIES frame with the optional section key `encoding` absent, `null` and 0. Each decoder gives the same section for the three |
| `invalid/<name>.bin` | A frame every decoder rejects |
| `invalid/expect.json` | For each invalid frame, the reason and the close code |
| `refusals.json` | Messages that the codecs of Caliper Py and Caliper JS refuse in the same words, with the code and the text of each refusal |

The folder has one frame per message type, a few more for sections and options, and a set of frames to reject. The 3.0 frames keep minor 0, as a 3.0 sender wrote them, so an implementation that knows only 3.0 keeps passing. An implementation that encodes a decoded frame again to compare bytes uses the minor version of the frame. It reads `v3_1/` after it implements 3.1. A 3.0 decoder finds those frames well formed, with the new types unknown to it. The [worked example](wire-frames.md#worked-example) decodes one of these frames by hand.

## Header Listing

```c
--8<-- "sdk/c/include/caliper/live_net.h"
```

## Close Codes

The producer decides when a direct run ends. An orderly close or normal interpreter exit sends `normal`. A stop request or interrupt sends `cancelled`. An exception sends `error` with the fault. A second stop requests an abort. The first reason stands.

At close, `caliper.serve()` checks delivery for each attached viewer. For a complete transfer, the final samples, run state and action replies precede BYE. Only BYE `normal` with WebSocket code 1000 confirms completion to the native viewer. The viewer needs both because a replacement also uses 1000 and the connection can fail after BYE.

A close sends queued output in order before BYE and the close frame. An abort discards output that did not start. If a message is incomplete, the socket closes without a close frame because another message cannot replace its tail. Otherwise the sender attempts BYE and the close frame without a wait. The [local result](../development/owners-and-ends.md#connections) keeps the first request and reports delivery separately.

RFC 6455 section 7.4.1 assigns 1000 to a connection that served its purpose and 1001 to a peer that goes away. The receiver reports 1005 for a close frame without a code and 1006 for a connection loss without a close frame. Neither peer sends these codes.

The viewer response applies to Caliper App and Caliper Viewer after the first attachment. Before that attachment, the native viewer reports a connection failure and stops. After a hub restart or socket loss, it tries to reconnect because the producer can [resume the session](../python/stream-links.md#producer-connection). Caliper App does not reconnect to a [managed run](../agents/managed-runs.md#logs-and-files) after its process ends.

The hub keeps the viewer connection open when the producer disconnects. A viewer can announce `session_ends` in HELLO. The hub confirms that capability in WELCOME. With that capability, the run list gives the producer BYE reason in `end` for an `ended` session. Without BYE, the hub reports state `lost` and end `lost`, even after a socket close with code 1000. A producer that resumes its session restores state `live` and clears `end`. A hub that stops sends the run list before its own BYE to each viewer that does not have the end of a session yet.

Older viewers receive `ended` in both cases because their codecs accept only `live` and `ended`. The viewer keeps the last frames in both cases. This state alone cannot confirm a complete transfer.

Caliper JS checks the same BYE and close pairs as the native viewer. A protocol refusal with code 4000, 4001 or 4002 also ends the connection. After other unexpected closes it tries to reconnect.

The table pairs each Caliper Net close code with its [header](#header-listing) name because both peers must use the same value. RFC 6455 section 7.4.1 defines codes 1002 and 1008, which have no Caliper Net name. A fatal ERROR can precede a close without BYE. If a peer already started an error close, shutdown preserves that code.

<!-- by hand: RFC 6455 and sdk/c/include/caliper/live_net.h define the codes. The close paths in _net.py, net_sender.cpp, hub.cpp, ws_connection.cpp and live_net_source.mm determine the reason and response for each event. -->
| Event | Owner | BYE Reason | Close Code | Native Viewer Response |
|---|---|---|---|---|
| Orderly close or interpreter exit | Producer | `normal` | 1000 `CALIPER_NET_CLOSE_NORMAL` | Keeps the last frames. Does not reconnect. |
| First stop or interrupt | Producer | `cancelled` | 1001 `CALIPER_NET_CLOSE_GOING_AWAY` | Keeps the last frames. |
| Exception | Producer | `error` | 1001 `CALIPER_NET_CLOSE_GOING_AWAY` | Keeps the last frames. |
| Owner destruction without close | Producer | `shutdown` if possible | 1001 `CALIPER_NET_CLOSE_GOING_AWAY` | Reconnects. An abort can prevent delivery of both frames. |
| Hub shutdown | Hub | `shutdown` | 1001 `CALIPER_NET_CLOSE_GOING_AWAY` | Reconnects to the hub. |
| Producer sends a normal goodbye to the hub | Producer | `normal` | 1000 `CALIPER_NET_CLOSE_NORMAL` | Stays connected to the hub. Keeps the last frames of the `ended` session. |
| Native sender disconnects from the hub without a run close | Native producer | `shutdown` | 1001 `CALIPER_NET_CLOSE_GOING_AWAY` | Stays connected to the hub. Keeps the last frames of the `ended` session. |
| Loss of the producer connection to the hub | Neither peer | None | None (1006 reported) | Stays connected to the hub. The session can resume. |
| New producer connection for the same live session | Hub, on the old connection | `replaced` | 1000 `CALIPER_NET_CLOSE_NORMAL` | Stays attached to the session. |
| Viewer detaches and closes its socket | Viewer | `normal` | 1000 `CALIPER_NET_CLOSE_NORMAL` | Does not reconnect. The run can continue. |
| Viewer receives a replacement notice | Server | `replaced` | 1000 `CALIPER_NET_CLOSE_NORMAL` | Reconnects. |
| Close without BYE | Server | None | 1000 `CALIPER_NET_CLOSE_NORMAL` or 1001 `CALIPER_NET_CLOSE_GOING_AWAY` | Reconnects. |
| Close frame without a status code | Peer | None or prior BYE | None (1005 reported) | Reconnects. |
| Crash or socket loss before the close frame | Neither peer | None or prior BYE | None (1006 reported) | Reconnects even after BYE `normal`. |
| [Upgrade refusal](#upgrade-request) | Server | None | None (HTTP response) | Reports the refusal and stops. |
| Fatal error with BYE | Peer that detects the error | `error` | Code of the error | Stops for 4001 or 4002. Otherwise reconnects. |
| WebSocket protocol error | WebSocket receiver | None | 1002 | Reconnects. |
| Text message | Receiver | None | 1003 `CALIPER_NET_CLOSE_UNSUPPORTED_DATA` | Reconnects. |
| [Request or ping flood](../python/stream-links.md#resource-limits) fills the reply queue | Peer with the full queue | None | 1008 | Reconnects. |
| Message too large or [frame decoding](wire-frames.md#frame-decoding) step 5 fails | Receiver | None | 1009 `CALIPER_NET_CLOSE_TOO_BIG` | Reconnects. |
| Caliper Net protocol error | Receiver | None | 4000 `CALIPER_NET_CLOSE_PROTOCOL_ERROR` | Reconnects. |
| Incompatible major version | Receiver | None | 4001 `CALIPER_NET_CLOSE_UNSUPPORTED_MAJOR` | Reports the version error and stops. |
| Refusal of the client role | Server | None | 4002 `CALIPER_NET_CLOSE_ROLE_REFUSED` | Reports the refusal and stops. |
| Missing HELLO or WELCOME | Peer that awaits the message | None | 4003 `CALIPER_NET_CLOSE_HANDSHAKE_TIMEOUT` | Caliper App waits for the first WELCOME without a deadline. Other viewers stop on the first attempt. An attached viewer reconnects. |
| No PONG with the same nonce | Peer that sent PING | None | 4004 `CALIPER_NET_CLOSE_IDLE_TIMEOUT` | Reconnects. |
| Server at its connection limit | Server | None | 4005 `CALIPER_NET_CLOSE_SERVER_FULL` | Stops on the first attempt. Reconnects after a previous attachment. |
