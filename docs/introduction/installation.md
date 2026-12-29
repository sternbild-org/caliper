---
kind: procedure
---

# Installation

Build Caliper from a local source checkout. This page gives the steps for Caliper App, Caliper Py and the Linux CUDA producer. Caliper includes two main parts.

1. **Caliper App** provides the native desktop application and **Caliper CLI**. On macOS and Linux, use `caliper serve --assets <dir>` with the **Caliper Web** files.
2. User scripts import **Caliper Py** (`caliper`) to publish live tensors. Caliper Py queues each snapshot on the device of its tensor.

Every `caliper` subcommand runs through the app executable. The Caliper Py wheel installs the `caliper` Python package and **Caliper AI** (`caliper-agent`). The macOS wheel also includes **Caliper Viewer** (`caliper-viewer`). The Linux aarch64 training wheel includes the native network module `caliper._netio`.

## Local Package

On Apple Silicon with macOS 14 or later, build a local package when you need the private Python environment. Install the [build requirements](#requirements), including `uv`. Use a fresh clone for `init-submodules.sh` because it removes existing submodules and build folders. Build the [WebAssembly views](../development/setup-and-build.md#webassembly-views) before you package the app.

<!-- recipe -->
```sh
./init-submodules.sh
python3 tools/package/build_wasm.py
python3 tools/package/package_macos.py --out-dir dist/macos --work-dir build/macos-package
sh tools/package/install.sh --from dist/macos
```

The `caliper-bundle` target builds `Caliper.app` with the native executable and installer. The packaging script also builds the Caliper Py wheel and adds it and the Python dependency locks to the bundle. The installer uses those files for the private runtime. Keep the package folder for local upgrades.

### First-Launch Setup

On first open, Caliper App checks for the `caliper` command and the private Python environment. When either item is absent, Caliper App offers **First-Launch Setup** in its own interface:

- **`caliper` Command:** Links `~/.local/bin/caliper` to `Caliper.app/Contents/MacOS/caliper` and adds `~/.local/bin` to `PATH` in `~/.zprofile`. Plain text states each change before you confirm it.
- **Private Python Environment:** Creates a managed virtual environment for Python 3.12 in `~/Library/Application Support/Caliper/venv/` with `uv`, Caliper Py, and Caliper AI. It then offers optional Python features (**PyTorch**, **Examples**, **Interpretability**, and **Notebook Widgets**).

You can skip either step on first open and run it later in **Settings** (**⌘,**). Both steps call `Caliper.app/Contents/Resources/install.sh`. The `--cli-only` option links the command. The `--runtime-only` option uses the wheel and dependency locks from the local package.

### Install Script

Pass `--from` with the local package folder, its archive or its `Caliper.app` bundle. Pass `--prefix <dir>` to install into one folder. For a plain `caliper-bundle` build, use the bundled installer with `--cli-only --from` to link its executable. Use the package from [Local Package](#local-package) for `--runtime-only`.

<!-- recipe -->
```sh
sh tools/package/install.sh --from dist/macos --prefix "$HOME/.local/caliper"
sh cmake-build-release/Caliper.app/Contents/Resources/install.sh \
  --cli-only --from cmake-build-release/Caliper.app
sh /Applications/Caliper.app/Contents/Resources/install.sh --runtime-only
```

Run the same install command to upgrade in place. An upgrade keeps workspace files, databases and settings in the [app-data folder](../reference/folders-and-environment.md#app-data-folder). Pass `--features <list>` to add Python features during setup. Pass `--no-modify-path` to keep `~/.zprofile` as it is.

If the Caliper block in `~/.zprofile` has no end marker, the installer stops and leaves the file intact.

<!-- by hand: No declaration maps each component to the paths that the installer selects. -->
| Component | Default Location | Prefix Location (`--prefix <dir>`) | Contents |
|---|---|---|---|
| **Caliper App** | `/Applications/Caliper.app` if `/Applications` is writable, else `~/Applications/Caliper.app` | `<prefix>/Applications/Caliper.app` | Bundle identifier `ai.caliperapp.caliper`. Holds `caliper`, `caliper-mcp`, house fonts, `Contents/PlugIns/`, and `Contents/Resources/install.sh`. |
| **Caliper CLI** | `~/.local/bin/caliper` | `<prefix>/bin/caliper` | Symlink to `Caliper.app/Contents/MacOS/caliper`, plus an idempotent `PATH` block in `~/.zprofile` when needed. |
| **Private Python Environment** | `~/Library/Application Support/Caliper/venv/` | `<prefix>/share/caliper/venv/` | Managed virtual environment for Python 3.12 built with `uv` (`~/Library/Application Support/Caliper/bin/uv`). Holds Caliper Py (with native extensions and WebAssembly views) and pinned dependencies for Caliper AI. |

## Linux Desktop Archive

The Linux aarch64 archive includes the Caliper documentation in `share/caliper/docs`. Start with `index.md` in that folder. The archive keeps the same relative paths as the source tree because the pages use relative links. The file `INSTALL.md` at the root of the archive gives the installation steps.

Run `sh install.sh` in the extracted folder. To select a local archive, extracted folder or release folder, use `--from <path>`. A release folder must contain one Linux aarch64 archive. The installer checks its digest if the folder contains `SHA256SUMS`.

The default prefix is `~/.local`. The installer puts the command in `bin` and the runtime in `share/caliper` under the prefix. Use `--prefix <dir>` for another location. Linux uses the executable directly and needs no application bundle.

If the command folder is absent from the login shell's `PATH`, the installer adds it to the shell profile. Use `--no-modify-path` to keep the profile intact. On first launch, **caliper Command** shows the folder and the profile that **Install** will change.

## Linux CUDA Producer

On an NVIDIA DGX Spark, use DGX OS with its CUDA toolkit and driver. Install `uv`, Rust, and the build packages in [Linux Training Build](../development/setup-and-build.md#linux-training-build). Use a Caliper source checkout that contains this installer. On a fresh checkout, run `./init-submodules.sh` to prepare the submodules. The installer needs access to the build sources, Python package indexes, and the `uv` Python downloads.

In a private terminal on the Spark, change to the prepared checkout. Use a prefix that you own and reserve for this producer. Run this command to install Caliper Py and start MNIST on the GPU. Keep the output in this terminal because it includes a private stream link.

<!-- recipe -->
```sh
sh tools/package/install.sh --linux-producer --prefix "$HOME/.local/caliper-producer" --demos mnist
```

The installer builds the Caliper Py wheel with `caliper._netio`. It installs the wheel and the CUDA 13.2 builds of Torch 2.15.0 and TorchVision 0.29.1 in a private Python 3.12 environment. On Linux, `--demos mnist` starts the producer only after installation succeeds. For installation alone, omit `--demos mnist`.

The example uses Caliper Py to send views to the Mac. Caliper C++ and a Linux viewer are unnecessary. The wheel includes Caliper Web's JavaScript bundles. Caliper Web uses its TypeScript views when the optional WebAssembly files are absent.

### CUDA MNIST Producer

The example downloads the MNIST data if the cache is empty. After it prints the link, it waits up to 120 seconds for a viewer. Training starts when a viewer connects.

Find the port in the link. In a Mac terminal, replace both instances of `8765` with that port and replace `ssh.example.invalid` with your SSH host.

<!-- recipe -->
```sh
ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:8765:127.0.0.1:8765 ssh.example.invalid
```

Keep the tunnel open. In Caliper App on the Mac, click **Attach Session**, paste the stream link, and select **Attach link**. To use Caliper Web, open the same link in a browser on the Mac. This link lets you watch the run. To control the run, use the link with the [right to control](../python/stream-links.md#rights-of-a-link) instead. Keep the link out of shell commands and logs. See [Network Streams](../python/stream-links.md#stream-attachment).

To start another run without installation, use the private interpreter in the Spark terminal. Use the new link and its port for the next connection.

<!-- recipe -->
```sh
"$HOME/.local/caliper-producer/share/caliper/venv/bin/python" \
  -I -m caliper.examples.mnist --mode app --device cuda
```

## Linux Desktop Features and Demos

Use `--features` and `--demos` with the installer from the extracted Linux desktop package. Each option accepts a list of names with commas between them. For example, this command installs the built-in MNIST demo and its Python dependencies.

<!-- recipe -->
```sh
sh install.sh --prefix "$HOME/.local" --features examples --demos mnist
```

The package includes the MNIST files. The installer sets up the CUDA dependencies once when both options request them. It passes other feature names to `caliper setup` and external demo IDs to `caliper demo install`. The installed copy of the script also accepts these lists with `--runtime-only`.

## Feature Setup

The base install stays small and adds optional Python stacks on demand into the private environment. Install features from Caliper CLI or open Caliper App Settings with **⌘,**. Choose **Command Line & Python** in the bundled app or **Python Features** without the installer. Select **Install**.

<!-- recipe -->
```sh
caliper setup examples
caliper setup torch interp notebook
caliper setup --list
caliper setup --python
```

Four optional features are available:

- `torch`: PyTorch tensor streaming and model hooks.
- `examples`: PyTorch and `torchvision` for shipped training examples.
- `interp`: TransformerLens, SAELens, `nnsight`, and `circuit-tracer` for mechanistic interpretability.
- `notebook`: Interactive Jupyter and notebook widgets (`anywidget`).

`caliper setup --python` prints the managed interpreter path, thus user scripts can run directly in that environment:

<!-- recipe -->
```sh
"$(caliper setup --python)" -m caliper.examples.mnist
```

To remove an optional Python feature from the private environment, run `caliper setup --remove <feature>`:

<!-- recipe -->
```sh
caliper setup --remove interp
caliper setup --remove examples notebook
```

Removal uninstalls the packages of each named feature and keeps any package that another installed feature still needs. If you remove `torch`, Caliper also removes `examples` and `interp` because both depend on PyTorch. See [`caliper setup`](../reference/cli.md#caliper-setup) for all options.

## Demo Setup

Caliper separates built-in demos from optional external demos, and thus the base install stays small. Built-in MNIST (`mnist`) ships inside Caliper App and needs only the `examples` Python feature (`caliper setup examples`). Optional external demos such as `circuit-trace` and `stable-diffusion` live in separate repositories and install on demand through `caliper demo`.

Open **Settings > Demos** to install an external demo and accept its model license.
Return to Home and double-click the external demo under **Demos**. If the demo has no launch entry, the app shows a note.
The row shows **Ready**, **Not installed**, **Needs model download**, **Installing**, or **Update required**.
If an installation differs from the registry pin or lacks launch files, click **Update** before launch.
For a demo with a launch entry, Caliper can open the workspace and its default instrument.
Caliper App starts only the shipped MNIST demo, thus it starts no run of an installed demo. For a demo with a script, the launch notice can give the script path. Run that script with the Python of the demo's virtual environment, and Caliper App attaches to it.

**Stable Diffusion** opens **Model 3D**. Its script capture.py, in the scripts folder of the demo repository and run with the arguments `--live --with-daam --no-export` from that repository folder, captures all 51 U-Net evaluations with DAAM maps.
Open **Word Attribution** from **Instruments** during or after that capture to inspect the retained steps.
Both instruments share one capture in the workspace session.
**Fine-Tune** attaches to the run of the script finetune.py, in the caliper_diffusion package of the demo repository, with the arguments `--steps 200 --sample-every 50`.
Caliper cannot fork a run.

Installed instruments have the **Demo** tag in the Instruments list.
Their runs use the demo's virtual environment, cache paths from `env.sh`, and license receipt from `demo.json`.
The first run downloads missing model files after license acceptance.
Circuit Trace still requires its repository CLI because its pinned revision has no instrument manifests or managed producer script.

The terminal provides a second way to list, install, update, and remove demos:

<!-- recipe -->
```sh
caliper demo list
caliper demo install circuit-trace
caliper demo install stable-diffusion --accept-license
caliper demo install circuit-trace --accept-license --no-models
caliper demo update circuit-trace
caliper demo update
caliper demo remove circuit-trace
```

External demos and their model weights carry separate licenses. The interactive prompt lists the identifiers that require confirmation before a download. An update can reuse earlier acceptance. Pass `--accept-license` to confirm those terms in scripts or CI without a prompt. Pass `--no-models` to stop after repository checkout and environment setup, before model downloads start. Run `caliper demo update` to move an installed demo to the commit that the active Caliper version pins. Pass `<id>` to update one demo, or omit `<id>` to update every installed external demo.

You can also select demos at install time with `sh tools/package/install.sh --from dist/macos --demos <list>`. For an installed bundle, use its installer with `--runtime-only --demos <list>`. Pass `--accept-license` and `--no-models` with `--demos` for non-interactive setup in scripts or CI. Built-in `mnist` installs the `examples` Python feature, while external demo IDs install into `<runtime>/demos/<id>/`.

Each external demo installs in `<runtime>/demos/<id>/`. The installer creates the model folders even with `--no-models`. Each demo folder holds three isolated subdirectories:

- `repo/`: The demo repository at the commit that Caliper pins.
- `venv/`: An isolated virtual environment that `uv` builds with Caliper Py and the demo dependencies.
- `models/`: Model weights and caches, because Caliper points `HF_HOME` to `models/hf` and `TORCH_HOME` to `models/torch`.

`caliper demo remove <id>` deletes the installed demo folder. The app stores its workspace under `<app_data>/demos/<id>/workspace/` ([App-Data Folder](../reference/folders-and-environment.md#app-data-folder)). Removal deletes that workspace too if the runtime folder is the app-data folder. See [`caliper demo`](../reference/cli.md#caliper-demo) for the complete command reference.

## First Open Without Signing

The package script applies an ad-hoc signature to the local app. Open the app from its installation folder. If macOS blocks the first open, use **System Settings**, **Privacy & Security**, and **Open Anyway** for the app you built.

## Uninstall

Run the installer from the source checkout or from the installed `Caliper.app` bundle.

<!-- recipe -->
```sh
sh tools/package/install.sh --uninstall
sh /Applications/Caliper.app/Contents/Resources/install.sh --uninstall
```

Use the path to your app if it is in a different folder. Pass the same `--prefix <dir>` that you used at install time.

The uninstall removes the app, command link, caches, profile entry and private Python runtime. It keeps your files in the [app-data folder](../reference/folders-and-environment.md#app-data-folder). To delete that folder and its contents, add `--purge`.

<!-- recipe -->
```sh
sh tools/package/install.sh --uninstall --purge
```

On Linux, `sh "$HOME/.local/share/caliper/install.sh" --uninstall` removes the default installation and keeps your data. The installer removes recorded package files only inside the prefix. It keeps files in linked folders outside the prefix. The record names the private Python folders that the installer removes with their contents.

## Source Build

Use these steps to build the native executable and wheel separately.

### Requirements

Caliper builds on macOS and Windows with standard native toolchains. Every platform requires Git, CMake 3.20 or later, Ninja, and Python 3.12 or later. The native presets and the wheel build require Rust because they build the runtime WGSL compiler from source.

macOS requires macOS 14 (Sonoma) or later on Apple Silicon, Xcode Command Line Tools, and the Metal compiler (`xcrun --find metal`). Windows requires Visual Studio 2022 (MSVC v143) in an x64 developer prompt and a Vulkan driver. An optional CUDA Toolkit enables CUDA tensor paths on Windows, while CMake fetches Vulkan headers, `volk`, and `glslang` automatically.

<!-- by hand: This table compares the tools and dependencies required by each platform. -->
| Platform or Tool | Requirement | Purpose |
|---|---|---|
| macOS | macOS 14 (Sonoma) or later on Apple Silicon, Xcode Command Line Tools, Metal compiler | Native Metal backend and PyTorch MPS |
| Windows | Visual Studio 2022 (MSVC v143), Vulkan driver, optional CUDA Toolkit | Native Vulkan backend and optional CUDA interop |
| Build tools | Git, CMake 3.20 or later, Ninja | Submodules, CMake presets, and native builds |
| Python | Python 3.12 or later, `pip` or `uv` | Caliper Py and example scripts |
| Rust | `cargo` and `rustc` when `CALIPER_WGSL_FROM_SOURCE=ON` | Build the runtime WGSL compiler from source |

### Caliper App

Initialize all third-party Git submodules from the repository root before the first configure. Use a fresh clone for `init-submodules.sh` because it removes existing submodules and build folders. Run it on macOS or Git Bash. On Windows Command Prompt, run `init-submodules.bat`. Then configure and compile the `release` preset.

<!-- recipe -->
```sh
./init-submodules.sh
cmake --preset release
cmake --build --preset release
```

The built executable lands at `cmake-build-release/caliper` on macOS and `cmake-build-release\caliper.exe` on Windows. Use the `release-notorch` preset instead when you need only the app and no LibTorch instruments or torch tests. That preset sets `CALIPER_WITH_TORCH=OFF` and skips the LibTorch download.

<!-- recipe -->
```sh
cmake --preset release-notorch
cmake --build --preset release-notorch
```

Authors who build C++ instruments against Caliper SDK (`caliper-sdk`) install the `sdk` component into a local prefix.

<!-- recipe -->
```sh
cmake --install cmake-build-release --prefix "$HOME/caliper-sdk" --component sdk
```

### Caliper Py

Caliper Py builds from the repository root through `scikit-build-core` and `nanobind`. Activate a Python 3.12 or later virtual environment before you build or install. The macOS wheel builds `libcaliper` and DuckDB. The Linux wheel builds the native network sender. Both builds reuse the build directory at `build/<wheel-tag>`. For CUDA training on DGX Spark, see [Linux Training Build](../development/setup-and-build.md#linux-training-build).

To include the WebAssembly views in the wheel, build them before you build the wheel. See [WebAssembly Views](../development/setup-and-build.md#webassembly-views).

<!-- recipe -->
```sh
python tools/package/build_wasm.py
```

Build a wheel with `uv` or install the package directly with `pip` from the repository root.

<!-- recipe -->
```sh
uv build --wheel
pip install dist/caliper-*.whl
```

To install directly from a source checkout, run `pip install .` or install editable with extras.

<!-- recipe -->
```sh
pip install .
pip install -e ".[examples]"
```

Select optional extras with bracket syntax, such as `pip install "caliper[examples]"` or `pip install "caliper[examples,notebook]"`.

### Optional Extras

The root `pyproject.toml` file splits optional Python dependencies by workflow, and base installs stay small. User extras cover PyTorch, shipped examples, Jupyter notebooks, interpretability tools, and Caliper AI. The `[test]`, `[docs]`, and `[site]` extras serve **Contributors only** and never ship as user runtime dependencies.

<!-- BEGIN checked build extras -->
| Extra | Audience | What It Adds | When to Install |
|---|---|---|---|
| `[torch]` | Users | PyTorch (`torch`) for tensor views and model hooks | Install when a script streams PyTorch tensors and PyTorch is absent |
| `[examples]` | Users | PyTorch (`torch`) and `torchvision` | Install to run `python -m caliper.examples.mnist` and other shipped examples |
| `[agent]` | Users | `pydantic-ai-slim[anthropic]`, `anthropic`, and `openai` for `caliper-agent` | Install to run Caliper AI from the command line |
| `[site]` | **Contributors only** | Playwright for the site checks | Install to test the landing page in Chromium. |
| `[docs]` | **Contributors only** | Pinned MkDocs, Material theme, `mkdocstrings`, `ruff`, and `sternbild-docs` | Install in a separate contributor environment to build and check docs |
| `[test]` | **Contributors only** | `pytest`, schema validators, `pyarrow`, agent test packages, and interpretability packages | Install in a contributor environment to run repository test suites |
| `[notebook]` | Users | `anywidget` interactive notebook widgets | Install to display Caliper JS views inside JupyterLab or notebook cells |
| `[interp]` | Users | PyTorch, Hugging Face libraries, `transformer-lens`, `sae-lens`, `nnsight`, and attribution packages | Install for mechanistic interpretability captures, dictionary queries, and attribution graphs |
<!-- END checked build extras -->

## Installation Check

Verify an install from a local package in a terminal.

<!-- recipe -->
```sh
caliper info
"$(caliper setup --python)" -c "import caliper; print(caliper.__version__)"
```

From the repository root, run these commands to verify a source build of Caliper App.

<!-- recipe -->
```sh
./cmake-build-release/caliper info
python -c "import caliper; print(caliper.__version__)"
```

`caliper info` prints the Caliper App version, Instrument ABI epoch, Caliper SDK version, UI-stack hash, and available host services. The Python check prints the installed package version (`0.1.0`) and opens neither a window nor a GPU context.

For the Linux training build, activate the environment with the installed wheel. From outside the checkout, check that the package and native network module import successfully.

<!-- recipe -->
```sh
python -c "import caliper, caliper._netio; print(caliper.__version__)"
```

Use [Linux Training Build](../development/setup-and-build.md#linux-training-build) to check the installed C++ library and run the CUDA trainers with a subscriber.

For the complete generated catalog of shipped deliverables and pinned dependency versions, see [Packages and Dependencies](../reference/packages-and-dependencies.md).

## Windows Support

The packaged installers target Apple Silicon macOS and Linux aarch64. Windows users build from source. The Windows CLI refuses `caliper setup` and `caliper demo`. The [Plan](../roadmap/plan.md#outside-the-plan) gives the state of Windows work.
