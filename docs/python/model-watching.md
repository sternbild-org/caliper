---
kind: procedure
---

# Model Watching

`caliper.watch()` instruments a PyTorch model with one call to publish training curves, a 3-D module graph, optional activation and gradient views, and live intervention points. Setup steps live in [Installation](../introduction/installation.md), and the full MNIST training script is in [MNIST](../examples/mnist.md).

## Model and Optimizer Watch

Pass both the MNIST `Net` (`conv1`, `conv2`, `fc1`, `fc2`) and its optimizer to `caliper.watch()` before training starts:

<!-- fragment: Import Caliper Py and PyTorch, define Net and select the device. -->
```python
model = Net().to(device)
optimizer = torch.optim.Adadelta(model.parameters(), lr=1.0)
watch = caliper.watch(model, optimizer, activations=False, groups=False)
```

Passing an optimizer activates four behaviors automatically:

- **Stream server**. The hook starts `caliper.serve()` if necessary and disables automatic session creation. An open shared memory session stays open.
- **Automatic checkpoint:** Runs the checkpoint of `caliper.step()` once per batch in a step pre-hook of `optimizer.step()`, before the weights update. The step count goes up after the update. Do not call `caliper.step()` manually when you pass an optimizer.
- **Automatic views:** Publishes the `loss` series from the last 0-D `backward()` tensor and the `lr` series from parameter group 0. It also publishes the `model` scene with one box per watched module.
- **Live Learning Rate**. A positive finite initial rate in group 0 enables the logarithmic `lr` slider. See [Watch With an Optimizer](run-control-calls.md#watch-with-an-optimizer) for the effect on other groups.

Remove all hooks and restore scheduled learning rates when training ends, or wrap the training call in a `with caliper.watch(...)` block:

<!-- fragment: Use the watch handle from the optimizer example. -->
```python
watch.remove()
```

## Model-Only Watch

When a script runs inference or manages its own checkpoint loop without an optimizer, call `caliper.watch(model)` and call `caliper.step()` once per batch:

<!-- fragment: Supply the model and its next input batch in the inference loop. -->
```python
watch = caliper.watch(model, activations=True, gradients=False, every=10)
# Inside each batch step:
output = model(data)
caliper.step()
```

In a managed run launched by Caliper App (`CALIPER_RUN_DIR` set), `caliper.watch(model)` hooks each forward pass as the checkpoint automatically. Omit manual `caliper.step()` calls in managed runs as well.

## Activations, Gradients, and Groups

By default, `caliper.watch()` sets `activations=True`, `gradients=False`, and `groups=True`. Forward hooks pass nonempty floating-point outputs of selected leaf modules to `show` as `<module>.act`. With `gradients=True`, hooks can publish gradients for trainable parameters with at least two dimensions.

With `groups=True`, Caliper registers grouped `weights` for parameters with two or more dimensions, `activations` when `activations=True`, and `gradients` when `gradients=True`. Each grouped view keeps at most 64 sources (the wire protocol limit) and skips names over 63 UTF-8 bytes with a warning. A picker on each grouped data view switches between layers on demand. Pass `include=["conv*", "fc1"]` to limit hooked modules by glob pattern or callable, and pass `every=N` to sample every `N`th hook invocation. Set `scene=False` to skip the `model` module-graph scene.

## Built-In Intervention Points

With or without an optimizer, `watch` enables the `interventions`, `programs`, and `resources` announcements for each connection, also for an open one. Caliper automatically discovers intervention points on `Net`:

<!-- by hand: The points function in sdk/python/caliper/_ablate.py discovers points on the Net model in sdk/python/caliper/examples/mnist.py. The channel limit comes from py_ablate_max_channels in registry/limits.toml. -->
| Point Pattern | Scope on `Net` | Example Point |
|---|---|---|
| `<module>` | Any named module output | `conv1`, `conv2`, `fc1`, `fc2` |
| `<module>#<channel>` | Single output channel of a `ConvNd` layer (2 to 256 channels) | `conv1#3`, `conv2#12` |
| `<module>#<head>` | A head of a supported attention layer | `Net` has no attention layers |

Viewers and agents can request ablation at step boundaries. Channel points such as `conv1#3` and head points support only ablation. Other operations require a compatible output with batch, token and width dimensions. See [Run Control](run-control.md) for checkpoint rules and [Run Control Calls](run-control-calls.md#watch-with-an-optimizer) for full argument details.
