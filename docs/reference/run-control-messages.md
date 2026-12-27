---
kind: reference
---

# Run Control Messages

This page defines the [Caliper Net](wire-protocol.md) version 3.1 messages and rules that a viewer uses to control an active script.

## Controls

Controls let a viewer reach back into the running script. A viewer can pause, resume and single-step the training loop, change the parameters the script registered, and run the actions the script registered. They travel on the stream, so they work while a notebook cell runs and the kernel cannot read widget messages. Controls are the capability `controls` of 3.1. Interventions on a model, such as an ablation of a head or steering along a direction, are not part of 3.1.

### Checkpoint

A script opts in when it calls a checkpoint in its training loop, once per step, on its training thread (`caliper.step()` in Caliper Py). The checkpoint is the only safe point, because only there does the producer apply parameter values, run actions or hold the loop. At each checkpoint, the training thread does these things in this order:

1. It sets every pending parameter value, in the order of registration of the parameters.
2. It runs the queued actions one at a time, in the order the producer accepted them.
3. It waits, when the run pauses here. While it waits, it sets parameter values and runs actions as they arrive, until a `resume` or a `step` releases it.

The checkpoint belongs to the step whose data the script sent before it. The step number goes up only when the script goes on. Thus each run state, each action and each evaluation of a waiting checkpoint has the step of the newest data.

A waiting checkpoint stays interruptible, so the person who runs the script can still stop it, for example with Ctrl-C or the interrupt of a notebook. After such an interrupt, the run is no longer paused. A pause also ends when its last transport route closes. By default, controller absence does not release a pause while a route remains. A viewer can reconnect and resume the run. A C++ caller can set an explicit controller absence grace with `Session::set_release_grace_ms(ms)`. Its expiry resumes the run.

### Pause, Resume and Step

| State | Meaning |
|---|---|
| `none` | The script has called no checkpoint yet. `pause` and `step` get the error `unsupported` |
| `running` | The loop runs |
| `pausing` | A pause was requested, and the training thread has not reached a checkpoint yet, or it runs the GPU programs of the held step in that checkpoint before it reports `paused` |
| `paused` | The training thread waits in a checkpoint |
| `finished` | The managed run holds the final model for evaluations. This state requires the `finished_runs` capability, and other peers receive `paused` |
| `stepping` | The loop runs `steps_left` more steps and then pauses |

`pause` makes a running or stepping run `pausing`, and `paused` at its next checkpoint. `resume` makes the run `running` and releases a waiting checkpoint. `step` with `count` n lets the loop run n steps. The loop pauses at the n-th checkpoint after the one it waits in, or, from `running`, after n more checkpoints. A `pause` of a run that is already pausing or paused changes nothing, and neither does a `resume` of a running one. The producer answers all three `ok` at once, and the new state reaches every viewer in CONTROLS.

#### What a viewer may rely on when a run pauses

After Pause or Step, the CONTROLS that reports `paused` follows the earlier data on the same connection. This applies to direct viewers and viewers of a hub. The producer records the series boundary at the start of the checkpoint wait. It sends the held state after the earlier snapshots and series values for the subscribed views leave the producer. Later series values do not extend the wait. During this wait, the producer sends the data of a subscription at once, because its `max_rate` would delay the held state. This order also applies to the final control flush.

Python can run due GPU programs before the checkpoint reports `paused`. A program that already ran at that step keeps its output. The checkpoint can report `paused` before a program produces output if no controller is attached or a program cannot complete. For example, the program can have a missing input, an error or an outstanding input request. Python can try those programs again while the checkpoint waits. Piece resources can also arrive after `paused` when the link has a full backlog.

The C++ checkpoint runs the step's due GPU programs after the pause returns. Their output can follow the held state. The earlier snapshots and series values still precede it.

The viewer shows “Waiting for data before pause.” in its status line while the run reads `pausing`. Its **Stop** sends `resume` through the existing controls. The viewer shows “Stop requested.” until the producer confirms the result, then “Stopped.” Device copies stay owned by the ring until they complete, even after cancellation.

When a wait starts, the producer writes a notice on its terminal status stream. The notice is “Waiting for data before pause.”, “Waiting for device copies.”, or “Waiting for a controller.” Each terminal notice includes “Press CTRL+C to quit”. These notices do not use the protocol output stream.

A hub sends a run state to each viewer after the data it received before that state for that viewer. The hub has no time limit for this wait. If a newer snapshot replaces a pending snapshot, the hub sends the newer snapshot before the run state. A snapshot too large for a custom queue stays pending until a replacement or cancellation. Later series values do not extend the wait. This order does not apply to resources or scene updates. The hub can send a CONTROL_REPLY, a SELECTION or a VIEWS message while the run state waits.

- A series view then holds every value up to that step. A snapshot view holds the snapshot of that step, because the step that ends in a hold takes one snapshot of each view at any rate. The view can hold an earlier snapshot in two cases. The script did not call the view in that step, or the pause arrived after the call.
- Separate connections have no order between them. A viewer may draw a view from one connection and show the run state from another, as the WebAssembly views of the element do. It can read `paused` a moment before that view has drawn its last data, and it holds the same data after that data arrives.
- A viewer that subscribes while the run pauses receives retained series values and any retained snapshot of that resolved data view at once. A data view with no retained snapshot waits until the run resumes. The script computes new snapshots only during its view calls.

### Parameters

A parameter is a named value that the script registers with a type and, for a number, a range. The script reads it. A viewer shows a slider or field (`number`, `integer`), a toggle (`boolean`), a menu (`choice`), or a text field (`text`, capability `text_params`). On `set`, the producer does these steps:

1. It finds the parameter by its exact name, or answers `unknown_control`.
2. It checks the value. A `number` must be a finite number. An `integer` must be a whole number, such as 64 or 64.0, of magnitude at most 2<sup>53</sup>. A `boolean` must be `true` or `false`, and a `choice` must be one of `choices`. A `text` value must be valid UTF-8 without NUL, at most 4,096 bytes (`CALIPER_NET_PARAM_TEXT_MAX`). The producer answers any other value `bad_value`.
3. It clamps a `number` or an `integer` to `min` and `max`.
4. It answers `ok` with the clamped value.
5. Before the first checkpoint of the script, it sets the value at once. After that, it records the value as `pending`, replaces an earlier pending value, and sets it at the next checkpoint. For a paused run, that is the checkpoint it waits in.
6. It sends CONTROLS to every viewer, with the pending value and again with the new value after it is set.

When the script changes a value itself, the producer announces it the same way.

### Actions

An action is a function that the script registered under a name. A viewer can only request that it runs. It sends no code and no argument. On `run`, the producer finds the action by its exact name, or answers `unknown_control`. It then queues a run unless a run of the action is already queued. It answers `queued` and announces `queued` true in CONTROLS. A request for an action whose run is already queued joins that run and receives its result too.

Queued runs start at checkpoints, one at a time, in the order the producer accepted them. CONTROLS shows each as `running` while it runs. While the state is `none`, runs stay queued, and a viewer shows that they wait for a checkpoint. A run that has not started 10 minutes after the producer queued it (`CALIPER_NET_ACTION_WAIT_MS`) is dropped and answered `timeout`. When the action returns, each requester gets `ok` with the result text of the action. When it raises an error, each requester gets `action_failed` with the text of the error. The producer never interrupts a running action. A run of an action that the script removes before it starts is answered `unknown_control`.

### Ordering

A producer handles the CONTROL messages of one connection in the order they arrive, and those of several connections in the order it receives them. For a parameter, the latest accepted value wins. Actions run one at a time in the order the producer accepted them. At most one run of each action waits, so at most 64 runs wait. CONTROLS merges like VIEWS, and a newer one replaces an unsent older one.

### Control Permissions

A viewer sends CONTROL only when all three of these hold:

- The WELCOME of the server it is connected to announced `controls`.
- That WELCOME set `control` true.
- The session it is attached to lists `controls` among its capabilities.

A viewer that may not control still shows the run state, the parameters and the actions, but it does not let a person change them. A selection is not a control, and every viewer may select. These rules apply to each server:

- **The server of a run**, `caliper.serve()` in Caliper Py and `Session::serve()` in Caliper C++, accepts CONTROL only from a connection with its [control token](wire-protocol.md#roles-and-terms). To a connection with its watch token, WELCOME sets `control` false. The server answers each CONTROL of that connection `forbidden`, except an `interpret` request that only reads. It answers a PROGRAM with the ERROR `forbidden`. A server option makes it refuse the CONTROL of every connection.
- **The hub**, `caliper serve` of Caliper CLI, forwards no control unless it starts with `--allow-control`, which is off by default. Without the option, WELCOME sets `control` false to viewers and producers. The hub answers each CONTROL with `forbidden`, except a read-only `interpret` request.
- **The Caliper API hub**, in Caliper App, accepts the user session token and agent tokens ([Caliper API](../agents/http-api.md#command-origin)). A viewer connected with an agent token only watches. Its WELCOME sets `control` false, and the hub answers its CONTROL with `forbidden` even with `--allow-control`, except a read-only `interpret` request. The hub refuses a HELLO of a producer on an agent token, as `caliper.serve()` refuses producers. A viewer connected with the session token may control as with `caliper serve`.

### Hub Forwarding

A hub that implements 3.1 announces `controls` and `selection` in its WELCOME. It then does these things:

- It forwards the CONTROL of a viewer only to the producer of the session the viewer is attached to. It rewrites `request_id` in both directions as for SUBSCRIBE. It routes each CONTROL_REPLY to the viewer that asked, and it keeps the route of a `queued` reply until the final one.
- It answers a CONTROL with `forbidden` without `--allow-control`, except a read-only `interpret` request. It answers `not_attached` when the viewer is not attached. It answers `unsupported` when the session ends or lacks `controls`, `text_params`, or `interventions`, and `interpret.unsupported` when a peer lacks `interpretation`. It answers `limit` when open controls or routes reach the hub cap, or when the producer queue is busy. When a producer disconnects with open requests, the hub answers them `unsupported`.
- It answers `timeout` itself to a CONTROL that the producer does not answer within 60 seconds (`CALIPER_NET_REPLY_WAIT_MS`). A queued `run` or `interpret` reply gets a hub `timeout` after 10 minutes and 60 seconds (`CALIPER_NET_ACTION_WAIT_MS` plus `CALIPER_NET_REPLY_WAIT_MS`).
- It forwards the CONTROLS and SELECTION of the producer to every viewer of the session that announced the capability, and it merges them like the producer.
- It keeps the latest CONTROLS of each session and its latest SELECTION of each item space. It sends them to a viewer right after the VIEWS of an attachment, and it keeps them after the session ends. A viewer disables the controls of an ended session.

A viewer drops its controls and selections when VIEWS names another session or none.

## `controls`

CONTROLS has no section in 3.1, and under `timelines` (3.2) it may carry an optional `stamp` section. The [message types](wire-protocol.md#message-types) table gives its type id. Each message gives the keys of its metadata. Keys marked optional may be absent. The header of every message follows the [frame layout](wire-frames.md#frame-layout).

| Key | Type | Meaning |
|---|---|---|
| `run` | object | The run state, below |
| `params` | array of objects | Every parameter the script registered, at most 64, in the order of registration |
| `actions` | array of objects | Every action the script registered, at most 64, in the order of registration |

The producer sends CONTROLS right after the VIEWS that confirms an attachment. It sends CONTROLS again, whole, whenever the run state, a parameter or an action changes. A script that registered nothing and called no checkpoint still sends one, with the state `none` and empty lists. The rules for every field are in [Controls](#controls).

| `run` key | Type | Meaning |
|---|---|---|
| `state` | string | `none`, `running`, `pausing`, `paused`, `stepping` or `finished`, as [Pause, Resume and Step](#pause-resume-and-step) describes |
| `step` | integer, optional | The step number of the script at its latest checkpoint, which is the step of the data that the script sent before it. A run that counts its updates is at step 0 before the first one. While the run runs, the producer sends CONTROLS again at most one time each second, so this number can be up to one second old. Paused and finished runs report their current step |
| `steps_left` | integer, optional | While `stepping`, the steps the loop still runs before it pauses |

| Parameter key | Type | Meaning |
|---|---|---|
| `name` | string | 1 to 63 bytes, unique among the parameters |
| `type` | string | `number`, `integer`, `boolean`, `choice`, or `text` (capability `text_params`, valid UTF-8 without NUL, at most 4,096 bytes) |
| `value` | number, boolean or string | The value the script reads now |
| `pending` | as `value`, optional | A value accepted from a viewer that the script reads from the next checkpoint on |
| `min`, `max` | numbers, optional | `number` and `integer`: the range a value is clamped to. Integers for an `integer` |
| `log` | boolean, optional | `number` and `integer`: draw the control on a log scale. Requires `min` greater than 0 and `max` |
| `choices` | array of strings | `choice` only: 1 to 64 distinct strings of 1 to 63 bytes |
| `help` | string, optional | At most 1,024 bytes, for a tooltip |

| Action key | Type | Meaning |
|---|---|---|
| `name` | string | 1 to 63 bytes, unique among the actions |
| `running` | boolean | The action runs now |
| `queued` | boolean | A run of the action waits for a checkpoint |
| `help` | string, optional | At most 1,024 bytes, for a tooltip |

## `control`

CONTROL has no section in 3.1. An `interpret` request for `run.eval` may carry a RAW `f32` `input` section.

| Key | Type | Meaning |
|---|---|---|
| `request_id` | integer (uint32) | Chosen by the viewer, echoed by CONTROL_REPLY |
| `op` | string | `pause`, `resume`, `step`, `set`, `run`, `intervene`, or `interpret` |
| `name` | string | `set`: the name of the parameter. `run`: the name of the action. Matched exactly, byte for byte |
| `value` | number, boolean or string | `set` only: the new value |
| `count` | integer (uint32), optional | `step` only: how many steps the loop runs before it pauses, at least 1. Default 1 |
| `intervene` | object | `intervene` only, under capability `interventions`: exactly one of `{"set": {...}}`, `{"clear": point}`, and `{"clear_all": true}`, at most 262,144 bytes, as [Interventions](#interventions) describes |
| `interpretation` | object | `interpret` only, under capability `interpretation`: `{"version": 1, "method", "params"}`, at most 262,144 bytes (`CALIPER_NET_INTERPRET_MAX_BYTES`), as [Caliper Net 3.2](wire-protocol-3-2.md#control-extensions) describes |

A receiver ignores unrelated op keys, except that it refuses `interpretation` and section `input` on other ops and validates any non-null `name`. The key `args` is reserved for typed action arguments. A viewer sends it only to a producer that announced a capability for it, and 3.1 defines none. A viewer sends CONTROL only as [Control Permissions](#control-permissions) allows. It sends at most 30 `set` requests per second for one parameter, for example while a person drags a slider, and it ends with the value where the drag stops.

A producer or a hub answers a CONTROL from a peer that did not announce `controls` in its HELLO with an ERROR `bad_request`. The ERROR names the request in `in_reply_to` and `request_id`, and the connection stays open.

## Interventions

An intervention changes a module of the model at a step boundary while the run executes. It belongs to the 3.2 draft and its capability `interventions` ([Caliper Net 3.2](wire-protocol-3-2.md#gpu-programs-and-interventions)). Caliper Py announces the capability under `caliper.watch(model)` with or without an optimizer, and during hosted inference. A viewer or hub sends `intervene` and `interventions` only to a peer that announces it. A hub answers an `intervene` to a producer without the capability with CONTROL_REPLY error `unsupported`.

CONTROLS then carries the key `interventions`, an object with these keys:

| Key | Type | Meaning |
|---|---|---|
| `points` | array of objects, optional | At most 4,096 points: `point` and `module` (1 to 255 bytes), `kind` (`module` or `head`), and optionally `head` (uint32), `type` (the module's class, 1 to 63 bytes) and `shape` (at most 8 integers, or null before the first step). A semantic point adds `probe` (its name in the [result of `intervene.points`](mcp-commands.md#model-intervention-commands)), `layer` (an integer from 0) and `pattern` (`softmax` for the attention pattern, and null for each other probe) |
| `active` | array of objects | At most 64 entries, each at most 262,144 bytes, with no unknown keys. Each holds `point`, `op` or `kind` (`ablate`, `add`, `scale`, `clamp`, `patch`, or `steer`), and `state` (`pending`, `active`, or `ended`). Optional keys include op parameters, `from_step`, `until_step`, `since_step` (0 to 2^53 − 1 or null), `error` (up to 1,024 bytes), and `error_code` (1 to 63 bytes) |

The producer includes `points` when a peer attaches and when the point table or tensor shapes change. The producer omits `points` on later CONTROLS messages while the table stays unchanged. When `points` is absent, a receiver keeps the last `points` table of the current session. When `points` is present, its value must be an array, and null or any other type is invalid. A hub puts the latest `points` table into its stored CONTROLS frame for late viewers.

In CONTROL, `set.point` holds 1 to 255 bytes, and `set.op` or `set.kind` selects `ablate`, `add`, `scale`, `clamp`, `patch`, or `steer`. Op fields are `vector`, `coefficient`, `feature`, `multiplier`, `value`, `dictionary`, `positions`, `source_prompt`, and `source_position`. Step bounds `from_step` and `until_step` are integers from 0 to 2^53 − 1 or null, with `until_step` above `from_step`. Five ops are built (`ablate`, `add`, `scale`, `clamp`, `patch`), while `steer` is reserved and gets `intervene.op_reserved` in CONTROL_REPLY. Codecs reject unknown ops, unknown keys, inverted ranges, and objects over 262,144 bytes with ERROR `bad_request`. CONTROL_REPLY answers an `intervene` like other ops.

## `control_reply`

CONTROL_REPLY has no section.

| Key | Type | Meaning |
|---|---|---|
| `request_id` | integer (uint32) | The `request_id` of the CONTROL it answers |
| `op` | string | The `op` of that CONTROL |
| `status` | string | `ok`, `queued` or `error` |
| `name` | string, optional | The `name` of that CONTROL |
| `value` | number, boolean or string, optional | `set` with `ok`: the value the producer accepted, after clamping |
| `message` | string, optional | `run` with `ok`: the result text of the action, at most 1,024 bytes |
| `error` | object, optional | With status `error` only: `{"code", "message"}` (`message` optional, at most 1,024 bytes). Uses [error codes](wire-protocol.md#error-codes) or [Refusal Codes](refusal-codes.md) for `intervene` and `interpret` |
| `result` | object, optional | Required for `interpret` with status `ok`, forbidden otherwise: bounded JSON object of at most 262,144 bytes (`CALIPER_NET_INTERPRET_MAX_BYTES`) |

The producer answers each CONTROL with one CONTROL_REPLY, to its sender only. The exceptions are an accepted `run` and a queued `interpret`. The producer answers `queued` at once and sends a final `ok` or `error` later. A failed `run` returns `action_failed`, `timeout`, or `unknown_control`. A refused CONTROL gets `error` at once and changes nothing. A malformed CONTROL, such as one without `request_id`, gets an ERROR `bad_request`, as any malformed message does.
