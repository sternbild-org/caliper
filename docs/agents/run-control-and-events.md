# Run Control and Events

An agent that uses Caliper MCP (`caliper-mcp`) can add a control to the open blueprint, change a parameter of the script attached to Caliper App, and read app events. This page describes the run commands, their approval rules, the interventions and the command `events.wait`. [Control Commands](../builder/blueprint-format.md#control-commands) describes the commands that edit controls.

Each command maps to one Caliper MCP tool with the first dot of its name replaced by `_`, such as `run_set_param` and `events_wait`. [Tools](mcp-server.md#tools) says where to read the arguments, the result and the codes of a command.

## Run Commands

The run commands act on the script attached to the app. The app sends each request as a CONTROL message of the Caliper Net wire protocol 3.1 through its active viewer connection. The agent never talks to the script directly, and no request blocks on the script. A value or action reaches the script at its next step, and a `run` event reports the outcome.

[Run Control and Managed Run Commands](../reference/mcp-commands.md#run-control-and-managed-run-commands) lists the arguments. An agent starts with `run.state`, which says whether a script is attached, whether the app can control it and which parameters and actions it has. Then `run.set_param` changes a parameter, `run.action` starts an action, and `run.pause` pauses, resumes or steps the run. `run.eval` evaluates an input on the model without a change of the run. A call acts on the attached script unless it names another run ([Two Runs in One Panel](managed-runs.md#two-runs-in-one-panel)).

`run.set_param` answers before the value applies, because the script takes the value at its next step. The script clamps the value to the range of the parameter. The `run` event of change `param` then carries the value after the clamp. Under `caliper.watch(model, optimizer)`, the next step is the next `optimizer.step()`.

`run.action` answers before the action runs. The text that the action returns, or its error, comes back as a `run` event of change `action`. `run.pause` gives the state at the time of the request. A script pauses only at a step, thus a pause or a step before the first step fails with `run.no_step`.

## Approval Rules

The mutating run commands (`run.set_param`, `run.action`, and `run.pause`) have the effect class `run`. Each changes the running script and nothing in the workspace. It has no undo, and the journal does not record it. The origins `agent` and `mcp` need your approval. The origins `ui`, `builder` and `api` run it at once. `run.state` and `run.eval` have the effect class `read` and run with no card.

| Mode | A `run` command |
|---|---|
| Ask | Asks for a card |
| Accept edits | Asks for a card |
| Read only | Refused with `command.denied` |
| Allow all | Runs |

The card states the change and the script, such as "Set parameter lr to 0.005 in train.py. The change applies at the next step." Its buttons are `Allow once`, `Allow <words> for this session` (or `Allow always for this session` without a target), `Always allow`, and `Deny`. For `run.set_param` and `run.action`, both rule buttons name the target, such as "Allow changes of lr for this session" and "Always allow changes of lr".

The saved rule uses a target key such as `run.set_param:lr` in `agent-permissions.json`. Thus one rule covers one parameter or action rather than the whole command. The key for `run.pause` is the command name. Sliders and buttons in your own blueprint send values directly, thus they show no card.

## Run Control Permission

A command fails when no script is attached, when the connection takes no control, or when the script refuses the request. [Managed and Live Runs](../reference/refusal-codes.md#managed-and-live-runs) lists the codes.

A script allows control when it starts its server with `caliper.serve(control=True)`, which is the default. A hub allows control only when you start it with `--allow-control`. Thus you decide at the start of the run, and the agent cannot change it. The shared memory session of `caliper.show` takes no control. The run control needs the network connection that `caliper.watch` starts.

## Read-Only Model Evaluation

The command `run.eval` (`run_eval` in Caliper MCP and `cmd.run("run.eval", ...)` in `ui.luau`) evaluates a custom input tensor on the watched model. The input is a list of values or the name of a source, and a script in `ui.luau` can pass a Luau buffer as the values. A panel that needs only class scores asks for a scores reply, which can also build an occlusion batch or an affine batch on the model device ([Scores Reply](../development/piece-interfaces.md#scores-reply)). A call that holds only the `request_id` of an earlier call polls the retained reply without another forward pass.

For payloads up to `16,384` elements, the builder encodes little-endian IEEE-754 `float32` bytes into base64 chunks of `4,096` bytes (`data_b64`). For larger payloads such as a `3x512x512` tensor (`3 MiB`), the builder sends raw little-endian `float32` bytes as a Caliper Net v3.2 binary `Section` named `"input"` on the `Control` frame. `CommandJournal` stores compact tensor metadata (`buffer_bytes` and `shape`, or `source` and `shape`) on both success and error paths rather than full float arrays. A `3x512x512` `run.eval` buffer call records a `213 B` journal entry in `0.285 ms`.

During rapid pointer drags, `RunControls` keeps at most one `run.eval` request in flight for each requester and overwrites the pending slot of that requester with the newest input. A request without a key is one requester, and each `key` of a scores request is another ([Requests by Key](../development/piece-interfaces.md#requests-by-key)). As soon as the active reply of a requester arrives, the transport sends the newest pending input of that requester immediately. Rapid UI piece updates thus stay responsive and never trigger `interpret.busy`.

Every completed evaluation publishes live sources on the watched model: `live:eval.input`, `live:eval.output`, `live:eval.probs`, and `live:eval.<module>.act`. An evaluation with `reply: "scores"` publishes only `live:eval.reply`, the tag, the model step and the log-probabilities of each row ([Scores Reply](../development/piece-interfaces.md#scores-reply)). With a `key`, it publishes `live:eval.reply.<key>` in place of `live:eval.reply`, and a checkpoint serves every waiting key at the same model step. A single-sample evaluation also publishes `live:eval.single.*` sources. Batch evaluations leave these sources unchanged, so their shapes and retained steps remain stable. In `LiveCatalog`, 4-D `(B, C, H, W)` feature maps untile to `[C, H, W]` for `sources.tensor(slot)`. Panels can bind those sources beside training views while training plots stay unchanged.

`run.eval` carries `effect = "read"` and shows no review card for UI pieces (`client = "piece"`), read-only viewers, or `AgentMode::read_only` sessions. Review cards guard commands that alter the run or the workspace. `run.eval` runs under `torch.no_grad()` and `internal_forward()`. It saves and restores every submodule `training` flag and device RNG state, and it suspends interventions for the pass. It leaves optimizer state, parameter gradients, loss records, training `<module>.act` views, and step count untouched. Input validation bounds every payload, and latest-wins coalescing bounds in-flight work to one request for each requester.

## Intervention Commands

An intervention changes a point of the model at a step boundary during a training or hosted inference run. It can ablate a point, add a vector, scale or clamp a dictionary feature, or patch in the activations of a clean prompt. A script offers interventions under `caliper.watch(model, optimizer)` or under a hosted inference watch (`caliper.watch(model, activations=False)`).

[Model Intervention Commands](../reference/mcp-commands.md#model-intervention-commands) lists the arguments. `intervene.points` finds the points of the model, `intervene.set` sets an intervention on one point, and `intervene.list` shows which interventions wait, apply or ended. `intervene.clear` clears one point or every point.

Each module of `model.named_modules()` is a point, with its dotted name, such as `blocks.0.attn`. A module gives heads when it has an integer attribute `num_heads`, `n_heads` or `n_head`, and one child `nn.Linear` named `out_proj`, `o_proj`, `c_proj` or `proj` whose `in_features` divides by the head count. Each head is then a point `<module>#<h>`, such as `blocks.0.attn#3`. A module of the class `nn.MultiheadAttention` gives no heads, because it never calls its `out_proj`. Multiple `scale` and `clamp` interventions can share a layer on distinct features.

`intervene.set` answers at once, and the script applies the intervention at its next step. A `run` event of change `intervene` then reports each applied change, with the `point`, the `op` and the `step`. The `op` is null when the interventions of the point were cleared. The commands have the effect class `run`, thus they follow the Approval Rules above. A rule allows one point, with the key `intervene.set:<point>` or `intervene.clear:<point>`, and clearing all interventions always asks.

[Model Interventions](../reference/refusal-codes.md#model-interventions) lists the codes of these commands. The codes of the run commands also apply.

A TransformerLens model also gives semantic probes, such as the residual stream before a decoder layer. The entry of such a point names the probe and the layer. The probe of the attention pattern is read-only.

## Intervention Toggle

Blueprint format 4 has no control that binds an intervention, and `control.create` refuses such a target. A piece with a UI script can draw a toggle with `ui.toggle` and send `intervene.set` or `intervene.clear` through `cmd.run`. [Controls](../builder/controls.md#custom-widgets-in-ui-pieces) lists the UI widgets that replace the retired control kinds.

## Events

The app keeps a separate history for each kind in one ring. The command `events.wait` returns the events after a cursor, and a call can select kinds and panels. An agent waits for an event after a change, and it does not poll the state. [Event Stream Commands](../reference/mcp-commands.md#event-stream-commands) lists the arguments. The table below lists the kinds, and the output schema of the tool `events_wait` describes each key.

Pass the cursor of each result to the next call. The new cursor is past every event that the call looked at, also the events that did not match, thus the next call does not read them again. The result also says whether the ring dropped events of a requested kind before the call and whether more matching events wait.

The call returns immediately if an event matches. Otherwise the caller waits while other commands run. A call can follow the events without a deadline, because a job can take an unknown time. A disconnect releases this wait. Any other call ends at its wait time, and Caliper MCP adds the transport margin. An event without a panel never matches a call that selects panels. Hovers never enter the ring.

A call can also ask for a snapshot of the [current job and app states](../reference/wire-protocol.md#command-events). A snapshot returns immediately and replaces the read after a cursor.

<!-- BEGIN generated event kinds -->
| Kind | Cause | Fields |
|---|---|---|
| `pick` | A click on an item of a scene, or `selection.set` | `entity`, `primitive`, `index`, `row_id`, `position`, `pixel`, `fields`, `program`, `item`, `annotation` |
| `select` | A selection in a scene, made or cleared | `entities`, `truncated` |
| `control` | The person finished an edit of a control, or `control.set` set one | `control`, `bind`, `value`, `key` |
| `run` | The attached script changed | `change`, `state`, `step`, `name`, `value`, `status`, `text`, `attached`, `script`, `run`, `parent`, `exit_code`, `error`, `point`, `op` |
| `blueprint` | A command changed the open blueprint | `command`, `event`, `instrument` |
| `approval` | A card asked or was decided | `approval`, `command`, `state`, `target` |
| `program` | A program changed its state or issued a warning ([GPU Programs](gpu-programs.md#program-events)) | `program`, `change`, `host`, `half`, `pass`, `code`, `message`, `line`, `column` |
| `state` | A state variable changed | `state`, `value`, `previous`, `writer` |
| `cursor` | The time cursor changed | `change`, `step`, `first`, `latest`, `playing`, `speed` |
| `chat` | An item of the side chat conversation appeared or changed its status, or the header of the chat changed ([Conversation Commands](side-chat.md#conversation-commands)) | `state`, `stamp` |
| `job` | The job system reports a change | `job`, `label`, `state`, `progress`, `message`, `reason` |
| `app` | The page, instrument, workspace or attachment changes | `page`, `workspace`, `instrument`, `attached`, `attachment`, `run` |
<!-- END generated event kinds -->

A pick in a scene panel has the panel id in `panel` and the name of the scene in `view`. A pick or a selection in a live view outside a blueprint has `panel` null. A selection with an empty list of entities means that the selection was cleared.

The key `fields` of a `pick` event holds the pick fields of the item, such as `row`, `column`, `x`, `y`, `z`, `value` and `step` for a surface ([Pick Fields](../builder/scene-entities.md#pick-fields)). The key `annotation` is set when the pick hit a label or a marker. A move of the cursor by play or by a new live step adds no event.

A `control` event is one event for each finished edit. A slider sends each value to the script while you drag it, but the ring gets only the last value, at the end of the drag or typed entry. A button gives one event for each click.

A `run` event says what changed: the state of the run, a parameter, an action, the attachment of a script, a managed run or an intervention. The outcome of a run command thus arrives as a `run` event.

A `chat` event has the origin `ui` and holds no text of the conversation. Its `state` is the state of the chat, and its `stamp` is the stamp of the newest change. The app adds at most one in a frame, and a text that only grows adds none. Only the origin `ui` reads the items, with `chat.get`.

A `blueprint` event comes from the journal. It names the blueprint that is open after the command, and undo and redo also give one. An `approval` event comes when a card asks and when it is decided. It also comes for a run command that you deny or that expires.
