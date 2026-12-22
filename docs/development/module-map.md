# Module Map

This page maps every source directory, native build target, Python module, Caliper JS bundle, and Rust crate of the current tree. Contributors can trace any subsystem from its source folder to its CMake, Python, Node, or Cargo target. [System Architecture](system-architecture.md) gives the layers, their dependency rules and the target layer of each folder.

## Caliper App and Public Interfaces

The native C++ and Objective-C++ tree for Caliper App starts at `src/app/main.cpp`, `src/protocol/base/app_paths.cpp`, and `src/runtime/`. Public C headers for the Caliper C++ view part sit in `sdk/c/include/caliper/` (`embed.h`, `live.h`, `live_views.h`, `live_net.h`). Caliper SDK headers, CMake rules, and test fixtures sit in `sdk/instrument/` (`sdk/instrument/include/caliper/`, `sdk/instrument/cmake/`, `sdk/instrument/testing/`). Files in `src/core/`, `src/cli/` and `src/runtime/` implement instrument manifests, negotiation, crash guards, Caliper CLI dispatch, `JobSystem`, `tensor_bridge.cpp`, and DuckDB stores (`metrics_store.cpp`, `feed_store.cpp`, `artifact_store.cpp`, `data_store.cpp`). The device service uses the adapter registry for device queries. `src/core/platform/` holds OS sensors.

`src/compute/device/cuda/` holds the driver, storage pool and image kernels. Vulkan exports memory and timeline handles to the adapter. `src/compute/gfx/` provides `caliper_gfx::Backend`, validation, handle tables, uniform arenas, `metal_backend.mm`, `recording_backend.cpp`, and the backend interface. The generated WGSL tables are in `src/gpu/shaders/`. `src/runtime/renderer/` implements `HostRenderer` for Metal (`metal_renderer.mm`), Vulkan (`vulkan_renderer.cpp`), and browser WebGPU (`webgpu_renderer.cpp`, `webgpu_backend.cpp`). `src/runtime/scene/` owns `SceneTree`, orbit and pinhole cameras, `label_layout.cpp`, picking, paths, and scale bars in `caliper_scene`. `src/runtime/draw/` connects scene batches and WGSL pieces to `caliper_gfx` through `DrawRuntime`, `DrawHost`, `ScenePieces`, and `library_pieces.cpp`.

Large host translation units split along clear functional seams so builds stay modular and fast. In `src/protocol/net/`, the hub separates lifecycle (`hub.cpp`), per-viewer flow control (`hub_flow.cpp`), producer sessions (`hub_producer.cpp`), scene bundles (`hub_scene.cpp`), and viewer subscriptions (`hub_viewer.cpp`). In the same directory, the Caliper Net wire-protocol codec separates core frames (`wire.cpp`), controls and interpretation (`wire_controls.cpp`), GPU programs and resources (`wire_programs.cpp`), scenes (`wire_scene.cpp`), and timelines (`wire_timelines.cpp`). In `src/app/builder/`, the side chat splits its state machine (`side_chat.cpp`), agent discovery (`side_chat_agents.cpp`), its view (`chat_display.cpp`), and rectangle layout (`side_chat_layout.cpp`). The view holds the ImGui draw routines and links no agent code: it reads the conversation as data and changes it through an actions interface. In `src/runtime/live/`, typed live views split C entry points (`live_views.cpp`), ImGui windows (`live_views_draw.cpp`), and scene panels (`live_views_scene.cpp`). In `src/compute/live/`, `live_run.cpp` and `live_client.cpp` implement the portable POSIX core (`caliper_live_posix`) for shared-memory sessions on macOS and Linux.

`src/core/runner/` implements managed child processes and viewer links in `caliper_runner`. Its files are `model_runner.cpp`, `run_connection.cpp`, `child_process_posix.cpp`, and `child_process_win.cpp`. On macOS, `src/runtime/instrument_process/` builds `caliper-instrument-host` and `caliper_process_services` for out-of-process library instruments, `IOSurface` frames, and store proxies over Arrow IPC. Other host subdirectories supply Caliper API routes (`src/app/api/`), offscreen screenshots (`src/app/shell/`), host catalog adapters (`src/runtime/catalog_providers/`), and the Caliper C++ view part wrappers (`src/runtime/embed/`). Top-level pages live in `src/app/pages/`, headless GPU derive passes live in `src/compute/producer/`, native blueprint rendering lives in `src/runtime/blueprint_runtime/`, and Sternbild UI assets live in `src/runtime/ui/`.

The entry point in `src/app/main.cpp` dispatches Caliper CLI and starts Caliper App. The header `src/app/application/application.h` declares `CaliperApp`, the window title function and the stop flag in the `caliper_app` namespace. The class stores the pointer state from `window_input.h` and the demo probes from `demo_feature_probe.h`. CMake compiles each source file separately. A change to one method body requires a new build of that file and a link of the app.

| Source in `src/app/application/` | Responsibility |
|---|---|
| `application.cpp` | Startup, window and pointer state, desktop menus and shutdown |
| `frame_loop.cpp` | Frame order, zoom shortcuts, page draw, scripted input, status and frame log |
| `workspace.cpp` | Workspace selection, session setup, paths and recent workspaces |
| `instruments.cpp` | Instrument catalog and launch, blueprint navigation, file drops and teardown of instrument and blueprint pages |
| `demos.cpp` | Python feature checks, demo catalog and launch |
| `live.cpp` | Live attachment, events, controls, live page entry and exit, and model runner |
| `api.cpp` | Caliper API server, request dispatch and browser handoff |

| Folder | CMake Targets | Role |
|---|---|---|
| `src/app/application/` | `caliper` | Class declaration, method definitions and shared helpers for `CaliperApp` |
| `src/app/api/` | `caliper_api`, `caliper_api_session` | Caliper API (`/v0`), tokens, `CommandGateway` |
| `src/app/shell/` | `caliper` | Offscreen capture driver (`shot.cpp`) |
| `src/app/builder/` | `caliper_builder_pane`, `caliper_side_chat`, `caliper_widget_surface`, `caliper_agent_settings`, `caliper_runs_panel` | `AppSession`, `BlueprintPage`, `BuilderPane`, `SideChat`, approvals |
| `src/runtime/catalog_providers/` | `caliper_catalog_providers` | Live view, OS feed, and `MetricsCatalog` adapters |
| `src/runtime/draw/` | `caliper_draw`, `caliper_draw_host` | `DrawRuntime`, `DrawHost`, `ScenePieces`, `library_pieces.cpp` |
| `src/runtime/embed/` | `libcaliper`, `caliper_embed` | The Caliper C++ view part C interface (`embed_core.cpp`, `embed_views.cpp`) |
| `src/compute/device/` | `caliper_device` | Device registry, host adapter and external memory description |
| `src/compute/gfx/` | `caliper_gfx` | GPU core, `metal_backend.mm`, colormaps and shaders in `src/gpu/` |
| `src/runtime/instrument_process/` | `caliper-instrument-host`, `caliper_process_services` | macOS out-of-process library instrument host (`child.mm`, `surface.mm`, `shared_surface.mm`, service proxies) |
| `src/runtime/live/` | `caliper_live_posix`, `libcaliper`, `caliper-viewer` | Portable POSIX core in `src/compute/live/` (`live_run.cpp`, `live_client.cpp`), `ShmSource`, `NetSource`, `SceneView`, `live_views_*.cpp` (Caliper Viewer) |
| `src/protocol/net/` | `caliper_net` | WebSocket server/client, `wire_*.cpp`, `hub_*.cpp` |
| `src/app/pages/` | `caliper` | Landing screen and instrument page |
| `src/compute/producer/` | `caliper_producer` | Windowless GPU runtime for Python derive passes |
| `src/runtime/renderer/` | `caliper_metal_backend`, `caliper_vulkan_backend`, `caliper_view_layer` | Metal, Vulkan, CUDA driver, WebGPU renderers |
| `src/core/runner/` | `caliper_runner` | `ModelRunner`, `RunConnection`, POSIX/Win32 child processes |
| `src/runtime/scene/` | `caliper_scene` | `SceneTree`, cameras, `label_layout.cpp`, picking |
| `src/runtime/blueprint_runtime/` | `caliper_blueprint_runtime`, `caliper-blueprint-shot` | Native ImGui and ImPlot instrument runtime |
| `src/runtime/ui/` | `caliper_sternbild_ui` | Sternbild theme tokens, fonts, dock layout |

### Node Editor Module

The node editor (`src/app/builder/node_editor_*.cpp`) shows the open blueprint as a graph in Build mode. It reads `OpenBlueprint` from the session and sends every change through `BuilderPort`. It never reads the internals of `src/runtime/blueprint_runtime/`, `ui_imgui.cpp` or `blueprint_page.cpp`. Its only live hook is the read-only `BuilderPort::live_snapshot()`. [Node Editor](../builder/node-editor.md) describes the feature for users.

The editor draws with the vendored `imnodes` library in `third_party/imnodes/`. The project chose it over `imgui-node-editor` because it is small and builds clean against the pinned Dear ImGui, 16-bit `ImDrawIdx` and the thread-local `GImGui`. It also gives exact screen rectangles to offscreen tests. It has no zoom, and pan, the minimap and node focus replace zoom, because a blueprint holds at most 64 sources and 64 panels.

`src/app/builder/builder_pane.cmake` compiles the library into the static target `caliper_imnodes`. That target defines `IMGUI_DEFINE_MATH_OPERATORS` privately and links `imgui` publicly, thus it takes the definitions of the UI stack. Each builder pane owns one `ImNodesContext` and one `ImNodesEditorContext`. A guard on the frame thread binds both contexts for the draw and resets `GImNodes` on exit.

A node key has the form `<kind>:<id>`, and the editor registers screen rectangles as `graph:node:<key>` and `graph:pin:<key>:<port>`. Each wire edit changes one blueprint field through one command:

| Wire | Blueprint Field | Command |
|---|---|---|
| Catalog origin to source | `Source::catalog` | `source.patch` |
| Source to source | `Source::from` | `source.patch` |
| Resource to program input | `ProgramInput::source`, `Program::bind` | `program.patch` |
| Program output to panel | `ProgramOutput::panel`, `Program::panel` | `program.patch` |
| Source to panel or entity | `Panel::bind`, `Entity` | `panel.patch`, `entity.set` |
| Control or pick to state | `Control::bind`, `options.select` | `control.patch`, `panel.patch` |

The patch commands accept no `x` key. Thus a node drag writes the positions into the root extension `x.node_editor` with one `blueprint.set_text` command. A compound wire runs as one plan group, and a failed step undoes the whole group.

### Caliper C++ Tensor Views

`sdk/cpp/include/caliper/torch.hpp` exposes the model hooks and manages their lifetime. It includes `detail/torch_tensor.hpp` for tensor conversion and the view overloads. Callers still include `caliper/torch.hpp`.

### Caliper CLI

`src/cli/cli.h` parses the arguments and declares the commands. `src/cli/cli.cpp` dispatches the commands and implements instrument operations, reports and the hub. Build, setup and demo commands keep their own source files.

### UI Piece Runtime

The headers in `src/runtime/interface_engine/` separate frame data from the draw interface. `ui_frame.h` defines inputs, writes and results. `ui_backend.h` defines the draw options and the calls that each host implements. `ui_vm.h` exposes the piece checks and the VM that runs a piece.

## Headless Builder Modules

The file `src/core/CMakeLists.txt` adds 11 modules from `src/core/`, `src/compute/` and `src/agent/`. Each module keeps its headers and tests with the implementation.

Inside `src/core/session/`, the core `Session` class splits across five translation units. `session.cpp` handles lifecycle and journal replay, `session_catalog.cpp` handles catalog and loader commands, and `session_blueprint.cpp` handles open-blueprint and `panel.data` commands. `session_preview.cpp` handles review and stacked previews, while `session_permissions.cpp` handles approvals and policy files. Dedicated handler files cover interventions (`intervene_commands.cpp`), run controls (`run_commands.cpp`), hosted runs (`runner_commands.cpp`), and browser blueprint reads (`panel_data_viewer.cpp`). Additional handler files cover pieces (`piece_commands.cpp`), GPU programs (`program_commands.cpp`), resources (`resource_commands.cpp`), annotations, cameras, cursors, entities, selection, and state.

The command layer in `src/core/commands/command_table.cpp` defines every typed command and generates `src/core/commands/command_table.json` through `caliper-builder-command-table`. [Caliper MCP Commands](../reference/mcp-commands.md) documents every agent-visible command derived from that table.

The programmable graphics library in `src/compute/programs/library/` holds four shared WGSL library modules and 15 built-in library pieces. The shared modules in `src/compute/programs/library/lib/` are `camera`, `colormap`, `easing`, and `pick` (`1.wgsl` each). The 15 version-1 library pieces in `src/compute/programs/library/pieces/` are `arrows`, `attribution_graph`, `boxes`, `depth`, `frustum`, `heat_grid`, `image`, `lines`, `logit_bars`, `mesh`, `path`, `points`, `segmentation`, `surface`, and `token_strip`. `src/compute/programs/programs_text.cmake` embeds all library modules and pieces directly into both the native app and the WebAssembly build.

| Module | Public Headers | Targets | Role |
|---|---|---|---|
| `src/core/blueprint/` | `src/core/blueprint/` | `caliper_builder_blueprint` | Blueprint v3 TOML/JSON codecs, schemas, validators |
| `src/compute/programs/` | `src/compute/programs/` | `caliper_builder_programs` | WGSL sandbox, reflection, 4 library modules, 15 pieces |
| `src/core/text/` | `src/core/text/` | `caliper_builder_text` | Bound text templates (`bound_text.cpp`) |
| `src/core/operators/` | `src/core/operators/` | `caliper_builder_operators` | Built-in WGSL compute operators (`path.wgsl`, `surface.wgsl`) |
| `src/core/catalog/` | `src/core/catalog/` | `caliper_builder_catalog` | Source catalog entries, memory providers, tensor samples |
| `src/core/commands/` | `src/core/commands/` | `caliper_builder_commands`, `caliper-builder-command-table` | Registry, schema checks, command table, history, queue |
| `src/core/loaders/` | `src/core/loaders/` | `caliper_builder_loaders` | DuckDB tabular, native tensor/media, Python subprocess loaders |
| `src/agent/acp/` | `src/agent/acp/` | `caliper_builder_acp`, `caliper-acp-harness` | ACP v1 `AcpClient`, JSON-RPC, subprocess wrapper |
| `src/core/session/` | `src/core/session/` | `caliper_builder_session`, `caliper_builder_session_host`, `caliper-builder-host` | Workspace `Session`, resolver, event ring, command handlers |
| `src/agent/mcp/` | `src/agent/mcp/` | `caliper_builder_mcp`, `caliper-mcp` | Caliper MCP stdio bridge to `/v0/commands` |
| `src/agent/sidecar/` | `src/agent/sidecar/` | `caliper_builder_agent`, `caliper-agent-conformance` | OS key store, conformance runner, Caliper AI (`sdk/python/caliper/agent/`) |

## Caliper Py, Interpretability, and Tools

Caliper Py lives in `sdk/python/caliper/`. On Linux and macOS, `sdk/python/CMakeLists.txt` builds `_live.cpp` for shared memory and `_netio.cpp` for network streams. The Vulkan and Metal modules share `_producer_binding.inc` for GPU programs. On macOS, `_native.mm` supplies embedded views. The Metal adapter retains buffers for both modules. For a separate build of `_netio.cpp`, use `tools/build_netio.py`.

`_dataview_request.py` resolves a request against an offer and calculates the payload layout. `_dataview.py` applies the result to tensors and maintains the registry of views.

Core Python modules in `sdk/python/caliper/` split protocol and runtime logic into focused files beside `__init__.py`, `live.py`, and `loader_host.py`. The wire codec splits across `_wire.py`, `_wire_frame.py`, `_wire_messages.py`, `_wire_controls.py`, `_wire_dataview.py`, `_wire_programs.py`, `_wire_recordings.py`, and `_wire_scenes.py`. Controls and interventions split across `_controls.py`, `_controls_blueprint.py`, `_controls_interventions.py`, `_controls_selection.py`, `_intervention_protocol.py`, `_interpret_protocol.py`, and `_ablate.py`. GPU program management splits across `_programs.py`, `_programs_types.py`, `_programs_cadence.py`, `_programs_outputs.py`, `_programs_pieces.py`, and `_programs_step.py`. Model hooks and managed runs live in `_watch.py`, `_watch_run.py`, `_managed.py`, and `_adapter.py`. Network and local routes split across `_net.py`, `_net_native.py`, `_net_ring.py`, `_net_controls.py`, `_net_dataview.py`, `_net_programs.py`, `_net_scene.py`, `_ring.py`, `_dataview.py`, `_scene.py`, `_scene_pieces.py`, `_inproc.py`, `_widget.py`, `_assets.py`, `_colors_gen.py`, and `_convert.py`.

The mechanistic interpretability package in `sdk/python/caliper/interp/` has a public interface in `__init__.py`. `_features.py` provides dictionary access and the hooks for feature edits. `_backend.py` wraps TransformerLens, `circuit-tracer`, and `sae-lens`, while `_graph.py` builds attribution graphs and publishes device tensors. `_index_build.py` defines the disk format and builds the index. `_index.py` serves disk and live feature example indexes, `_sweep.py` runs batched `hook_resid_pre` patch recovery, and `_validate.py` verifies direct effects through ablations. `_output.py` computes baseline versus steered probabilities and greedy continuations, while `_prompt.py` enforces bounded tokenization. `_publish.py` manages named device tensors and watch leases, while `_labels.py` and `_feature_labels.py` pack UTF-8 piece labels. `_memory.py` enforces machine-derived memory budgets and OS memory-pressure reactions, and `_admission.py` validates local checkpoints.

Hosted interpretability RPC and interactive inference runs live in the final eight modules of `sdk/python/caliper/interp/`. `_service.py` owns the step-boundary `InterpretationService` queue. `_entry.py` serves as the native managed-run entry point into `_hosted.py` (`HostedInference`). Three helper modules handle resources (`_hosted_resources.py`), RPC dispatch (`_hosted_service.py`), and selection or slider clamps (`_hosted_controls.py`). Two final helpers handle circuit presets (`_hosted_presets.py`) and progress status parameters (`_hosted_progress.py`).

Utilities and Rust shader crates live under `tools/`. `tools/interp/` holds three scripts: `build_index.py` for offline feature example indexes, `stop_records.py` for dictionary stop records, and `text_stream.py` for deterministic FineWeb-Edu partitions. `tools/shaders/` holds `generate.py`, `test_generate.py`, `validate_spirv.py`, and two Rust crates. `tools/shaders/caliper-wgsl/` builds the static `caliper_wgsl` runtime WGSL-to-MSL/SPIR-V compiler library. `tools/shaders/naga-driver/` builds `caliper-naga-driver` to translate built-in shaders in `src/gpu/shaders/` into committed C++ headers.

| Area | Key Files | Role |
|---|---|---|
| Native extensions | `sdk/python/src/_native.mm`, `_live.cpp`, `_netio.cpp`, `_producer.cpp`, `_producer.mm` | Embedded views, shared memory, network streams, Vulkan and Metal producers |
| Caliper Py | `sdk/python/caliper/_wire*.py`, `_controls*.py`, `_programs*.py`, `_watch*.py`, `_net*.py` | the Caliper Net wire protocol (version 3.2) codec, controls, GPU programs, hooks, streaming |
| Interpretability | `sdk/python/caliper/interp/_backend.py`, `_features.py`, `_graph.py`, `_index_build.py`, `_index.py`, `_sweep.py`, `_validate.py`, `_output.py`, `_service.py`, `_hosted*.py`, `_memory.py`, `_admission.py` | TransformerLens backend, traces, indexes, patching, hosted runs |
| Interp scripts | `tools/interp/build_index.py`, `stop_records.py`, `text_stream.py` | Offline index builder, stop records, token streams |
| Rust crates | `tools/shaders/caliper-wgsl/`, `tools/shaders/naga-driver/` | Runtime WGSL compiler library and build-time shader driver |

## Caliper JS and WebAssembly Targets

Caliper JS in `web/` compiles TypeScript sources with `esbuild` (`web/build.mjs`) into five distributable bundles. `tools/build_web.py` copies all five bundles into `sdk/python/caliper/_web/`, where both the Python server and the native executable read them. `caliper-view.js` exports `<caliper-view>` and `<caliper-controls>`, while `caliper-widget.js` and `caliper-controls-widget.js` provide Jupyter anywidgets. `index.html` packages the standalone browser page with inlined fonts and script. `blueprint.html` packages the `/v0/blueprint` instrument page that the native `caliper` executable embeds at build time.

Source folders under `web/src/` mirror the native protocol and blueprint runtime boundaries beside top-level entries (`index.ts`, `element.ts`, `controls.ts`, `widget.ts`, `controls-widget.ts`, `wasm.ts`). `web/src/protocol/` splits wire protocol (version 3.2) support across `codec.ts`, `frame.ts`, `messages.ts`, `controls.ts`, `scenes.ts`, `programs.ts`, `timelines.ts`, and `param-text.ts`. `web/src/render/` holds `palette.gen.ts` (generated from Sternbild v2 tokens `design-v2.1.0`), `colormaps.gen.ts` (all 16 colormaps), `colormap.ts`, and `heatmap-2d.ts`.

| Folder | Key Files | Role |
|---|---|---|
| `web/src/client/` | `socket.ts`, `stream.ts` | WebSocket client, reconnects, subscriptions |
| `web/src/controls/` | `run.ts` | Run bar, parameter inputs, actions, text parameters |
| `web/src/mock/` | `mock.ts`, `static.ts`, `tensor.ts` | Deterministic mock streams for tests |
| `web/src/page/` | `index.html`, `main.ts`, `viewer.ts`, `caliper-view.d.ts` | Standalone browser page shell |
| `web/src/protocol/` | `codec.ts`, `frame.ts`, `messages.ts`, `controls.ts`, `scenes.ts`, `programs.ts`, `timelines.ts`, `param-text.ts` | TypeScript wire protocol (version 3.2) codec and UTF-8 text parameters |
| `web/src/render/` | `palette.gen.ts`, `colormaps.gen.ts`, `colormap.ts`, `heatmap-2d.ts` | Generated v2 tokens, 16 colormaps, Canvas 2D heatmap |
| `web/src/blueprint/` | `index.html`, `main.ts`, `page.ts`, `layout.ts`, `prepare.ts`, `draw.ts`, `plot.ts`, `controls.ts`, `programs.ts`, `types.ts`, `format.ts`, `look.ts` | Browser blueprint runtime over `/v0/blueprint` |
| `web/src/views/` | `base.ts`, `box3d.ts`, `camera.ts`, `heatmap.ts`, `histogram.ts`, `info.ts`, `interact.ts`, `picker.ts`, `plot.ts`, `points.ts`, `series.ts`, `theme.ts` | Canvas 2D fallback views, 3D camera, pickers |

The WebAssembly build in `web/wasm/CMakeLists.txt` is an independent Emscripten CMake project pinned by `web/wasm/emscripten-version.txt`. It builds three static libraries (`caliper_view_layer`, `caliper_blueprint_reader`, and `caliper_wire`) and links them into the `caliper-views` executable with `--use-port=emdawnwebgpu`. `caliper_view_layer` compiles the shared live views, scene core, `DrawRuntime`, `ScenePieces`, `library_pieces.cpp`, `webgpu_renderer.cpp`, `webgpu_backend.cpp`, ImGui, and ImPlot. `caliper_blueprint_reader` compiles the subset of `src/core/blueprint/` needed to read `piece.toml` manifests, and `caliper_wire` compiles `src/protocol/net/wire*.cpp`. `tools/build_wasm.py` compiles `web/wasm/` and stages `caliper-views-loader.js`, `caliper-views.js`, and `caliper-views.wasm` into `sdk/python/caliper/_web/` (while `tools/fetch_wasm.py` downloads those outputs from CI artifacts).
