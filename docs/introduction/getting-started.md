---
kind: procedure
---

# Getting Started

This guide walks a developer from a fresh install through a live Python run, a first custom instrument, and the full documentation map. Caliper App can read tensors directly from GPU memory. Caliper Web receives snapshots over a network connection. A Python or C++ script calls view functions during training. A view call does not wait for the device, apart from the cases in [Non-Blocking Training](../python/network-streaming.md#non-blocking-training).

## Installation

Build Caliper App from your local checkout. Follow [Caliper App](installation.md#caliper-app) for the native build or [Local Package](installation.md#local-package) for a bundle with the private Python environment.

With the bundled installer, use `caliper setup examples` to add the Python dependencies for the shipped demos. Then use `caliper setup --python` to find the interpreter.

```sh
caliper setup examples
caliper setup --python
```

With a native build, install Caliper Py with the `examples` extra in your own virtual environment. See [Optional Extras](installation.md#optional-extras). For CUDA streams on Linux arm64, follow [Linux CUDA Producer](installation.md#linux-cuda-producer).

## First Live Run

A PyTorch script publishes live views with `caliper.show()` for tensor heatmaps and `caliper.series()` for scalar curves. Save the short script below as `first_run.py`. It selects Apple Silicon MPS, CUDA, or CPU automatically and calls two view functions at each step.

```python
import time
import torch
import caliper

device = "mps" if torch.backends.mps.is_available() else ("cuda" if torch.cuda.is_available() else "cpu")
weights = torch.randn(32, 32, device=device)

for step in range(200):
    weights = 0.98 * weights + 0.05 * torch.randn_like(weights)
    loss = weights.pow(2).mean()
    caliper.show(weights, name="weights")
    caliper.series(loss.detach(), name="loss")
    time.sleep(0.05)

caliper.spin(3.0)
```

With a bundled install, run the script with the managed Python interpreter.

```sh
"$(caliper setup --python)" first_run.py
```

With a native build, run `python first_run.py` in the virtual environment that contains Caliper Py.

On Apple Silicon macOS, the first view call opens a local shared-memory session automatically. Open Caliper App, select **Sessions**, highlight `first_run.py`, and press Enter to attach. Caliper App opens a live page and draws both views without a stall in the script. Click **Detach** while the script runs. See [Caliper Viewer Attachment](../python/script-attachment.md) for `caliper-viewer` and notebook widgets.

To watch the same script in Caliper Web, call `caliper.serve()` before the training loop. That call starts a loopback server on `127.0.0.1` and prints a link with a random token. Open the link in a browser to watch the script in Caliper Web. To control the script too, attach to its stream row in **Sessions** in Caliper App. On a remote Linux host with CUDA, forward that loopback port over SSH (`ssh -L`) to view the stream locally. See [Network Streaming](../python/network-streaming.md) for wire details and port-forward steps.

## First Instrument

An instrument is any page that Caliper App opens, and it takes one of two forms. A blueprint instrument (`kind = "blueprint"`) stores sources, panels, controls, and layout in a `blueprint.toml` file. It pairs declarative panels with sandboxed WGSL pieces and optional Luau UI pieces (`ui.luau`). Caliper App validates every blueprint and piece before launch and draws them inside the app process. Open a demo, right-click its tab, choose **Open as Copy**, and click **Build** to edit the copy. See [Saved Instruments](../builder/saved-instruments.md) to save, rename, and recover blueprint edits.

A C++ library instrument (`kind = "library"`) builds as a shared library against `caliper-sdk` and draws UI with ImGui and ImPlot. On macOS, Caliper App runs each library instrument in a separate `caliper-instrument-host` child process. That process boundary isolates native crashes, thus Caliper App quarantines the faulted instrument and stays responsive. Unlike a blueprint instrument, a library instrument compiles C++ code and links against the pinned UI stack in Caliper SDK.

Use `caliper new` to create a starter C++ instrument from the `examples/hello_world/` template. You can also inspect `examples/hello_world/` directly in a source checkout.

```sh
caliper new my-viewer
caliper build my_viewer  # macOS and Linux
caliper check my_viewer/build/instruments
caliper dev my_viewer/build/instruments
```

`caliper new` writes a manifest, C++ source, `CMakeLists.txt`, and a fixture-host unit test into `my_viewer/`. `caliper build` compiles the shared library against Caliper SDK and runs `caliper check` on the build output. You can also run `caliper check` alone to validate a library folder or a blueprint folder without a window. `caliper dev` starts Caliper App with that build folder searched first, thus the new instrument appears under **Instruments**. See [Hello World](../instruments/hello-world.md) for the full C++ walkthrough and [Instrument Commands](../reference/instrument-commands.md) for all command options.

## Documentation Map

The documentation organizes guides by role: language SDKs, worked examples, custom instruments, visual builder tools, agent interfaces, reference manuals, and contributor internals. Start with [First Look](first-look.md) to play a recorded MNIST epoch in a browser. Read [Architecture](architecture.md) for layer boundaries and the frame loop. Choose Python or C++ to publish tensors. Use the JavaScript guide to display streams and replays. Then use the instrument, builder, agent, reference, and development sections to extend Caliper or contribute code.

<!-- BEGIN checked navigation documentation-map -->
| Section | Focus |
|---|---|
| [First Look](first-look.md) | Interactive WebGPU replay of the first MNIST training epoch |
| [Architecture](architecture.md) | Layer boundaries, Instrument ABI, frame loop, and Caliper C++ view part |
| [Caliper Py](../python/index.md) | Python view calls, live sessions, run control, interpretability, and notebooks |
| [Caliper JS](../web/index.md) | Browser elements, static replays, `caliper serve` hubs, and WebGPU renderers |
| [Caliper C++](../cpp/index.md) | C++17 streaming, model watch hooks, embedded views, and C API |
| [Examples](../examples/index.md) | End-to-end workflows for MNIST, Stable Diffusion, and interpretability demos |
| [Instruments](../instruments/index.md) | C++ instrument lifecycle, manifests, host services, rendering, and trust model |
| [Builder](../builder/index.md) | Visual workspace, blueprint pane, time cursor, and saved instruments |
| [Agents](../agents/index.md) | Side chat, Caliper AI, Caliper MCP, HTTP API, GPU programs, and pieces |
| [Reference](../reference/index.md) | CLI commands, wire protocols, environment variables, piece format, and limits |
| [Development](../development/index.md) | Source builds, CMake presets, sanitizers, CI workflows, and module map |
| [Roadmap](../roadmap/plan.md) | Product direction, the user walk, and the plan of the current trajectory |
<!-- END checked navigation documentation-map -->
