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

<!-- BEGIN checked messages states -->
| State | Meaning |
|---|---|
| `none` | The script has called no checkpoint yet. `pause` and `step` get the error `unsupported` |
| `running` | The loop runs |
| `pausing` | A pause was requested, and the training thread has not reached a checkpoint yet, or it reads the offered sources and runs the GPU programs of the held step in that checkpoint before it reports `paused` |
| `paused` | The training thread waits in a checkpoint |
| `finished` | The managed run holds the final model for evaluations. This state requires the `finished_runs` capability, and other peers receive `paused` |
| `stepping` | The loop runs `steps_left` more steps and then pauses |
<!-- END checked messages states -->

`pause` makes a running or stepping run `pausing`, and `paused` at its next checkpoint. `resume` makes the run `running` and releases a waiting checkpoint. `step` with `count` n lets the loop run n steps. The loop pauses at the n-th checkpoint after the one it waits in, or, from `running`, `pausing`, or `stepping`, after n more checkpoints. A `pause` of a run that is already pausing or paused changes nothing, and neither does a `resume` of a running one. The producer answers all three `ok` at once, and the new state reaches every viewer in CONTROLS.

#### What a viewer may rely on when a run pauses

After Pause or Step, the CONTROLS that reports `paused` follows the earlier data on the same connection. This applies to direct viewers and viewers of a hub. The producer records the series boundary at the start of the checkpoint wait. It sends the held state after the earlier snapshots and series values for the subscribed views leave the producer. Later series values do not extend the wait. During this wait, the producer sends the data of a subscription at once, because its `max_rate` would delay the held state. This order also applies to the final control flush.

Python can run due GPU programs before the checkpoint reports `paused`. A program that already ran at that step keeps its output. The checkpoint can report `paused` before a program produces output if no controller is attached or a program cannot complete. For example, the program can have a missing input, an error or an outstanding input request. Python can try those programs again while the checkpoint waits. Piece resources can also arrive after `paused` when the link has a full backlog.

The C++ checkpoint runs the step's due GPU programs after the pause returns. Their output can follow the held state. The earlier snapshots and series values still precede it.

The viewer shows “Waiting for data before pause.” in its status line while the run reads `pausing`. Its button **Resume** sends `resume`, which cancels the pause. The viewer shows “Resume requested.” until the producer confirms the result, then “Resumed.” Device copies stay owned by the ring until they complete, even after cancellation.

Caliper Py and Caliper C++ report “Waiting for data before pause.” or “Waiting for a controller.” on stderr when that wait starts. Caliper Py also reports “Waiting for device copies.” when earlier device copies wait. Each terminal notice includes “Press CTRL+C to quit.” and does not use the protocol output stream.

A hub sends a run state to each viewer after the data it received before that state for that viewer. The hub has no time limit for this wait. If a newer snapshot replaces a pending snapshot, the hub sends the newer snapshot before the run state. A snapshot too large for a custom queue stays pending until a replacement or cancellation. Later series values do not extend the wait. This order does not apply to resources or scene updates. The hub can send a CONTROL_REPLY, a SELECTION or a VIEWS message while the run state waits.

- A series view then holds every value up to that step. A snapshot view holds the snapshot of that step, because the step that ends in a hold takes one snapshot of each view at any rate. The view can hold an earlier snapshot in two cases. The script did not call the view in that step, or the pause arrived after the call.
- Caliper Py corrects these two cases for a view that `caliper.offer` registered. When the run pauses, finishes or stops, it reads each subscribed source one more time if the viewer does not hold its newest state. A callable source goes out with the step of the run, and a tensor source goes out with the step of its last `caliper.update`. A tensor that the script passed to a view call stays at its newest snapshot, at most N − 1 steps behind the run, where N is the number of steps between two [passes](../agents/gpu-programs.md#views-in-the-cadence). [Views of a Held Run](../python/tensor-views.md#views-of-a-held-run) gives the reason.
- Separate connections have no order between them. A viewer may draw a view from one connection and show the run state from another, as the WebAssembly views of the element do. It can read `paused` a moment before that view has drawn its last data, and it holds the same data after that data arrives.
- A viewer that subscribes while a run waits in a pause receives retained series values at once. For another view, `caliper.serve()` and a hub send the retained snapshot of that resolved data view at once. Caliper C++ publishes a snapshot at once from its cached audio, tensor, histogram or getter. A subscription with no retained snapshot or cached source receives a snapshot only after the run resumes and calls the view again.

### Parameters

The following rules cover the parameter types of Caliper Net 3.1. The `text_params` capability adds a `text` parameter for free text. Its value can contain up to 4,096 UTF-8 bytes.

A parameter is a named value that the script registered with a type and, for a number, a range. The script reads it. A viewer shows it as a slider or a field (`number`, `integer`), a toggle (`boolean`) or a menu (`choice`). On `set`, the producer does these steps:

1. It finds the parameter by its exact name, or answers `unknown_control`.
2. It checks the value. A `number` must be a finite number. An `integer` must be a whole number, such as 64 or 64.0, of magnitude at most 2<sup>53</sup>. A `boolean` must be `true` or `false`. A `choice` must be one of `choices`. The producer answers any other value `bad_value`.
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

A viewer sends CONTROL only when all four of these hold:

- The WELCOME of the server it is connected to announced `controls`.
- That WELCOME set `control` true.
- The session it is attached to lists `controls` among its capabilities.
- The newest CONTROLS of the session does not have the key `control` with the value false.

A viewer that may not control still shows the run state, the parameters and the actions, but it does not let a person change them. A selection is not a control, and every viewer may select. These rules apply to each server:

- **The server of a run**, `caliper.serve()` in Caliper Py and `Session::serve()` in Caliper C++, accepts CONTROL only from a connection with its [control token](wire-protocol.md#roles-and-terms). To a connection with its watch token, WELCOME sets `control` false. The server answers each CONTROL of that connection `forbidden`, except an `interpret` request that only reads. It answers a PROGRAM with the ERROR `forbidden`. A server option makes it refuse the CONTROL and the PROGRAM of every connection, also those that a hub forwards. The option counts at each request, thus a new setting also counts for an open connection.
- **The hub**, `caliper serve` of Caliper CLI, forwards no control unless it starts with `--allow-control`, which is off by default. Without the option, its WELCOME sets `control` false to viewers and to producers, and the hub answers every CONTROL itself with `forbidden`. With the option, a viewer needs the control token of the hub. The [printed link](shot-and-serve-commands.md#caliper-serve) has a watch token, and the hub answers its connection as without the option. It refuses a HELLO of a producer on this token.
- **The Caliper API hub**, in Caliper App, accepts the user session token and agent tokens ([Caliper API](../agents/http-api.md#command-origin)). A viewer connected with an agent token only watches. Its WELCOME sets `control` false, and the hub answers its CONTROL with `forbidden`, even with `--allow-control`. The hub refuses a HELLO of a producer on an agent token, as `caliper.serve()` refuses producers. A viewer connected with the session token may control as with `caliper serve`.

A session that refuses control states this in the key `control` of [CONTROLS](#controls_1), also through a hub. The producer sends CONTROLS again after a change of the setting, thus an open viewer follows it. WELCOME does not change on an open connection. After a script allows control, a viewer that connected directly during the refusal needs a new connection. A peer without the capability [`session_control`](wire-protocol.md#versioning) does not get the key. Its viewer then learns the refusal from the answer `forbidden`.

### Hub Forwarding

A hub that implements 3.1 announces `controls` and `selection` in its WELCOME. It then does these things:

- It forwards the CONTROL of a viewer only to the producer of the session the viewer is attached to. It rewrites `request_id` in both directions as for SUBSCRIBE. It routes each CONTROL_REPLY to the viewer that asked, and it keeps the route of a `queued` reply until the final one.
- It answers a CONTROL itself with `forbidden` without `--allow-control`, and on a connection with a watch token. It answers `not_attached` when the viewer is not attached. It answers `unsupported` when the producer of the session lacks `controls` or the session has ended. When a producer disconnects with requests still waiting, the hub answers them `unsupported`.
- It answers `timeout` itself to a CONTROL that the producer does not answer within 60 seconds (`CALIPER_NET_REPLY_WAIT_MS`). A `run` that the producer answered `queued` gets its final `timeout` reply from the hub 10 minutes and 60 seconds after the producer queued it (`CALIPER_NET_ACTION_WAIT_MS` plus `CALIPER_NET_REPLY_WAIT_MS`).
- It forwards the CONTROLS and SELECTION of the producer to every viewer of the session that announced the capability, and it merges them like the producer.
- It forwards the key `control` of CONTROLS to a viewer that announced `session_control`. Thus each session behind one hub has its own setting, and WELCOME gives only the setting of the hub. For another viewer, the hub removes the key.
- It keeps the latest CONTROLS of each session and its latest SELECTION of each item space. It sends them to a viewer right after the VIEWS of an attachment, and it keeps them after the session ends. A viewer disables the controls of an ended session.

A viewer drops its controls and selections when VIEWS names another session or none.

## `controls`

CONTROLS has no section, and the [message types](wire-protocol.md#message-types) table gives its type id. Each message gives the keys of its metadata. Keys marked optional may be absent. The header of every message follows the [frame layout](wire-frames.md#frame-layout).

<!-- by hand: No schema declares the CONTROLS metadata keys and their types. -->
| Key | Type | Meaning |
|---|---|---|
| `run` | object | The run state, below |
| `params` | array of objects | Every parameter the script registered, at most 64, in the order of registration |
| `actions` | array of objects | Every action the script registered, at most 64, in the order of registration |
| `control` | boolean, optional | The control setting of the session, with the capability `session_control`. False: the session answers `forbidden` to each request that needs the right to control. Absent or true: WELCOME and the capabilities decide. A producer sends the key only while the session refuses control |

The producer sends CONTROLS right after the VIEWS that confirms an attachment. It sends CONTROLS again, whole, whenever the run state, a parameter, an action or the control setting changes. A script that registered nothing and called no checkpoint still sends one, with the state `none` and empty lists. The rules for every field are in [Controls](#controls).

<!-- by hand: No common declaration specifies the CONTROLS run fields and the step report cadence. -->
| `run` key | Type | Meaning |
|---|---|---|
| `state` | string | `none`, `running`, `pausing`, `paused`, `stepping` or `finished`, as [Pause, Resume and Step](#pause-resume-and-step) describes |
| `step` | integer, optional | The step number of the script at its latest checkpoint, which is the step of the data that the script sent before it. A run that counts its updates is at step 0 before the first one. While the run runs, each producer paces periodic CONTROLS updates on its own interval, thus this number can trail the newest step. Caliper C++ uses a 100 ms interval, and Caliper Py uses a 1 s interval. Paused and finished runs report their current step |
| `steps_left` | integer, optional | While `stepping`, the steps the loop still runs before it pauses |

<!-- by hand: No common schema declares the parameter fields and which values qualify as integers. -->
| Parameter key | Type | Meaning |
|---|---|---|
| `name` | string | 1 to 63 bytes, unique among the parameters |
| `type` | string | `number`, `integer`, `boolean` or `choice` |
| `value` | number, boolean or string | The value the script reads now |
| `pending` | as `value`, optional | A value accepted from a viewer that the script reads from the next checkpoint on |
| `min`, `max` | numbers, optional | `number` and `integer`: the range a value is clamped to. Integers for an `integer` |
| `log` | boolean, optional | `number` and `integer`: draw the control on a log scale. Requires `min` greater than 0 and `max` |
| `choices` | array of strings | `choice` only: 1 to 64 distinct strings of 1 to 63 bytes |
| `help` | string, optional | At most 1,024 bytes, for a tooltip |

With `text_params`, the parameter type can also be `text`. The [parameter rules](#parameters) give the size limit.

<!-- by hand: No schema declares the fields and types of a CONTROLS action entry. -->
| Action key | Type | Meaning |
|---|---|---|
| `name` | string | 1 to 63 bytes, unique among the actions |
| `running` | boolean | The action runs now |
| `queued` | boolean | A run of the action waits for a checkpoint |
| `help` | string, optional | At most 1,024 bytes, for a tooltip |

## `control`

The Type column gives the JSON types in `registry/messages.toml`. An operation can require a key that the message schema marks as optional. CONTROL has no section in 3.1. In 3.2, C++ and Caliper Py also accept the binary `input` section for [`run.eval`](wire-protocol-3-2.md#control-extensions).

<!-- BEGIN checked wire_protocol fields control -->
| Key | Type | Meaning |
|---|---|---|
| `request_id` | integer | The viewer chooses an unsigned 32-bit integer. CONTROL_REPLY returns it. |
| `op` | string | The operation is `pause`, `resume`, `step`, `set`, `run`, `intervene` or `interpret`. |
| `name` | string or null, optional | The `set` operation requires the parameter name. The `run` operation requires the action name. The name must match byte for byte. |
| `value` | number or boolean or string or null, optional | The `set` operation requires a finite number, a boolean or a string. It does not accept null. |
| `count` | integer or null, optional | For `step`, a positive unsigned 32-bit integer gives the number of steps before the next pause. The default is 1. |
| `intervene` | object, optional | Since 3.2. The `intervene` operation requires the `interventions` capability. The object is exactly one of `{"set": {point, op, from_step, until_step}}`, `{"clear": point}` and `{"clear_all": true}`. See [Interventions](#interventions). |
| `interpretation` | object, optional | Since [3.2](wire-protocol-3-2.md#control-extensions). The `interpret` operation requires the `interpretation` capability and an object with `version` (1), `method` and `params`. |
<!-- END checked wire_protocol fields control -->

The receiver checks a non-null `name` for each operation. Only `interpret` accepts the `interpretation` key. The receiver ignores `value`, `count` and `intervene` if they do not belong to the operation. The key `args` is reserved for typed action arguments. A viewer sends it only to a producer that announced a capability for it, and 3.1 defines none. A viewer sends CONTROL only as [Control Permissions](#control-permissions) allows. It sends at most 30 `set` requests per second for one parameter, for example while a person drags a slider, and it ends with the value where the drag stops.

A producer or a hub answers a CONTROL from a peer that did not announce `controls` in its HELLO with an ERROR `bad_request`. The ERROR names the request in `in_reply_to` and `request_id`, and the connection stays open.

## Interventions

An intervention changes a module of the model at a step boundary while the run trains. It belongs to the 3.2 draft and its capability `interventions` ([Caliper Net 3.2](wire-protocol-3-2.md#gpu-programs-and-interventions)). Caliper Py announces the capability under `caliper.watch(model)` with or without an optimizer, and while hosted inference loads. Caliper C++ announces it after `Session::enable_interventions(true)`. A viewer or a hub sends the op `intervene` and the key `interventions` only to a peer that announced it. A hub answers an `intervene` to a producer without the capability with CONTROL_REPLY error `unsupported`.

CONTROLS then carries the key `interventions`, an object with these keys:

<!-- by hand: No schema declares the point and active entry fields in CONTROLS interventions. -->
| Key | Type | Meaning |
|---|---|---|
| `points` | array of objects, optional | At most 4,096 points: `point` and `module` (1 to 255 bytes), `kind` (`module` or `head`), and optionally `head` (uint32), `type` (the module's class, 1 to 63 bytes) and `shape` (at most 8 integers, or null before the first step). A semantic point adds `probe` (its name in the [result of `intervene.points`](mcp-commands.md#model-intervention-commands)), `layer` (an integer from 0) and `pattern` (`softmax` for the attention pattern, and null for each other probe) |
| `active` | array of objects | At most 64 interventions: `point`, `op` (1 to 63 bytes), `state` (`pending`, `active` or `ended`), and optionally `from_step`, `until_step` and `since_step` (integers from 0 to 2^53 − 1, or null) |

The producer includes `points` when a peer attaches and when the point table or tensor shapes change. The producer omits `points` on later CONTROLS messages while the table stays unchanged. When `points` is absent, a receiver keeps the last `points` table of the current session. When `points` is present, its value must be an array, and null or any other type is invalid. A hub puts the latest `points` table into its stored CONTROLS frame for late viewers.

In CONTROL, `intervene.set` takes a point name, a declared `op` or `kind`, optional `from_step` and `until_step` bounds, and the op parameters ([Model Intervention Commands](mcp-commands.md#model-intervention-commands)). If a request sets both bounds, `until_step` must exceed `from_step`. The script implements every declared op except the reserved op. In CONTROL_REPLY, the script refuses a reserved op, an invalid range or an unknown point. CONTROL_REPLY answers an `intervene` as it answers the other ops.

## `control_reply`

The `interpretation` capability extends the reply rules below. If the first reply has status `queued`, one more reply carries `ok` or `error` with the same request ID.

CONTROL_REPLY has no section.

<!-- BEGIN checked messages keys ControlReply -->
| Key | Type | Meaning |
|---|---|---|
| `request_id` | integer | The `request_id` of the CONTROL it answers |
| `op` | string | The `op` of that CONTROL |
| `status` | string | `ok`, `queued` or `error` |
| `name` | string, optional | The `name` of that CONTROL |
| `value` | number, boolean or string, optional | `set` with `ok`: the value the producer accepted, after clamping |
| `message` | string, optional | `run` with `ok`: the result text of the action, at most 1,024 bytes |
| `error` | object | With the status `error` only: `{"code", "message"}`, with a code from the [error codes](wire-protocol.md#error-codes) |
| `result` | object, optional | A successful `interpret` reply includes the result. See [Control Extensions in 3.2](wire-protocol-3-2.md#control-extensions). |
<!-- END checked messages keys ControlReply -->

The producer answers each CONTROL with one CONTROL_REPLY, to its sender only. The exception is an accepted `run`. The producer answers it `queued` at once and answers it again later: `ok` when the action returned, or `error` with `action_failed`, `timeout` or `unknown_control`. A refused CONTROL gets `error` at once and changes nothing. A malformed CONTROL, such as one without `request_id`, gets an ERROR `bad_request`, as any malformed message does.
