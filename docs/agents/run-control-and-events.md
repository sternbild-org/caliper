# Run Control and Events

An agent that uses Caliper MCP (`caliper-mcp`) can add a control to the open blueprint, change a parameter of the script attached to Caliper App, and read app events. This page describes the run commands, their approval rules, the interventions and the command `events.wait`. [Control Commands](../builder/blueprint-format.md#control-commands) describes the commands that edit controls.

Each command open to agents maps to one Caliper MCP tool with the first dot of its name replaced by `_`, such as `run_set_param` and `events_wait`. [Tools](mcp-server.md#tools) says where to read the arguments, the result and the codes of a command.

## Run Commands

The run commands act on the script attached to the app. The app sends control requests through the active viewer connection with the [Caliper Net protocol](../reference/wire-protocol.md). The agent never talks to the script directly, and no request blocks on the script. A value or action reaches the script at its next step, and a `run` event reports the outcome.

[Run Control and Managed Run Commands](../reference/mcp-commands.md#run-control-and-managed-run-commands) lists the arguments. An agent starts with `run.state`, which says whether a script is attached, whether the app can control it and which parameters and actions it has. Then `run.set_param` changes a parameter, `run.action` starts an action, and `run.pause` pauses, resumes or steps the run. `run.eval` evaluates an input on the model without a change of the run. The state, parameter, action and pause commands can also select another run ([Two Runs in One Panel](managed-runs.md#two-runs-in-one-panel)).

`run.set_param` answers before the value applies, because the script takes the value at its next step. The script clamps the value to the range of the parameter. The `run` event of change `param` then carries the value after the clamp. Under `caliper.watch(model, optimizer)`, the next step is the next `optimizer.step()`.

`run.action` answers before the action runs. The text that the action returns, or its error, comes back as a `run` event of change `action`. `run.pause` gives the state at the time of the request. A script pauses only at a step, thus a pause or a step before the first step fails with `run.no_step`.

## Approval Rules

The commands `run.set_param`, `run.action` and `run.pause` have the effect class `run`. Each changes the script. The journal records the request, but a document undo cannot reverse a script action. The mode and your rules determine when the origins `agent` and `mcp` need approval. A run control that a UI piece sends with `cmd.run` always needs a card. A command that needs approval returns an [approval ID](#approval-events) at once. The origins `ui`, `builder` and `api` need no card for these controls. The commands `run.state` and `run.eval` have the effect class `read` and need no card.

The app accepts a viewer control only through a stream that permits control. The hub checks access and reserves the request for the selected producer. The session records the command with origin `viewer`. If the viewer or its script disconnects before the command runs, the command fails with `run.not_attached`. The viewer receives the reason of a refusal as the message of the `forbidden` error. The blueprint viewer token still permits reads only.

<!-- by hand: AgentSettings::draw() in src/app/builder/agent_settings.cpp holds the local names and words arrays. -->
| Mode | A `run` command |
|---|---|
| Ask | Asks for a card |
| Accept edits | Asks for a card |
| Read only | Refused with `command.denied` |
| Allow all | Runs |

The card states the change and the script, such as "Set parameter lr to 0.005 in train.py. The change applies at the next step." Its buttons are `Allow once`, `Allow <words> for this session` (or `Allow always for this session` without a target), `Always allow <words>` (or `Always allow <command>` without a target), and `Deny`. For `run.set_param` and `run.action`, both rule buttons name the target, such as "Allow changes of lr for this session" and "Always allow changes of lr".

The saved rule uses a target key such as `run.set_param:lr` in `agent-permissions.json`. Thus one rule covers one parameter or action rather than the whole command. The key for `run.pause` is the command name. Sliders and buttons in your blueprint send commands through the session queue without a card.

## Run Control Permission

A command fails when no script is attached, when the connection takes no control, or when the script refuses the request. [Managed and Live Runs](../reference/refusal-codes.md#managed-and-live-runs) lists the codes.

A script allows control when it starts its server with `caliper.serve(control=True)`, which is the default. A hub allows control only when you start it with `--allow-control`. Thus you decide at the start of the run, and the agent cannot change it. The shared memory session of `caliper.show` takes no control. The run control needs the network connection that `caliper.watch` starts.

## Read-Only Model Evaluation

The command `run.eval` (`run_eval` in Caliper MCP and `cmd.run("run.eval", ...)` in `ui.luau`) evaluates a custom input tensor on the watched model. The input is a list of values or the name of a source, and a script in `ui.luau` can pass a Luau buffer as the values. A panel that needs only class scores asks for a scores reply, which can also build an occlusion batch or an affine batch on the model device ([Scores Reply](../development/piece-interfaces.md#scores-reply)). A call that holds only the `request_id` of an earlier call polls the retained reply without another forward pass.

For payloads up to `16,384` elements, the builder encodes little-endian IEEE-754 `float32` bytes into base64 chunks of `4,096` bytes (`data_b64`). For larger payloads such as a `3x512x512` tensor (`3 MiB`), the builder sends raw little-endian `float32` bytes as a Caliper Net v3.2 binary `Section` named `"input"` on the `Control` frame.

The default journal records each completed `run.eval` from chat, inline chat, Caliper MCP or Caliper API with its time and origin. The entry keeps the request ID, counts, source and shape when present. It omits the tensor values. Requests from a piece or a person at a window add no entry. As with [session changes](scene-and-state-tools.md#tool-kinds), evaluation leaves undo and redo intact.

During rapid pointer drags, `RunControls` keeps at most one `run.eval` request in flight for each requester and overwrites the pending slot of that requester with the newest input. A request without a key is one requester, and each `key` of a scores request is another ([Requests by Key](../development/piece-interfaces.md#requests-by-key)). As soon as the active reply of a requester arrives, the transport sends the newest pending input of that requester immediately. Rapid UI piece updates thus stay responsive and never trigger `interpret.busy`.

Every completed evaluation publishes live sources on the watched model: `live:eval.input`, `live:eval.output`, and `live:eval.<module>.act`. An evaluation of a classifier can also publish `live:eval.probs` and `live:eval.classification`. An evaluation with `reply: "scores"` publishes only `live:eval.reply`, the tag, the model step and the log-probabilities of each row ([Scores Reply](../development/piece-interfaces.md#scores-reply)). With a `key`, it publishes `live:eval.reply.<key>` in place of `live:eval.reply`, and a checkpoint serves every waiting key at the same model step. A single-sample evaluation also publishes `live:eval.single.*` sources. Batch evaluations leave these sources unchanged, so their shapes and retained steps remain stable. In `LiveCatalog`, 4-D `(B, C, H, W)` feature maps untile to `[C, H, W]` for `sources.tensor(slot)`. Panels can bind those sources beside training views while training plots stay unchanged.

`run.eval` carries `effect = "read"` and shows no review card for any origin or in any mode. The [viewer token](http-api.md#security) does not permit this command. Review cards guard commands that alter the run or the workspace. `run.eval` runs under `torch.no_grad()` and `internal_forward()`. It saves and restores every submodule `training` flag and device RNG state, and it suspends interventions for the pass. It leaves optimizer state, parameter gradients, loss records, training `<module>.act` views, and step count untouched. Input validation bounds every payload, and latest-wins coalescing bounds in-flight work to one request for each requester.

## Intervention Commands

An intervention changes a point of the model at a step boundary during a training or hosted inference run. It can ablate a point, add a vector, scale or clamp a dictionary feature, or patch in the activations of a clean prompt. Caliper Py announces the `interventions` capability under `caliper.watch(model)` with or without an optimizer, and while hosted inference loads. Caliper C++ announces it after `Session::enable_interventions(true)`.

[Model Intervention Commands](../reference/mcp-commands.md#model-intervention-commands) lists the arguments. `intervene.points` finds the points of the model, `intervene.set` sets an intervention on one point, and `intervene.list` shows which interventions wait, apply or ended. `intervene.clear` clears one point or every point.

Each module of `model.named_modules()` is a point, with its dotted name, such as `blocks.0.attn`. A module gives heads when it has an integer attribute `num_heads`, `n_heads` or `n_head`, and one child `nn.Linear` named `out_proj`, `o_proj`, `c_proj` or `proj` whose `in_features` divides by the head count. Each head is then a point `<module>#<h>`, such as `blocks.0.attn#3`. A module of the class `nn.MultiheadAttention` gives no heads, because it never calls its `out_proj`. Multiple `scale` and `clamp` interventions can share a layer on distinct features.

A successful `intervene.set` returns `pending: true`. The script checks the intervention at each checkpoint. It applies the intervention at the next eligible step. If you specify `from_step`, the step number must be at least that value. It removes the intervention when it processes `intervene.clear`. If you specify `until_step`, the intervention applies only to steps below that value.

A controller is a connection that can control the run. When Caliper Py first detects no controllers, it starts a [5-second interval](../reference/limits.md#progress-watchdogs-and-waits). If a check detects a controller, Caliper Py resets the interval. Otherwise, the first check at or after the end of the interval ends all pending and active interventions.

If you start the script and disconnect its only controller, this rule applies. For a [managed run](managed-runs.md), the model runner opens a separate connection. If that connection can still control the run, Detach in Caliper App leaves the interventions in place.

When the attached app detects a change in active interventions, it sends a `run` event with `change: "intervene"`. The event gives the `point`, the `op` and the `step`. An `op` of `null` means that an intervention left the active set.

Only `intervene.set` and `intervene.clear` change the run and follow the [approval rules](#approval-rules). A rule allows one point, with the key `intervene.set:<point>` or `intervene.clear:<point>`, and no rule covers a request to clear all points.

[Model Interventions](../reference/refusal-codes.md#model-interventions) lists the codes of these commands. The codes of the run commands also apply.

A TransformerLens model also gives semantic probes, such as the residual stream before a decoder layer. The entry of such a point names the probe and the layer. The probe of the attention pattern is read-only.

## Intervention Toggle

Blueprint format 4 has no control that binds an intervention, and `control.create` refuses such a target. A piece with a UI script can draw a toggle with `ui.toggle` and send `intervene.set` or `intervene.clear` through `cmd.run`. [Controls](../builder/controls.md#custom-widgets-in-ui-pieces) lists the UI widgets that replace the retired control kinds.

## Events

When the person selects Detach, the session records `app.detach` in the journal.
The `run` event reports `change: "attach"`, `attached: false` and `end: "normal"`.
The next `app` event shows the page without the attachment.

The app keeps a separate history for each kind in one ring. The command `events.wait` returns the events after a cursor, and a call can select kinds and panels. An agent waits for an event after a change, and it does not poll the state. [Event Stream Commands](../reference/mcp-commands.md#event-stream-commands) lists the arguments. The table below lists the kinds, and the output schema of the tool `events_wait` describes each key.

On the first call, omit both `session` and `cursor`. On each later call, pass both values from the previous result. The cursor advances past every event that the call examined, including events outside the filter. The result reports gaps for the requested kinds and indicates whether more matches remain. A gap can span events that other kinds still retain.

Each workspace session numbers its events from 1. A cursor thus has a meaning only in its own session. If the session ID is absent or different, the command returns `events.other_session` with the current identity in `error.session`. Then read again without a cursor.

The call returns immediately if an event matches. Otherwise the caller waits while other commands run. A call can follow the events without a deadline, because a job can take an unknown time. A disconnect releases this wait. For other calls, the app honors the requested wait time after the frame thread takes the request. An event without a panel never matches a call that selects panels. Hovers never enter the ring.

A call can also ask for a snapshot of the [pending approvals, jobs and app state](../reference/wire-protocol.md#command-events). A snapshot returns immediately and replaces the read after a cursor. It ignores the event limit because it must be complete.

<!-- BEGIN generated event kinds -->
| Kind | Cause | Fields |
|---|---|---|
| `pick` | A click on an item of a scene, or `selection.set` | `entity`, `primitive`, `index`, `row_id`, `position`, `pixel`, `fields`, `program`, `item`, `step`, `annotation`, `instrument` |
| `select` | A selection in a scene, made or cleared | `entities`, `truncated`, `instrument` |
| `control` | The session accepted a run control, a person completed an edit or `control.set` set a value | `control`, `bind`, `value`, `key`, `instrument` |
| `run` | The attached script changed | `change`, `state`, `step`, `name`, `value`, `status`, `text`, `attached`, `script`, `run`, `parent`, `exit_code`, `end`, `error`, `point`, `op` |
| `blueprint` | A command changed the open blueprint | `command`, `event`, `instrument` |
| `approval` | A command requests approval or its card closes | `approval`, `command`, `state`, `target`, `reason`, `replacement` |
| `program` | A program changed its state or issued a warning ([GPU Programs](gpu-programs.md#program-events)) | `program`, `change`, `host`, `half`, `pass`, `code`, `message`, `line`, `column`, `instrument` |
| `state` | A state variable changed | `state`, `value`, `previous`, `writer`, `instrument` |
| `cursor` | The time cursor changed | `change`, `step`, `first`, `latest`, `playing`, `speed` |
| `chat` | An item of the side chat conversation appeared or changed its status, or the header of the chat changed ([Conversation Commands](side-chat.md#conversation-commands)) | `state`, `stamp` |
| `job` | The job system reports a change | `job`, `label`, `state`, `progress`, `message`, `reason`, `end`, `command`, `result`, `code`, `where` |
| `app` | The page, instrument, workspace or attachment changes | `page`, `workspace`, `instrument`, `attached`, `attachment`, `run` |
| `session` | The session ended. It is the last event of the session | `end`, `reason` |
| `window` | The local window applies an action. A permission change reports only `window.permissions`. | `command`, `link` |
<!-- END generated event kinds -->

A terminal `run` event with `change` equal to `runner` includes `end`. A successful exit gives `normal`. An error gives `error`, and a signal from outside the runner gives `lost`. If the runner must terminate the process after `run.stop`, the event gives `cancelled`. A workspace close that stops the run gives `shutdown`. The field `exit_code` retains the process result.

A pick in a scene panel has the panel id in `panel` and the name of the scene in `view`. A pick or a selection in a live view outside a blueprint has `panel` null. A selection with an empty list of entities means that the selection was cleared.

The key `fields` of a `pick` event holds the pick fields of the item, such as `row`, `column`, `x`, `y`, `z`, `value` and `step` for a surface ([Pick Fields](../builder/scene-entities.md#pick-fields)). The key `annotation` is set when the pick hit a label or a marker. A move of the cursor by play or by a new live step adds no event.

A `pick`, `select`, `control` or `state` event names in `instrument` the instrument of its panel, control or state, because two shown instruments can use the same IDs. The key is absent for a blueprint without a saved instrument, for a parameter, action or pause of the run, and for a stream outside a blueprint.

A `control` event is one event for each finished edit. A slider sends each value to the script while you drag it, but the ring gets only the last value, at the end of the drag or typed entry. A button gives one event for each click. The session also reports each accepted parameter, action or pause command from an agent, an outside client or a viewer.

A `run` event says what changed: the state of the run, a parameter, an action, the attachment of a script, a managed run or an intervention. The outcome of a run command thus arrives as a `run` event. The step is null before the first step of the script.

A `chat` event has the origin `ui` and holds no text of the conversation. Its `state` is the state of the chat, and its `stamp` is the stamp of the newest change. The app adds at most one in a frame, and a text that only grows adds none. Only the origin `ui` reads the items, with `chat.get`.

A `blueprint` event comes from the journal. It names the blueprint that is open after the command, and undo and redo also give one.

### Command Jobs

The [command table](http-api.md#get-v0commands) gives each job two schemas.
The `result` schema describes the receipt with the job ID.
The `job_result` schema describes the output of the command.

After a receipt such as `{"job":12}`, call `events.wait` with `{"snapshot":true,"job":12}`.
Read the current state first because the command can finish before you receive the ID.
For an active job, pass the returned `session` and `cursor` with `"job":12` and `"follow":true`.
The request waits for the next event. If `lost` is positive, request a new snapshot.

Each job has one end. Two clients can follow the same ID independently.
The job is over when the key `end` of an event is not empty. The key says who ended the job.
The event with the end `normal` carries `result`. Each other end carries the error code, the reason and the location.
The value `error` comes from the work, and `cancelled` comes from a request of a client.
The value `shutdown` means that the session closed before the job was complete. Submit the command again in a new session.
The state `removed` is not an end. It says that the job left the tray, and no event of that job follows it.
Only the [owner](#answer-owner) of the job and the person in Caliper App receive the result or the error.
Another client receives the same states without them, because job IDs are sequential and a result can hold the data of the person.
Its `label` is the name of the command alone, because the full label names an argument.

Use `job.cancel` with `{"job":12}` to request a stop.
Only the owner and the person can stop a job. Another client gets `command.not_allowed`, because a stop ends the work of the owner.
The reply says whether the job accepted the request.
A query can stop during a scan. A file operation can stop before publication.
After an irreversible change starts, the job must report its actual outcome.

### Session End

The person or the owner of the session closes it, and a client cannot.
At the close, each open job gets a cancel request and adds its end event.
A job past its last cancellation point completes, and its end event gives the real outcome.
The session then adds one `session` event, which is its last event. The key `end` is `normal` when the person closed the workspace and `shutdown` when the app ended.
Each other command answers `command.shutdown` from the start of the close.
The event stream answers until Caliper App releases the session, thus a client can still read the ends.

The answer of `events.wait` in that time depends on the call:

- A call whose filter takes the `session` kind answers when the `session` event is in the stream. It returns the job ends and the `session` event together and ignores the event limit, because the answer must be complete. Caliper App releases the session only after such a call has its answer.
- A call with another filter, for example with `job`, returns the next event that matches. It answers `command.shutdown` when the session ended and no later event can match.
- A call without `follow` answers at the end of `timeout_s` with the events that exist at that time. The list can be empty.
- A snapshot returns the last states. Its cursor is before the `session` event.

After the `session` event, a call with the cursor of that answer gets `command.shutdown`.
After the release, the command returns `command.shutdown` until another workspace opens. A cursor from the previous session then gets `events.other_session`. A call without a cursor reads the new events.
A client that needs the end of the session thus keeps one call open, with `"follow":true` and a filter that takes `session`.

### Answer Owner

The answer of a command belongs to the connection that submitted the command.
One rule decides who reads the end of a job and the response of `approval.result`, and who uses `job.cancel` and `approval.cancel`.
The server gives each connection a random identity when it issues the token of that connection.
No request can name an identity, and no response shows one.
Two connections with the same origin and client name are thus two owners.
The identity is random because a restarted server must not repeat an earlier one.

<!-- by hand: No declaration maps each kind of client to its connection identity. -->
| Client | Connection |
|---|---|
| Local window of the person | None. The person reads each answer and can stop each job. |
| Browser page | One for each browser session. A new launch code starts a new session. |
| Side chat or inline chat | One for each agent token, thus one for each start of the agent. |
| Outside agent (`mcp`) | One for each open [`GET /v0/mcp/connection`](http-api.md#post-v0commandsname). Caliper MCP and the Caliper Py agent open it themselves. |
| Outside agent with the token of `api.json` alone | None, because every outside agent can read that token. It reads no answer of a job and no approval response. |
| Script, Caliper Py or Caliper CLI with your access token | One for all, because the holder of that token is the person. It changes when the API server restarts. |
| Viewer page | One for all, because all pages share the viewer token and read only the instrument list. |

A side chat that starts again does not read the answers of the commands that its predecessor sent.
The app revokes the earlier token at the end of the agent process.
The new process can be another agent or another model, its conversation can be empty, and it did not submit those commands.
The person still reads the answers in the app, and the new agent can submit a read again.
An outside agent that loses its connection also becomes a new owner, for the same reason.

### Approval Events

A command that needs review returns `command.needs_approval` with its ID in `error.approval`.
Keep this ID and do not submit the command again.
Call `events.wait` with `{"snapshot":true,"kinds":["approval"]}` for all pending requests.
Each request has `state` set to `requested`.
For `run.set_param` and `run.action`, `target` names the parameter or the action. For every other command, `target` is empty.

Pass the returned `session` and `cursor`, `"kinds":["approval"]` and `"follow":true` to `events.wait`.
Match the `approval` ID on each event.
Each request ends once with `allowed`, `denied` or `cancelled`.
The registry sends `allowed` before the command starts because consent and execution have separate results.
A denial or cancellation includes a `reason`.
If `replacement` names a new ID, follow that ID because the content now needs a new review.

If the snapshot omits your ID, the command can already have a result.
Read `approval.result` with `{"approval":"ap-3"}` for ID `ap-3`.
Its `response` contains the original command result or error.
Before the decision, the command gives `command.needs_approval` with the same ID in `error.approval`, thus the card still waits.
Check `response.ok` even after `allowed` because execution can fail.
If you lose events, request a new snapshot before you continue.
