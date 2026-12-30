---
kind: procedure
---

# Model Watching

`caliper::watch()` instruments a LibTorch `torch::nn::Module` in one call. It publishes activation views, optional gradient views, grouped layer pickers, a 3-D module graph, and live learning rate control. Configure LibTorch and `Caliper::Caliper` first through [CMake Setup](cmake-setup.md).

## Model and Optimizer Watch

Include `<caliper/torch.hpp>` and pass both your model and optimizer to `caliper::watch()` before the loop starts. Keep the returned `caliper::WatchHandle` alive until the run ends:

<!-- fragment: Place the training loop in a trainer function. Supply the `Net` model class, target device, input batch `batch_x` and target batch `batch_y`. -->
```cpp
#include <caliper/torch.hpp>
#include <torch/torch.h>

auto model = std::make_shared<Net>();
model->to(device);
torch::optim::Adam optimizer(model->parameters(), torch::optim::AdamOptions(1e-3));

auto watch = caliper::watch(model, optimizer);

for (int step = 0; step < 500; ++step) {
    optimizer.zero_grad();
    auto out = model->forward(batch_x);
    auto loss = torch::nll_loss(out, batch_y);
    loss.backward();
    optimizer.step();
}

watch.remove();
```

An optimizer argument activates five behaviors automatically:

- **Automatic server:** Calls `serve()` on the session when no server or hub link is active.
- **Post-backward checkpoint:** Queues a callback at the end of `loss.backward()` that runs the checkpoint of `Session::step()` before `optimizer.step()` updates weights. The next step begins at the end of the callback, thus `loss` and `lr` of one update have the same step. Do not call `caliper::step()` manually when you pass an optimizer.
- **Loss and `lr` Curves**. The hook selects the highest priority loss candidate and uses the last one at that priority. It publishes a finite group 0 rate as `lr`.
- **Live `lr` slider:** Registers a log-scale `lr` parameter from `start_lr / 1000` to `max(start_lr * 10, 2.0)`. A viewer edit scales every parameter group by the same factor.
- **3-D Module Graph and GPU Programs**. With `scene` enabled, `watch()` creates the `model` scene with one box per selected module. Whether `scene` is `true` or `false`, `watch()` enables GPU programs on every platform and installs `torch::mps::commit()` on macOS for Apple Silicon MPS.

## Model-Only Watch

When you run inference or manage checkpoints without an optimizer, omit the optimizer argument. Call `caliper::step()` once per batch. A number names the step that begins, thus the call comes before the forward pass:

<!-- fragment: Use an inference function with the Caliper Torch header. Supply the model, input batch `batch_x` and the code that ends the transport. -->
```cpp
caliper::serve();

caliper::WatchOptions wopts;
wopts.activations = true;
wopts.gradients = false;
wopts.every = 10;

auto watch = caliper::watch(model, wopts);

for (int step = 0; step < 200; ++step) {
    caliper::step(step);
    auto out = model->forward(batch_x);
}
```

`WatchHandle` is move-only RAII. Its destructor calls `remove()` to unregister ATen callbacks, remove gradient hooks, delete watch views, and unpublish `live:<name>` tensors.

## Activations, Gradients, and Groups

By default, `WatchOptions` sets `activations = true`, `gradients = false`, `groups = true`, `every = 1`, and `scene = true`.

- **Individual views:** Publishes `<module>.act` heatmaps on forward calls. When `gradients = true`, it adds `<module>.<param>.grad` (`rdbu`) for 2-D+ parameters.
- **Grouped views:** Offers `weights`, `activations`, and `gradients` data views (up to 64 sources each). Viewers then switch layers on demand. Set `group_prefix` to namespace those views when you watch multiple models in one session.
- **Module filters and cadence:** Set `include` to glob patterns such as `{"conv*", "fc1"}` to select modules. If the selection is empty, the hook uses the root model. Set `every` to sample one of every `N` forward calls, or set `rate_hz` to bound snapshot frequency.

## Direct LibTorch View Calls

`<caliper/torch.hpp>` also provides `torch::Tensor` overloads for `show()`, `points()`, `series()`, `histogram()`, `audio()`, and `publish()`. The `audio()` overloads check metadata, return `false` when audio is off, and convert tensors directly to host memory without `caliper::from_torch()`. The other five overloads convert CPU, MPS, and CUDA tensors through `caliper::from_torch()` with no host copy on conversion:

<!-- fragment: Use a function with the Caliper Torch header. Supply the activation tensor `conv1_act`, the loss tensor `loss` and a model with an initialized `fc1` layer. -->
```cpp
caliper::show(conv1_act, "conv1.act");
caliper::series(loss, "loss");
caliper::publish("fc1.weight", model->fc1->weight);
```

On Linux, CMake builds `libcaliper_cpp.so` for POSIX shared-memory sessions (`open_local()`), headless network sessions, and CUDA tensor sends ([Linux Training Build](../development/setup-and-build.md#linux-training-build)). On a supported CUDA device, `open_local()` writes eligible LibTorch views into stream-ordered shared slots ([Linux CUDA Snapshots](zero-copy-tensors.md#linux-cuda-snapshots)). In a network-only session, `update_source()` and `trigger_source()` synchronize CUDA tensors on the caller thread only for subscribed sources. In that mode, unthrottled `show()`, `points()`, `histogram()`, enabled `audio()`, and scene calls synchronize CUDA tensors on the caller thread even without viewers. Every `series()` call also synchronizes CUDA tensors on the caller thread without viewers, even with `rate_hz`.

`torch::mps::commit()` applies only to Apple Silicon MPS. Caliper App attaches to local or `--url` streams on macOS, and on Linux with Vulkan and CUDA. Bridge a remote session on Linux CUDA to Caliper App (`caliper --url`) or Caliper Web with `ssh -L`. `Caliper::Embed` targets macOS and Windows, and `libcaliper_producer.dylib` loads on macOS only. Linux training binaries run headless without embedded windows or GPU programs.

See [LibTorch Adapter Calls](torch-calls.md) for every overload and option field. For a complete training program that pairs `caliper::watch()` with live views, GPU probe tensors, and `Caliper::Embed`, see `examples/mnist/train.cpp` in [MNIST](../examples/mnist.md#caliper-c-training-program).
