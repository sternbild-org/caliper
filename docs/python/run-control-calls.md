---
kind: reference
figure: none
---

# Run Control Calls

The run control calls in Caliper Py let viewers pause a training loop, change its parameters, run its actions, and link selections across views.

## Controls

Controls let viewers reach back into the running script. They pause, resume and single-step its training loop, change the parameters it registered and run the actions it registered. Linked selection makes a selection in one view highlight the same items in the other views.

Both travel on the stream as messages of the Caliper Net wire protocol version 3.1 ([Controls](../reference/run-control-messages.md#controls) and [Linked Selection](../reference/linked-selection-messages.md#linked-selection)). Thus they work while a notebook cell runs, when the kernel cannot read widget messages. The viewers of `caliper.serve()` may control unless it started with `control=False`. The viewers of a hub that `connect()` streams to may control only when the hub started with `--allow-control`. Both senders carry them.

[Script Control](script-control.md) uses them in a training loop. Some calls require a control route. For example, `caliper.pause()` warns and returns `False` without one. Parameters keep their values, `step()` returns at once, and Python code can call an action.

[](){#caliper.step}
### `step`

::: caliper.step
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.finish}
### Final Checkpoint

::: caliper.finish
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.pause}
### `pause`

::: caliper.pause
    options:
      show_root_heading: false
      show_root_toc_entry: false

[](){#caliper.param}
### `param`

::: caliper.param
    options:
      show_root_heading: false
      show_root_toc_entry: false

::: caliper.Param
    options:
      members: [value, pending, set, remove]

`sdk/python/caliper/_controls_types.py` declares the defaults of `param` and `action`, and the public calls and the control records use the same values. Caliper Py uses `None` for absent choices and help. Caliper C++ uses an empty list and an empty string.

[](){#caliper.action}
### `action`

::: caliper.action
    options:
      show_root_heading: false
      show_root_toc_entry: false

::: caliper.Action
    options:
      members: [__call__, remove]

[](){#caliper.items}
### `items`

::: caliper.items
    options:
      show_root_heading: false
      show_root_toc_entry: false

::: caliper.ItemSpace
    options:
      members: [selection, select, clear]

[](){#caliper.controls}
### `controls`

::: caliper.controls
    options:
      show_root_heading: false
      show_root_toc_entry: false

## Watch With an Optimizer

`caliper.watch(model, optimizer)` is the one line that puts a training script under run control. Its signature is `caliper.watch(model, optimizer=None, *, activations=True, gradients=False, every=1, include=None, rate=None, groups=True, scene=True, pace=0.0)`, and every argument after `optimizer` is a keyword. A managed run can also set up a server and checkpoints without an optimizer. With an optimizer, the watch starts `caliper.serve()` if necessary and suppresses automatic creation of a shared memory session. An existing shared memory session stays open alongside the stream.

The call makes `optimizer.step()` the checkpoint of the run. A step pre-hook publishes a new loss when available, runs the checkpoint, and applies the learning rate before the optimizer update. Pending parameters apply, queued actions run and a pause waits there, before the weights change. A step post-hook then begins the next step. Thus `loss` and `lr` of one update have the same step, and an update that raises is not counted. A script that passes an optimizer must not also call `caliper.step()`.

`pace` slows a run for viewing. With `pace=seconds`, each checkpoint holds for that time before the weights change, in place of a `time.sleep` in the training loop. During the hold, the run serves model evaluations, actions and new parameter values as they arrive, as it does in a pause. The hold lets the script handle requests before the next step. A pause ends the hold, and so does the removal of the watch. `pace` needs an optimizer, and its default `0` holds nothing.

The call registers `lr` on a log scale with the same [range as Caliper C++](../cpp/model-watching.md).
The lower bound is the start rate divided by 1,000. The upper bound is the larger of 2 and ten times the start rate.
If group 0 lacks a finite positive start rate, the call warns and skips registration.

When group 0 has `initial_lr`, the hook scales the scheduled rates for the optimizer step. It divides the requested rate by the current rate of group 0, or by the start rate if the current rate is invalid. Without `initial_lr`, the hook scales all groups directly if the current rate of group 0 is finite and positive. Otherwise, it sets each group to the requested rate.

The call also publishes these names:

<!-- by hand: The optimizer hook publishes these views in separate calls. No declaration lists their names and kinds. -->
| Name | Kind | Content |
|---|---|---|
| `loss` | Series | The last 0-d tensor that `backward()` ran on before the step, also for a closure that `optimizer.step(closure)` runs |
| `lr` | Series | The learning rate of group 0 that each step used |
| `model` | Scene | One entity, `modules`, with one box for each watched module along +y |

The size of a box shows the parameter count of its module, and its color shows the mean absolute value of the last output of the module. The label is the module name. The row id of a box is the index of its module in `WatchHandle.modules`, thus a pick on a box names the module. The hook prepares the layout at registration and updates the colors when a viewer watches the scene. The argument `scene=False` leaves it out.

Without a scheduler, the new rates stay in `optimizer.param_groups`. Under a torch learning rate scheduler, a new `lr` scales the schedule from the step where it applies. The hook multiplies the scheduled rates by a factor before each step and takes it off after the step. The scheduler thus neither undoes the change nor compounds it. `param_groups` and `get_last_lr()` show the scheduled rates, and the series `lr` shows the rate that the step used. `WatchHandle.remove()` also removes `lr` and the loss tap, and it leaves the series and the scene.

On Linux CUDA, `caliper.watch(model, optimizer)` supports pause, step, parameter edits, checkpoints, and `run.eval` over the network session. Attach Caliper App on macOS or Caliper Web to that loopback stream over SSH port forwarding ([Network Streaming](network-streaming.md#remote-cuda-streams)). Use the link with the [right to control](stream-links.md#rights-of-a-link). Views and `run.eval` copy their CUDA results to host memory for network encoding.

## Programs in the Script

With `caliper.watch(model)` or `caliper.watch(model, optimizer)`, the script announces the capabilities `programs` and `interventions` to a viewer. The app then sends the GPU programs of its open blueprint as PROGRAM messages ([GPU Programs](../agents/gpu-programs.md)). A script without an active `caliper.watch()` announces neither capability. A viewer with an open connection learns both changes: it can send a program after the first watch starts, and the app states that the script takes no programs after the last watch ends.

`caliper._producer` runs programs on Metal on macOS and as CUDA kernels on Linux. It checks each program in the sandbox and reads each input tensor in place. At a checkpoint, `caliper.step()` skips due programs if the output queue holds earlier results or a transfer of those results is in progress. That output can still refer to the program buffers. The optimizer hook calls it before the update. The panel shows a refusal or a stopped program, and the script can continue.

On Linux, the model thread processes a remote install at a model step or a paused pass. The program can stay in `waiting` until then. The model thread is the thread that steps the model. It can differ from the thread that calls `caliper.watch()`, and it can change between two steps. A program reads an ordinary PyTorch CUDA tensor in place. See [Linux CUDA Inputs](../agents/gpu-programs.md#linux-cuda-inputs) for the exceptions.

An input is `live:<name>`. The name is a parameter name of the watched model, a parameter name with `.grad` added for its gradient, or a module name with `.act` added for the last output of the module. The script gives a geometry output to the publish path of `caliper.scene`, as a batch of the target entity. It gives a pixels output to `caliper.show`, as the live view `program.<id>`. A pick, a selection and a recording then work on the output as on any other. The script answers each PROGRAM with a PROGRAM_STATE, and it sends the status of each program again after a change and at most twice a second while programs run.

The script lists named modules as intervention points. It also lists individual heads for supported attention layers. The `intervene` operation can set or clear an intervention. [Live Interventions](run-control.md#live-interventions) describes the operations, step bounds and effect of controller loss. The wire messages are in [Caliper Net 3.2](../reference/wire-protocol-3-2.md#gpu-programs-and-interventions).

## Watch in a Managed Run

The app's model runner starts a script as a managed run and sets `CALIPER_RUN_DIR`, with the other variables of [Managed Runs](../agents/managed-runs.md). When that variable is set, `caliper.watch(model, optimizer)` and `caliper.watch(model)` also do the following, and the script needs no other line.

1. It starts the server when none runs.
2. It loads the checkpoint that `CALIPER_RUN_RESUME` names into the model and the optimizer. The file has the state of its step, thus the run goes on with that step and its own parameters. A file of another version ends the run before any state loads, and the message names the file, its version and the version that this Caliper reads.
3. It applies the parameter values of the checkpoint, and then those of `CALIPER_RUN_PARAMS`, when each parameter is registered. A value of the wrong type causes a warning, and a number out of range is clamped.
4. It registers the actions `caliper.checkpoint` and `caliper.stop`. The run bar of the live page shows them as **Save Checkpoint** and **Stop Run**.
5. It writes the link file that `CALIPER_RUN_LINK_FILE` names, with the control link of the stream and no newline. The file comes last, thus the app that attaches finds the parameters and the actions. The link goes only to this file, and `caliper.serve()` does not print it.

The action `caliper.checkpoint` writes `checkpoint-<step>.pt` in the run folder at the next checkpoint and returns its path. The file holds the model state, the optimizer state, the step and the parameter values. After the last update, call `caliper.finish()` before you close the watch or the server. In a managed run with an optimizer, this call also tries to save `kept/checkpoint-<step>.pt`. The action `caliper.stop` makes the script end with `SystemExit(0)` at its next checkpoint, after it sends what is pending and before the weights change. It also ends a pause.

Without an optimizer, each forward pass of the model is the checkpoint, thus an inference loop with `caliper.watch(model)` takes the actions too. Such a script must not also call `caliper.step()`. Outside a managed run, `caliper.watch` does none of this.
