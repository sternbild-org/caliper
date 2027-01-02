---
kind: concept
---

# Run Control

Run control lets viewers pause a training script, step it one batch at a time, update registered parameters, invoke registered actions, and apply live model interventions without breaking step atomicity. Remote controls use Caliper Net. Parameter changes take effect at once in the initial state. The script applies pending changes at checkpoints and during holds.

```mermaid
flowchart LR
    viewer["Viewer or Agent"] -->|CONTROL message| stream["WebSocket Stream"]
    stream -->|pending queue| step["caliper.step() Checkpoint"]
    step -->|apply params, actions, interventions| loop["Training Loop"]
    step -->|pause wait| loop
```

Because network threads enqueue requests without mutating model state, the training thread always executes a full step under consistent parameters and hooks.

## Checkpoint Semantics

`caliper.step()` defines the single synchronization boundary on the training thread. Call it once per training step between optimizer updates. When a script passes an optimizer to `caliper.watch(model, optimizer)`, Caliper runs the same checkpoint in a step pre-hook of the optimizer, before the weights update. Such a script must not call `caliper.step()` itself.

The checkpoint belongs to the step whose data the script sent before it. The count goes up only when the script goes on, which is at the end of `caliper.step()` or after the update of a watched optimizer. Thus a run that waits at a checkpoint has the step of its newest data. An evaluation at that time has the same step, which is the number of updates in the weights. A run is at step 0 before its first update.

When no control request waits, `caliper.step()` checks one `busy` flag, increments its step counter, and returns in tens of nanoseconds ([Platform and Memory](../development/platform-and-memory.md#python-calls)). When pending work exists, the checkpoint runs in a deterministic order:

1. Apply every pending parameter update and increment each parameter version.
2. Apply pending intervention changes (install, update, or remove forward hooks).
3. Service pending interpretability requests if an `InterpretationService` is bound, then service pending `run.eval` requests if a `WatchEvalService` is bound.
4. Drain queued actions one at a time in FIFO order on the training thread.
5. Enter the pause wait on a pause request. The script holds the paused announcement until it processes the data for that step.
6. Compile and run due GPU programs after step control work completes, both one-pass programs and piece derive passes. Pieces without a derive half do not run.

While paused inside `caliper.step()`, the checkpoint continues to apply new parameter changes, interventions, and actions as they arrive. In the initial state (`RUN_NONE`), parameter changes take effect immediately and actions enter the queue. The script refuses remote pause and step requests in that state. A local pause can change the state before the first checkpoint.

A finished managed run holds the weights from its last update, and its step is the number of its updates. No batch measured the final model, thus the newest value of `loss` has a step that is one lower. Call `caliper.finish()` before explicit cleanup if your script removes its watch. The app can evaluate the model at that step. With an optimizer, the call also tries to save `kept/checkpoint-<step>.pt` after the last update. The MNIST Stroke Evidence instrument binds stable `eval.single.*` sources and retains one evaluation per step for up to 64 steps. Batch evaluations from other instruments do not erase its history.

When a run pauses or finishes, a viewer gets the data of the held step before the new state. The checkpoint reads the sources that `caliper.offer` registered and runs the programs of the held step. Then it announces the state, thus a viewer that sees it reads their output for that step. A stopped run also sends the offered sources of its last step. In a run without a pace, the last frame of a `show`, `points` or `histogram` view can be from an earlier step, and the view shows the step of that frame. See [Views of a Held Run](tensor-views.md#views-of-a-held-run).

## Parameters and Actions

`caliper.param()` registers up to 64 parameters per script. It accepts Boolean, integer, and floating-point values. A string with choices defines a `choice` parameter. A string without choices defines a `text` parameter. The control layer validates each new value. It sets `Param.value` in `RUN_NONE` and uses `Param._pending` in other states. If several updates arrive before the script applies them, the newest value wins. When the script services controls, it applies pending values to `Param.value` and can publish a new `CONTROLS` snapshot.

`caliper.action()` registers a zero-argument Python callable, up to 64 actions per script. Viewers trigger actions only by registered name and never send code or arguments. Duplicate requests for an action already waiting in the queue coalesce onto the same execution. Return values (truncated to 1,024 UTF-8 bytes) go back to every waiting viewer, while exceptions return an error reply and emit a `RuntimeWarning` without terminating the training loop. An unserviced action times out after 10 minutes.

## Run State Machine

`caliper._controls.Controls` tracks the state of the script.

```mermaid
stateDiagram-v2
    [*] --> none
    none --> running : first step()
    none --> pausing : pause() with route
    running --> pausing : Pause or pause()
    running --> stepping : Step N
    pausing --> running : Resume or last route loss
    pausing --> stepping : Step N
    pausing --> paused : checkpoint holds the run
    paused --> running : Resume or last route loss
    paused --> stepping : Step N
    stepping --> pausing : N reaches 0, Pause, or pause()
    stepping --> running : Resume
    stepping --> stepping : Step N
    paused --> [*] : caliper.stop or interrupt
    running --> finished : last managed update
    finished --> [*] : stop or app exit
    running --> [*] : caliper.stop or exit
```

- **`none` (`RUN_NONE`):** Initial state before the first `caliper.step()`. The viewer shows "no checkpoint yet".
- **`running` (`RUN_RUNNING`):** Normal execution where the producer publishes its current step number at most once per second while viewers connect.
- **`pausing` (`RUN_PAUSING`):** A viewer or `caliper.pause()` requested a halt. The run can enter `paused` at a checkpoint or during a paced hold. It processes the programs and pending views before it announces the pause.
- **`paused` (`RUN_PAUSED`):** The training thread waits on a condition variable while it still serves parameters, actions, and interventions.
- **`stepping` (`RUN_STEPPING`):** A viewer requested `N` single steps, and each checkpoint decrements `steps_left` and returns to `pausing` at zero.
- **`finished` (`RUN_FINISHED`)** keeps the final managed model available until the person stops the run or closes the app.

A route holds a pause when all controllers disconnect. A controller can reconnect and resume the run. The pause ends on explicit resume, loss of the last route, or `KeyboardInterrupt`. No elapsed limit applies.

While data waits, the viewer shows “Waiting for data before pause.” and the button **Resume**. A press sends `resume`, which cancels the pause. The viewer shows “Resume requested.” until its reply, then “Resumed.”

On stderr, the producer reports “Waiting for data before pause.” or “Waiting for a controller.” when that wait starts. It also reports “Waiting for device copies.” when earlier device copies wait. Each terminal notice includes “Press CTRL+C to quit.” The ring retains unfinished device copies after cancellation.

In managed runs launched by Caliper App (`CALIPER_RUN_DIR` set), `caliper.watch()` registers the `caliper.checkpoint` and `caliper.stop` actions automatically. Invoking `caliper.stop` flushes pending frames, closes the stream server cleanly, and raises `SystemExit(0)` at the next checkpoint before weights change.

## Live Interventions

Watched models expose live intervention points through `caliper._ablate.points(model)` and `InterventionExecutor`. Each named module registers under its dotted name, such as `fc1`. The unnamed root has no entry. Bounded convolutional layers with 2 to 256 output channels expose per-channel points (`conv1#3`). Attention layers other than `torch.nn.MultiheadAttention` expose per-head points (`blocks.0.attn#2`) when Caliper recognizes their projection or `hook_z`. `HookedTransformer` models also expose semantic probe points (`layers.0.resid_pre`, `layers.0.attn_out`, read-only `layers.0.attn_pattern`, `layers.0.mlp_out`, and `layers.0.mlp_in` when `cfg.use_hook_mlp_in` is true).

Viewers and agents submit structured `intervene` controls supporting five operations: `ablate`, `add`, `scale`, `clamp`, and `patch`. Each intervention can include optional `from_step` and `until_step` bounds. At each step boundary, `Controls` activates due interventions, installs their PyTorch forward hooks, and retires expired interventions cleanly. `caliper._ablate.suspend(model)` suspends interventions for the full scope. `caliper._ablate.rows(model, indices)` limits interventions to specified batch rows.

If the last controller disconnects, Caliper Py can also end pending and active interventions. The interval starts when a checkpoint first detects the loss. If a check finds a controller again, the next loss starts a full interval. [Intervention Commands](../agents/run-control-and-events.md#intervention-commands) explains the interval and the separate connection of a managed run.

## Permission Rules

Control permissions depend on the transport.

<!-- by hand: No declaration maps each route to its default control policy. -->
| Route | Default Control Policy | How to Change |
|---|---|---|
| Local shared-memory session | No control channel (view-only) | Use `caliper.serve()` or `caliper.connect()` |
| Direct `caliper.serve()` | Allowed for a client with the control token. Denied (`forbidden`) for a client with the printed link | [Attach with the right to control](stream-links.md#rights-of-a-link), or pass `caliper.serve(control=False)` to deny every client, also through a hub |
| Notebook panel of `caliper.controls()` | Allowed. The kernel gives the control token to the panel, and the notebook file never holds it | Use `caliper.serve(control=False)` before the panel |
| `caliper serve` hub | Denied (`forbidden`) for all viewers | Start hub with `caliper serve --allow-control`, and use the link `url` of the [hub file](stream-links.md#controls-and-selections). The printed link only watches |
| Caliper App `--api` hub | Denied (`forbidden`) for all viewers | Start the app with `--api --allow-control` |

Every stream connection requires a loopback host and a valid access token. When control is disabled, viewers still inspect the run state, parameter values, actions, and interventions in read-only mode, and any mutation request receives `forbidden`. Linked selection (`caliper.items`) is observational rather than mutating, so viewers can select items regardless of `--allow-control`. Wire details appear in [Run Control Messages](../reference/run-control-messages.md), and Caliper Py call details appear in [Run Control Calls](run-control-calls.md).
