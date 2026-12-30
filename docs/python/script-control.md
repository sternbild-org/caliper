---
kind: procedure
---

# Script Control

A training script that streams over `caliper.serve()` or `caliper.connect()` accepts live parameter changes, actions, pauses, and linked selections from viewers. Install Caliper Py through [Installation](../introduction/installation.md), read [Run Control](run-control.md) for the architecture, and see [MNIST](../examples/mnist.md) for a complete script.

```mermaid
flowchart LR
    viewer["Viewer"] -->|control message| stream["Stream"]
    stream -->|queued request| step["caliper.step()"]
    step -->|params, actions, pause| loop["Training Step"]
```

Controls travel over the same WebSocket as views, so they work inside running scripts and active Jupyter notebook cells.

## Live Parameters

Call `caliper.param()` before training to register values that viewers can adjust while the MNIST `Net` trains. Read `.value` inside each step after the checkpoint:

```python
--8<-- "sdk/python/tests/test_script_controls.py:parameters"
```

Apply parameter values after `caliper.step()` so every batch runs under one consistent configuration:

```python
--8<-- "sdk/python/tests/test_script_controls.py:checkpoint"
```

The first value sets the control type: `float` or `int` makes a slider or numeric field, and `bool` makes a toggle. A `str` with `choices=` makes a menu, and a `str` without `choices=` makes a text field. Call `lr.set(0.5)` to update a parameter from Python.

## Actions and Graceful Stop

Register zero-argument callables with `@caliper.action()` so viewers can trigger checkpoints or request a clean stop from the run bar:

```python
--8<-- "sdk/python/tests/test_script_controls.py:actions"
```

At a checkpoint, the training thread applies pending parameters and updates interventions for that step before it runs queued actions. Evaluation can also precede those actions. Check `if stop_requested: break` after `caliper.step()` to exit a custom loop cleanly. In managed runs started by Caliper App (`CALIPER_RUN_DIR` set), `caliper.watch()` registers `caliper.checkpoint` and `caliper.stop` automatically. Invoking `caliper.stop` exits cleanly with `SystemExit(0)` at the next checkpoint.

## Checkpoints and Pausing

Call `caliper.step()` once per batch on the training thread. A pause holds the run at a checkpoint, at the step of the data that the script sent before the call. A script that numbers its steps calls `caliper.step(step_idx)` at the start of the step, because the number names the step that begins.

A step request sets the number of steps before the next pause. Another control request or the end of the run can interrupt that count. A disconnect alone does not resume the run. The wait ends when a controller resumes or steps the run, or when the last control route closes.

`caliper.watch(model, optimizer)` runs the checkpoint before each optimizer step. If you use `caliper.watch(model, optimizer)`, omit the manual call to `caliper.step()`.

A script can also pause itself at the next checkpoint, for example when the MNIST loss becomes non-finite:

```python
--8<-- "sdk/python/tests/test_script_controls.py:pause"
```

While paused inside `caliper.step()`, viewers can still change parameters and run actions before clicking **Resume**.

## Linked Selection and Callbacks

Share an item space across views with `caliper.items()` and `items=`. Selecting digits in the 3-D `fc1` embedding then highlights the same rows in a predictions heatmap and opens a details table:

<!-- fragment: Supply the probe labels, hidden states, projection matrix and logits for the same digits. -->
```python
eval_space = caliper.items("eval", details={"digit": probe_y})

caliper.points(hidden @ proj, probe_y, "embedding", classes=10, items="eval")
caliper.show(probe_logits.softmax(1), "predictions", items="eval")
```

To react to viewer selections in Python while training runs, read `eval_space.selection` or register a server event callback with `server.on_event()` (or `widget.on_select()` in a notebook):

<!-- fragment: Supply the open server that receives viewer selections. -->
```python
def on_viewer_event(event):
    if event["type"] == "select":
        print("selected items:", event["detail"].get("items", []))

server.on_event(on_viewer_event)
```

The server dispatches event callbacks on the `caliper.events` thread, and a `caliper.items()` details function runs on the `caliper.details` thread. Do not change model tensors in place from either callback.

When the server closes, it starts no new event callback and waits for the current event callback to end. At script exit, the package also stops new details calls and waits for the current details call. Neither wait has a time limit. A callback that never returns keeps the process alive until a stop of a managed run sends `SIGTERM` and `SIGKILL`.

For notebook layouts, display `caliper.controls()` above view widgets inside `ipywidgets.VBox`.

## Control Permissions

A viewer needs the control token of `caliper.serve()` to control the script. Caliper App has this token when you select the script in **Sessions**, and the [printed link](stream-links.md#rights-of-a-link) gives only the right to watch. With `caliper.serve(control=False)`, no viewer controls the script. When a script streams to a `caliper serve` hub with `caliper.connect()`, the hub forwards controls only when started with `--allow-control` ([Hub Setup](stream-links.md#controls-and-selections)). Viewers can adjust registered parameters and invoke registered actions. They can also control the run and request supported interventions. Full call signatures live in [Run Control Calls](run-control-calls.md).
