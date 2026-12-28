# Module Map

This page maps source folders to modules, public headers and build targets. [System Architecture](system-architecture.md#layers) gives the layer order. [Migration State](system-architecture.md#migration-state) gives the limits of the current build. A target can still compile sources from more than one layer.

## Caliper App and Public Interfaces

The shell in `src/app/shell/` handles desktop settings, demo workspaces, stream attachment and `caliper shot`. The pages in `src/app/pages/` show the start screen, workspace tabs and instruments. The platform services in `src/app/platform/` supply the desktop menu, folder picker and browser launch.

The builder interface in `src/app/builder/` connects the window to the headless [builder modules](#headless-builder-modules). The side chat separates conversation state, agent discovery, display and layout. The display reads conversation data and sends changes through the actions interface. The Caliper API server in `src/app/api/` sends commands through the session gateway.

The entry point in `src/app/main.cpp` dispatches Caliper CLI in `src/cli/` and starts Caliper App. The entry point adapts the stop signals to the `StopRequest` in `src/app/shell/stop_request.h`, and the frame loop reads that request. The header `src/app/application/application.h` declares `CaliperApp` and the window title function in the `caliper_app` namespace. The class stores the pointer state from `window_input.h` and the demo probes from `demo_feature_probe.h`. CMake compiles the source files separately. A change to one method body requires a new build of that file and a link of the app.

<!-- by hand: The add_executable() call in CMakeLists.txt lists the application files. -->
| Source File | Responsibility |
|---|---|
| `api.cpp` | Caliper API server, request dispatch and browser handoff |
| `application.cpp` | Startup, window and pointer state, desktop menus and shutdown |
| `application.h` | Declaration of `CaliperApp` and the window title function |
| `demo_feature_probe.h` | Shared demo feature probes |
| `demos.cpp` | Python interpreter selection, shared feature probes, demo catalog and launch |
| `frame_loop.cpp` | Frame order, zoom shortcuts, page draw, settings visibility, status, diagnostic samples and frame log |
| `instrument_start.h` | Start of an instrument, with recovery of the interface and the end of its jobs after a throw |
| `instruments.cpp` | Instrument catalog and launch, blueprint navigation, file drops and teardown of instrument and blueprint pages |
| `live.cpp` | Startup attachment, events, controls, live page entry and exit, and model runner |
| `ui_drivers.cpp` | Hidden input scripts, pointer events and scene probes |
| `window_input.h` | Pointer state for `CaliperApp` |
| `workspace.cpp` | Workspace selection, session setup, paths and recent workspaces |

<!-- by hand: The table selects related targets across platforms and layers. -->
| Folder | CMake Targets | Role |
|---|---|---|
| `src/protocol/base/` | `caliper_app_paths`, `caliper_sha256`, `caliper_thread_role` | App paths, hashes and the thread role |
| `src/protocol/platform/` | `caliper_app_paths`, `caliper_system` | OS implementations of the functions in `base/system_paths.h` and `base/process_info.h`, clocks and memory queries |
| `src/protocol/net/` | `caliper_wire`, `caliper_sender`, `caliper_net` | Caliper Net codecs, WebSocket client and hub |
| `src/compute/device/` | `caliper_device` | Device registry, external memory and `host`, `metal` and `cuda` adapters |
| `src/compute/gfx/` | `caliper_gfx`, `caliper_view_layer` | Graphics interface and backend implementations |
| `src/compute/live/` | `caliper_live_posix` | Shared memory client and session reader |
| `src/compute/producer/` | `caliper_producer` | GPU programs in the producer process |
| `src/compute/wgsl/` | `caliper_wgsl` (`caliper::wgsl`) | Runtime WGSL compiler for MSL, SPIR-V and CUDA C++ |
| `src/core/jobs/`, `src/core/stores/`, `src/core/platform/` | `caliper_jobs`, `caliper_stores`, `caliper_platform`, `caliper_crash_guard`, `caliper_signal_handler` | Jobs, data stores, crash guard and signal handlers |
| `src/core/runner/`, `src/core/workspace/` | `caliper_runner`, `caliper_workspace_files` | Managed runs and workspace files |
| `src/gpu/colormaps/`, `src/gpu/shaders/` | `caliper_colormaps`, `caliper_draw`, `caliper_ui_vm` | Color tables and shader programs |
| `src/runtime/instrument_host/`, `src/runtime/embed/` | `caliper_host_lib`, `libcaliper`, `caliper_embed` | Manifest, negotiation, loader, surface session contract, host services, embedded views and the slot image in `slot_image.h` |
| `src/runtime/instrument_process/` | `caliper-instrument-host`, `caliper_process_services`, `caliper_surface` | Separate instrument process, shared surfaces for Metal and Vulkan, and service proxies |
| `src/runtime/scene/`, `src/runtime/draw/` | `caliper_label_layout`, `caliper_scene`, `caliper_draw`, `caliper_draw_host` | Scene tree, cameras, the camera click rule, labels, picks and piece draws |
| `src/runtime/renderer/` | `caliper_metal_backend`, `caliper_vulkan_backend`, `caliper_view_layer`, `caliper_tensor_extent` | Metal, Vulkan and WebGPU renderers, native backend selection in `renderer_factory.h` and tensor spans in `tensor_extent.h` |
| `src/runtime/live/` | `libcaliper`, `caliper-viewer`, `caliper_blueprint_runtime`, `caliper_view_layer` | Live sources, views, scene viewports and Caliper Viewer |
| `src/runtime/tensor_bridge/`, `src/runtime/audio/` | `caliper_tensor_bridge`, `caliper_audio_engine` | Tensor transfer and audio |
| `src/runtime/catalog_providers/` | `caliper_catalog_providers` | Live views, OS feeds and metrics |
| `src/runtime/blueprint_runtime/` | `caliper_blueprint_runtime`, `caliper-blueprint-shot` | Native blueprint pages and captures |
| `src/runtime/interface_engine/` | `caliper_ui_vm`, `caliper_ui_vector`, `caliper_ui_imgui` | Luau pieces, draw commands and the shared selection snapshot in `pick_mask.h` |
| `src/runtime/ui/` | `caliper_sternbild_ui` | Theme, fonts, dock layout, shared marks, and the tab row, page bar and run item of a window |
| `src/runtime/loading/` | `caliper`, `caliper_blueprint_runtime`, `caliper_page_runtime` | Load progress, run status and page covers |
| `src/cli/` | `caliper_cli_setup`, `caliper_cli` | Command line, setup and demos |
| `src/app/application/` | `caliper` | Class declaration, method definitions and shared helpers for `CaliperApp` |
| `src/app/alive/`, `src/app/api/` | `caliper_alive`, `caliper_api`, `caliper_api_session` | Connection state, tokens, commands and snapshots |
| `src/app/chat/` | `caliper_side_chat` | Conversation data and agent presence input |
| `src/app/builder/` | `caliper_builder_pane`, `caliper_side_chat`, `caliper_widget_surface`, `caliper_agent_settings`, `caliper_runs_panel` | Builder session, document actions, demo publication, side chat and approvals |

The hub in `src/protocol/net/` separates lifecycle, flow control, producer sessions, scene bundles and viewer subscriptions. The wire codec in the same folder handles frames, controls, programs, scenes and timelines. On macOS and Linux, `src/compute/live/live_client.cpp` and `src/compute/live/live_run.cpp` read local sessions. The views in `src/runtime/live/` consume local or network data. The app and Caliper Viewer share the view code.

In `src/compute/producer/`, `producer_declarations.inc` checks program and piece declarations. The runtime in `producer_runtime.inc` owns device resources and runs the programs.

The producer C interface and device storage share the element types and rank limit in `src/compute/device/tensor_layout.h`.
On Windows, `src/compute/device/platform/handle_win.h` defines the owner of a shared handle. Vulkan export functions stay in `src/compute/gfx/platform/vulkan_win32.cpp`.

The graphics interface in `src/compute/gfx/gfx.h` has Metal, Vulkan, CUDA, WebGPU and recording backends. The CUDA backend in `src/compute/gfx/cuda_backend.cpp` runs compute programs only. For example, `src/compute/gfx/webgpu_backend.cpp` implements the backend for the browser. The renderer that uses it is `src/runtime/renderer/webgpu_renderer.cpp`. The CUDA adapter in `src/compute/device/cuda/` owns the driver table, registered storage, image kernels and the NVRTC loader for GPU programs.

The model runner in `src/core/runner/` uses child processes from `src/core/platform/`. The platform code supplies OS feeds and queries devices through the adapter registry. The subprocess interface in `process_control.h` lets `JobControl` in `src/core/jobs/` interrupt a child process.

The five interfaces under `sdk/` have separate source roots. Caliper SDK and Caliper C++ each supply a header named `caliper/caliper.hpp`. The CMake target selects the include root. The C headers for embedded views use a separate root from the instrument headers.

<!-- by hand: The table compares public entry points across languages and packages. -->
| Interface | Source Root | Public Files | Targets |
|---|---|---|---|
| Caliper SDK | `sdk/instrument/` | `sdk/instrument/include/caliper/abi.h`, service tables, adapters and `sdk/instrument/testing/caliper/fixture_host.h` | `caliper::sdk`, `caliper::ui_stack`, `caliper::sdk_testing` |
| Caliper C++ | `sdk/cpp/` | `sdk/cpp/include/caliper/caliper.hpp`, `embed.hpp` and `torch.hpp` | `Caliper::Caliper`, `Caliper::Embed` |
| C interface for views | `sdk/c/` | `embed.h`, `live.h`, `live_views.h` and `live_net.h` under `sdk/c/include/caliper/` | `libcaliper`, `caliper_embed` |
| Caliper Py | `sdk/python/` | `sdk/python/caliper/` and the native sources in `sdk/python/src/` | `_native`, `_live`, `_netio`, `_producer` |
| Caliper JS | `sdk/js/` | `sdk/js/index.ts` and the custom elements | Browser bundles |

The component `src/runtime/blueprint_runtime/blueprint_scene_shot.h` draws entity scenes for panel requests and blueprint checks.
It keeps no state between calls. Each caller owns its canvas and result.

### Builder Pane

In `src/app/builder/`, `builder_port.h` defines how the pane reads the document and submits commands.
`session_builder_port.cpp` reads the session frame and passes edits to the queue.

`builder_sources.cpp` builds the palette from the blueprint, catalog and piece list. It keeps the filter and the expanded rows.

`builder_plan.cpp` checks a gesture on a copy of the blueprint before the pane submits its commands.

`builder_option_value.cpp` converts panel options to field values and checks edits before the inspector submits them.

`builder_controls.cpp` draws the common buttons, flags and labels on the frame thread.

`builder_fields.cpp` keeps the text of the active field and reports edits to the pane.

`builder_gesture.cpp` assigns one undo group to each gesture and a merge key to each value within the gesture.

`builder_items.cpp` records the item rectangles for the page bar, pane and graph. Each draw pass clears its own items.

`builder_inputs.cpp` keeps the command origin, history and last error. It returns each reply with its edit plan in submission order.

`builder_selection.cpp` tracks the selected row, column and focus. It maps proposed names to blueprint sources after an edit.

`builder_piece_list.cpp` requests a workspace scan and discards replies for older files. The result revision changes only when the rows change.

`builder_pane_pieces.cpp` submits piece commands and reports a source or a workspace change to the dialog.

`builder_piece_dialog.cpp` keeps the pin, fork name, manifest and source files for the active piece action.

`builder_piece_dialog_draw.cpp` draws the menu and modal dialog. It reports the choice and confirmation before it draws the command result.

`builder_save.cpp` keeps the copy offer and the pending instrument reply. The pane checks the document before it sends the save command.

`builder_draft.cpp` keeps the blueprint text, validation errors and the line that the text strip must show.

`builder_bindings.cpp` lists the rows and choices of each panel slot and computes the value of a binding edit.

`builder_transforms.cpp` computes intermediate shapes, edits transform steps and records the range when a slice index needs a clamp.

`builder_drop.cpp` plans additions and drops. It keeps primitive choices until the selection changes and target previews until the text changes.

`builder_properties.cpp` builds property edits, checks them on a blueprint copy and returns the requested focus with the plan.

`node_editor_selection.cpp` keeps the node and link keys and tracks focus across graph updates. The view applies selection requests to ImNodes.

`builder_graph.cpp` plans graph edits and returns requests for the selection and view. The pane submits the plan and applies each request on success.

`builder_graph_live.cpp` converts graph input into live commands. A trigger uses the attachment and run state of one snapshot.

`builder_canvas_input.cpp` tracks claimed areas, pointer presses, drags and divider gestures. The pane applies the resulting edits.

`builder_graph_view.cpp` owns the node editor and shares one live snapshot between the mode bar and graph.

`builder_page_bar.cpp` draws the full or compact page bar. It reports each action to the pane and supplies the refusal item for the status bar.

`builder_palette.cpp` draws the source and primitive lists and reports choices, presses and prompt requests to the pane.

`builder_inspector.cpp` draws panel, source and blueprint properties. It owns the hooks for inline prompts and sends property edits through the pane.

`builder_text_strip.cpp` draws the blueprint text and its diagnostics. The pane handles edit gestures and clears the scroll request after the strip uses it.

`builder_pane_draw.cpp` owns the layout rule, chat callback and appearance of each frame. The view shares the frame with the pane through `builder_pane_internal.h`.

`builder_pane.cpp` reads the published document and routes command replies to the components. It draws the canvas, columns, text strip and overlays in order.

### Node Editor Module

In `src/app/builder/`, `builder_pane.cpp` supplies input to the node editor. It applies edit plans from `builder_graph.cpp` and live commands from `builder_graph_live.cpp`.

The node editor (`src/app/builder/node_editor_*.cpp`) shows the open blueprint as a graph in Build mode. It reads `OpenBlueprint` from the session and sends every change through `BuilderPort`. It never reads the internals of `src/runtime/blueprint_runtime/`, `ui_imgui.cpp` or `blueprint_page.cpp`. Its only live hook is the read-only `BuilderPort::live_snapshot()`. [Node Editor](../builder/node-editor.md) describes the feature for users.

The editor draws with the vendored `imnodes` library in `third_party/imnodes/`. The project chose it over `imgui-node-editor` because it is small and builds clean against the pinned Dear ImGui, 16-bit `ImDrawIdx` and the thread-local `GImGui`. It also gives exact screen rectangles to offscreen tests. It has no zoom, and pan, the minimap and node focus replace zoom, because a blueprint holds at most 64 sources and 64 panels.

`src/app/builder/builder_pane.cmake` compiles the library into the static target `caliper_imnodes`. That target defines `IMGUI_DEFINE_MATH_OPERATORS` privately and links `imgui` publicly, thus it takes the definitions of the UI stack. Each builder pane owns one `ImNodesContext` and one `ImNodesEditorContext`. A guard on the frame thread binds both contexts for the draw and resets `GImNodes` on exit.

A node key has the form `<kind>:<id>`, and the editor registers screen rectangles as `graph:node:<key>` and `graph:pin:<key>:<port>`. Each wire edit changes one blueprint field through one command:

<!-- by hand: The node editor has no declaration that maps wires to blueprint fields and commands. -->
| Wire | Blueprint Field | Command |
|---|---|---|
| Catalog origin to source | `Source::catalog` | `source.patch` |
| Source to source | `Source::from` | `source.patch` |
| Resource to program input | `ProgramInput::source`, `Program::bind` | `program.patch` |
| Program output to panel | `ProgramOutput::panel`, `Program::panel` | `program.patch` |
| Source to panel or entity | `Panel::bind`, `Entity` | `panel.patch`, `entity.set` |
| Control or pick to state | `Control::bind`, `options.select` | `control.patch`, `panel.patch` |

The patch commands cannot change the root `x` table of the blueprint. Thus a node drag writes the positions into the root extension `x.node_editor` with one `blueprint.set_text` command. A compound wire runs as one plan group, and a failed step undoes the whole group.

### Caliper C++ Tensor Views

`sdk/cpp/include/caliper/torch.hpp` exposes the model hooks and manages their lifetime. It includes `detail/torch_tensor.hpp` for tensor conversion and the view overloads. Callers still include `caliper/torch.hpp`.

### Caliper CLI

`src/cli/cli_commands.cpp` reads the compiled command rows for the verbs and help.
It uses the loopback client in `src/agent/mcp/` to send each command and read its events.

`src/cli/cli.h` parses the arguments and declares the commands. `src/cli/cli.cpp` dispatches the commands and implements instrument operations, reports and the hub. Build, setup and demo commands keep their own source files.

### UI Piece Runtime

The headers in `src/runtime/interface_engine/` separate frame data from the draw interface. `ui_frame.h` defines inputs, writes and results. `ui_backend.h` defines the draw options and the calls that each host implements. `ui_piece_check` checks a piece and compiles its bytecode. `ui_vm` runs the piece. The folder `host_modules/` holds the Luau text of each host module, and `ui_defs.d.luau` and `ui_audio_defs.d.luau` hold the type declarations of the functions that a piece can call. The native and WebAssembly builds embed these files with `src/runtime/interface_engine/luau_text.cmake`.

`ui_colormap` supplies the colormaps and series colors. `ui_backend.cpp` uses these tables for the default theme.

`ui_raw_source` resolves a source slot, reads tensor values and checks image dimensions.

`ui_source_table` resolves columns and reads cells from a source for plots and scenes.

`ui_vm_args` checks numeric arguments and converts packed colors for the script libraries.

`ui_theme_library` gives a piece the theme tokens and color functions of its frame.

`ui_canvas_path` records path commands and recalculates their bounds when the projection changes.

`ui_draw_scope` tracks the open plot, canvas or scene and retains the hits of the last complete frame.

`ui_plot_library` registers the plot functions. They read series data and send plot operations to the backend.

`ui_scene_library` registers scene operations and reads the source options for points and lines.

`ui_layout_scope` tracks the layout depth of each piece and closes its open controls at the end of a frame.

`ui_widgets_library` registers the `ui` table. Its callbacks send widgets to the backend and scan requests to the VM.

`ui_canvas_library` registers the canvas functions. They draw paths, place marks and process gestures on the active surface.

`ui_draw_surface` keeps the input and the last hit for the vector surface of a canvas, plot or scene.

`ui_imgui_plot` sets the plot style and restores the input map after a gesture.

`ui_imgui_scene` keeps the viewport and the fallback camera for a scene. It counts the bytes that the provider copies.

`ui_pick_value` compares pick keys and converts pick records to and from JSON.

`ui_number_format` checks the conversion type and syntax of numeric formats.

`ui_image_raster` checks the options of source and array images. It converts array values to RGBA pixels.

`ui_params_library` gives a piece access to frame parameters and records each read.

`ui_cursor_library` keeps the cursor of one VM and combines its writes across slices of one draw.

`ui_frame_guard` accounts for memory, host calls and source data across all slices of one draw.

`ui_luau_value` converts frame data to Luau values and reads pick keys from the script.

`ui_state_library` keeps the state values, read keys and writes of one draw. A piece can read its own writes before the draw ends.

`ui_sources_library` gives a piece access to series, tensors, tables and resources. Each read uses the data and limits of the active frame.

`ui_picks_library` reads key spaces and masks. It sends changes to the selection and hover state to `ui_pick_writes`.

`ui_cmd_library` checks command arguments and queues the commands of one draw. It keeps the queue across slices.

`ui_vm` owns the Luau state and runs the draw function of one piece. Each new draw resets the frame data. A resumed slice keeps it.

`ui_pick_writes` updates the key spaces of one VM and combines implicit hover writes for each space.

`ui_imgui` coordinates the widgets and draw surfaces of a piece. The backend keeps the last mark until the caller reads it.

`ui_imgui_flow` keeps the layout of rows and columns. The draw and the memory estimate use the same text wrap rule.

`ui_imgui_field_row` keeps each open field row and the input state of the last track. Labels and values share one text layout.

`ui_imgui_sliders` draws number tracks and ranges. Integer and floating-point sliders share the track layout.

`ui_imgui_area` orders child windows and collects link reads and writes for each area.

`ui_imgui_table` keeps the open tables of the piece. Each table restores its own style and scroll region.

`ui_imgui_images` draws image buttons and identifies the texel under the pointer. The canvas uses the same draw functions.

`ui_point_source` decodes coordinates, colors and sizes for point plots. `ui_theme_values` resolves the theme colors and metrics for a piece. `ui_imgui_plot3d` owns the 3-D plot context and tracks pointer presses. `ui_imgui_canvas` keeps the canvas bounds, clip rectangle and image count. `ui_text_regions` assigns text regions to windows and surfaces and tracks scroll depth. `ui_imgui_controls` draws the value controls and shares the item strip between tabs and segments.

## Headless Builder Modules

The file `src/core/CMakeLists.txt` adds modules from `src/core/`, `src/compute/` and `src/agent/`. Each module keeps its headers and tests with the implementation.

In `src/core/session/`, `history.cpp` keeps steps and evaluation records. The header `kept_values.h` holds the values of one source by step, and `kept_steps.cpp` makes the list of the kept steps that the frames share. The file `steps_window.cpp` makes the windows over kept steps. The session and the browser mirror share cursor controls and serialization in `cursor.cpp`.

The files in `src/core/session/` implement `Session` and its command handlers. `session.cpp` handles lifecycle and journal replay, `session_catalog.cpp` handles catalog and loader commands, and `session_blueprint.cpp` handles open-blueprint and `panel.data` commands. `session_preview.cpp` handles review and stacked previews, while `session_permissions.cpp` handles approvals and policy files. Dedicated handler files cover interventions (`intervene_commands.cpp`), run controls (`run_commands.cpp`), hosted runs (`runner_commands.cpp`), and browser blueprint reads (`panel_data_viewer.cpp`). Additional handler files cover pieces (`piece_commands.cpp`), GPU programs (`program_commands.cpp`), resources (`resource_commands.cpp`), annotations, cameras, cursors, entities, selection, and state.

The command table in `registry/commands.toml` defines the typed commands. `tools/registry/registry.py` generates the C++ rows in `src/core/commands/command_rows.gen.h` and the JSON table in `src/core/commands/command_table.json`. It also generates the Caliper Py bindings, the Caliper JS types and [Caliper MCP Commands](../reference/mcp-commands.md).

The library in `src/compute/programs/library/` holds shared WGSL modules in `lib/` and built-in pieces in `pieces/`. The modules are `camera`, `colormap`, `easing` and `pick`. Each piece version has a `piece.toml` manifest. The native and WebAssembly builds use `src/compute/programs/programs_text.cmake` for the library.

The Targets column lists the libraries and executables that each module declares directly in its `CMakeLists.txt`. Test helpers can add other targets.

<!-- by hand: Loops in src/core/CMakeLists.txt and src/agent/CMakeLists.txt select the modules. -->
| Module | Example Header | Targets | Role |
|---|---|---|---|
| `src/compute/programs/` | `program.h` | `caliper_programs, caliper_builder_programs_tests` | WGSL sandbox, reflection, library modules and pieces |
| `src/core/blueprint/` | `blueprint.h` | `caliper_builder_blueprint` | Blueprint format 4, TOML and JSON codecs, schemas, validators |
| `src/core/text/` | `bound_text.h` | `caliper_builder_text` | Bound text templates (`bound_text.cpp`) |
| `src/core/operators/` | `operators.h` | `caliper_builder_operators` | Built-in WGSL compute operators (`path.wgsl`, `surface.wgsl`) |
| `src/core/catalog/` | `catalog.h` | `caliper_builder_catalog` | Source catalog entries, memory providers, tensor samples |
| `src/core/commands/` | `command_table.h` | `caliper_builder_commands` | Registry, schema checks, command table, history, queue |
| `src/core/loaders/` | `loader.h` | `caliper_builder_loaders` | DuckDB tabular, native tensor/media, Python subprocess loaders |
| `src/core/session/` | `session.h` | `caliper_builder_session, caliper_builder_session_host, caliper-builder-host` | Workspace `Session`, resolver, event ring, command handlers |
| `src/agent/acp/` | `acp_client.h` | `caliper_builder_acp, caliper-acp-harness, caliper_acp_stub_agent` | ACP v1 `AcpClient`, JSON-RPC, subprocess wrapper |
| `src/agent/mcp/` | `server.h` | `caliper_builder_mcp, caliper-mcp` | Caliper MCP stdio bridge to `/v0/commands` |
| `src/agent/sidecar/` | `key_store.h` | `caliper_builder_agent, caliper-agent-conformance` | OS key store, conformance runner, Caliper AI (`sdk/python/caliper/agent/`) |

The component tables list the files of each module. Each path starts at the repository root.

**`src/core/catalog/`**

<!-- BEGIN generated module_map src/core/catalog -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `catalog` | Catalog merges the sources that each provider offers. | `src/core/catalog/catalog.h`, `src/core/catalog/catalog.cpp`, `src/core/catalog/tests/test_catalog.cpp` | A CatalogProvider lists, describes and samples the sources of one origin (loader outputs, streams, feed channels, metrics, or an in-memory set for tests). Catalog holds up to 32 providers, each with a unique name and a priority, and asks them on every call; it keeps no cache. It checks every entry a provider gives with the strict rules of catalog\_entry.h and drops a faulty one with a warning; it gives a duplicate id to the provider with the higher priority, then to the one added first, and reports the duplicate; a provider that fails or throws adds a warning and the others still answer. Catalog::sample checks the request's bounds before it asks a provider and cuts what comes back to the limits. Catalog is thread-safe. A provider must be safe to call from any thread. No function here throws. |
| `catalog_entry` | CatalogEntry: one source of the catalog, which a blueprint can bind by its id &lt;kind&gt;:&lt;name&gt; (design/catalog.md). | `src/core/catalog/catalog_entry.h`, `src/core/catalog/catalog_entry.cpp`, `src/core/catalog/tests/test_catalog_entry.cpp` | An entry is a plain value. Its JSON form always holds all fourteen keys of the contracts, with null where a value does not apply or is not known. catalog\_entry\_from\_json() is strict: a missing key, an unknown key, a value of the wrong type or a value out of bounds gives the error "catalog.invalid\_entry", with `where` naming the key ("columns\[3\].type"). validate\_catalog\_entry() runs the same checks on a struct, so the entries a provider builds in C++ are held to the same rules. parse\_catalog\_id() splits an id at its first colon and checks both parts ("catalog.invalid\_id"). Strings must be valid UTF-8, so that a JSON dump of an entry never throws. No function here throws. |
| `memory_provider` | InMemoryCatalogProvider: a catalog provider that holds its entries, and optionally their data, in memory. | `src/core/catalog/memory_provider.h`, `src/core/catalog/memory_provider.cpp` | It serves tests and examples, and shows how a provider meets the contract of catalog.h. put() adds or replaces an entry with no data, so a sample of it answers catalog.no\_data. put\_table() adds a tabular entry with its rows (a list of rows, each a list of one cell per column); a table gives its first rows, a feed or a metric its last ones. put\_tensor() adds a tensor-shaped entry with its little-endian bytes, which must be exactly the shape's size. Each put checks the entry with the strict rules and refuses a faulty one. The revision grows when an entry is added or removed or its schema changes. fail\_with() makes every later call fail with an error, for tests of a failing provider. Thread-safe; no function throws. |
| `tensor_sample` | sample\_tensor(): the statistics and the slice of a tensor for catalog.sample, computed from its dtype, its shape and its bytes (little-endian, row-major, contiguous), by the rules of design/catalog.md: exact statistics up to 2^26 elements and a stride beyond; a slice of at most 64 elements per axis and 4096 in all; non-finite values as "nan", "inf" and "-inf"; f16 decoded exactly. | `src/core/catalog/tensor_sample.h`, `src/core/catalog/tensor_sample.cpp`, `src/core/catalog/tests/test_tensor_sample.cpp` | The buffer's size must be exactly the element count times the dtype's size; otherwise the answer is catalog.bad\_tensor and nothing is read, so a provider can hand it bytes mapped from a file. A bad start or count is catalog.bad\_request. No function here throws. |
| `text_util` | Text helpers of the catalog library, internal to it: UTF-8 checks and a cut at a character boundary. | `src/core/catalog/text_util.h`, `src/core/catalog/text_util.cpp` | Not a public header. |
<!-- END generated module_map src/core/catalog -->

**`src/core/operators/`**

<!-- BEGIN generated module_map src/core/operators -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `operators` | caliper\_builder::operators: the built-in operators `surface` and `path` (design/instrument-interface.md, section Operators). | `src/core/operators/operators.h`, `src/core/operators/operators.cpp`, `src/core/operators/tests/test_operators.cpp` | An operator is a step of a source that turns a tensor into geometry. Each one has one WGSL source, which runs in the script as a built-in program on the producer runtime, and one CPU reference, which runs in the app and which the tests compare with the device result. The app turns a placed operator into a program declaration with operator\_program() and sends it in the message PROGRAM. The functions are defined in src/core/operators/operators.cpp, and the WGSL sources are src/core/operators/wgsl/\*.wgsl, compiled in. Nothing here throws. |
| `path` | The operator path (design/instrument-interface.md, Path Operator): keeps every stride-th row of a row-major (rows, cols) tensor, at most `points` rows, and copies the first out\_cols columns of each kept row, so that the app's reference over the result with the step's columns gives the path's positions. | `src/core/operators/wgsl/path.wgsl` | One invocation copies one kept row, as the CPU reference does (compute/programs/operator\_kernels.h). |
| `surface` | The operator surface (design/instrument-interface.md, Surface Operator): pools a row-major (rows, cols) tensor into a height field of out\_rows by out\_cols cells, blocks of factor by factor cells, skipping NaN values; a block of NaN values gives NaN. | `src/core/operators/wgsl/surface.wgsl` | One invocation computes one cell, visiting rows then columns as the CPU reference does (compute/programs/operator\_kernels.h). |
<!-- END generated module_map src/core/operators -->

## Caliper Py, Interpretability, and Tools

The base modules of Caliper Py supply the contracts that the optional `caliper.interp` package uses.
`_interpret_protocol.py` defines `Refused` for both services.
`_inference_checkpoint.py` checks the metadata that managed runs and hosted inference exchange.
It uses the interpretation limits, the parameter name limit and the intervention vector limit because a checkpoint restores these values.
`_machine_budget.py` defines `CleanStop` for resource limits and signals. The controls propagate this exception even without an interpretation service.
`_autorelease_mac.py` controls the lifetime of temporary objects for interventions and attribution on MPS.
`_device.py` finds the device kind of a tensor and the capabilities of its device. The native modules supply the capabilities through `sdk/python/src/binding_device.h`. It also finds the run-time compiler of GPU programs that PyTorch installs.

Caliper Py lives in `sdk/python/caliper/`. On Linux and macOS, `sdk/python/CMakeLists.txt` builds `_live.cpp` for shared memory and `_netio.cpp` for network streams. The CUDA and Metal modules share `_producer_binding.inc` for GPU programs. On macOS, `_native.mm` supplies embedded views. The views and the producer share the versioned tensor layout in `dlpack_import.h`. The view consumes the capsule, and the producer retains it. The Metal adapter retains buffers for both modules. For a separate build of `_netio.cpp`, use `tools/package/build_netio.py`.

In `sdk/python/src/`, `shared_buffer` exports the slot memory. `snapshot_slots` tracks which slots the core can still read. `snapshot_apply` resolves the range of each panel and submits the data. `render_owner_mac.mm` runs frame tasks and updates the optional `heartbeat_panel`. `embedded_window_mac.mm` handles attachment and events. It uses `glfw_input` for keys and `window_probes_mac.mm` for response times and visibility. `log_ring` retains the latest messages from the core.

`_dataview_request.py` resolves a request against an offer and calculates the payload layout. `_dataview.py` applies the result to tensors and maintains the registry of views.

Python modules in `sdk/python/caliper/` split protocol and runtime logic into focused files beside `__init__.py`, `live.py`, and `loader_host.py`. The wire codec splits across `_wire.py`, `_wire_frame.py`, `_wire_messages.py`, `_wire_controls.py`, `_wire_dataview.py`, `_wire_programs.py`, `_wire_recordings.py`, and `_wire_scenes.py`. Controls and interventions split across `_controls.py`, `_controls_types.py`, `_controls_interventions.py`, `_controls_selection.py`, `_intervention_protocol.py`, `_interpret_protocol.py`, and `_ablate.py`. GPU program management splits across `_programs.py`, `_programs_types.py`, `_programs_cadence.py`, `_step_pattern.py`, `_programs_outputs.py`, `_programs_pieces.py`, and `_programs_step.py`. Model hooks and managed runs live in `_watch.py`, `_watch_run.py`, `_managed.py`, and `_adapter.py`. Network and local routes split across `_net.py`, `_net_native.py`, `_net_ring.py`, `_net_controls.py`, `_net_dataview.py`, `_net_programs.py`, `_net_scene.py`, `_ring.py`, `_dataview.py`, `_scene.py`, `_scene_pieces.py`, `_inproc.py`, `_widget.py`, `_assets.py`, `_colors_gen.py`, and `_convert.py`.

`_scene.py` exposes the scene calls and publishes records. `_scene_records.py` defines the records, and `_scene_state.py` holds the scene mapping and the retained state of each scene. `_scene_checks.py` checks call arguments, and `_scene_compose.py` composes transforms. `_scene_limits.py` calculates batch sizes and checks resource limits before `_scene_snapshot.py` builds a batch and queues copies to host memory. `_scene_routes.py` selects network routes and keeps the route cache and warning flag.

The mechanistic interpretability package in `sdk/python/caliper/interp/` has a public interface in `__init__.py`. `_features.py` provides dictionary access and the hooks for feature edits. `_backend.py` wraps TransformerLens, `circuit-tracer`, and `sae-lens`, while `_graph.py` builds attribution graphs and publishes device tensors. `_index_build.py` defines the disk format and builds the index. `_index.py` serves disk and live feature example indexes, `_sweep.py` runs batched `hook_resid_pre` patch recovery, and `_validate.py` verifies direct effects through ablations. `_output.py` computes baseline versus steered probabilities and greedy continuations, while `_prompt.py` enforces bounded tokenization. `_publish.py` manages named device tensors and watch leases, while `_labels.py` and `_feature_labels.py` pack UTF-8 piece labels.

`_memory.py` checks memory use. For hosted models other than `tiny-lm`, `_hosted_resources.py` checks the budget before it calls `load_backend()`. [Memory Checks](model-family-addition.md#memory-checks) describes the checks at each load stage.

Hosted interpretability RPC and interactive inference runs live in the final eight modules of `sdk/python/caliper/interp/`. `_service.py` owns the step-boundary `InterpretationService` queue. `_entry.py` serves as the native managed-run entry point into `_hosted.py` (`HostedInference`). Three helper modules handle resources (`_hosted_resources.py`), RPC dispatch (`_hosted_service.py`), and selection or slider clamps (`_hosted_controls.py`). Two final helpers handle circuit presets (`_hosted_presets.py`) and progress status parameters (`_hosted_progress.py`).

Scripts, benchmarks, and the Rust shader driver live in purpose folders under `tools/`, with no loose files at the root of `tools/`. The subfolders group scripts by area: `tools/boundaries/`, `tools/ci/`, `tools/colors/`, `tools/docs/`, `tools/navigation/`, `tools/package/`, `tools/registry/`, `tools/sanitizers/`, `tools/site/`, `tools/bench/`, `tools/latent_path/`, and `tools/sanitizer-suppressions/`. `tools/interp/` holds three scripts: `build_index.py` for offline feature example indexes, `stop_records.py` for dictionary stop records, and `text_stream.py` for deterministic FineWeb-Edu partitions. `tools/shaders/` holds `generate.py`, `validate_spirv.py` and the Rust crate `naga-driver/`. The generator tests are in `tests/commands/tools/test_generate.py`.

`tools/shaders/naga-driver/` builds `caliper-naga-driver` to translate built-in shaders in `src/gpu/shaders/` into committed C++ headers.

<!-- by hand: The table selects key files for each area. -->
| Area | Key Files | Role |
|---|---|---|
| Native extensions | `sdk/python/src/_native.mm`, `_live.cpp`, `_netio.cpp`, `_producer.cpp`, `_producer.mm` | Embedded views, shared memory, network streams, CUDA and Metal producers |
| Caliper Py | `sdk/python/caliper/_wire*.py`, `_controls*.py`, `_programs*.py`, `_watch*.py`, `_net*.py` | the Caliper Net wire protocol (version 3.2) codec, controls, GPU programs, hooks, streaming |
| Interpretability | `sdk/python/caliper/interp/_backend.py`, `_features.py`, `_graph.py`, `_index_build.py`, `_index.py`, `_sweep.py`, `_validate.py`, `_output.py`, `_service.py`, `_hosted*.py`, `_memory.py` | TransformerLens backend, traces, indexes, patching, hosted runs |
| [Code Navigation](setup-and-build.md#code-navigation) | `tools/navigation/code_lookup.py`, `tools/navigation/module_map.py`, `tools/navigation/move_files.py` | Symbol locations, diagnostics, renames, module targets, tests, documentation pages and file moves |
| Interp scripts | `tools/interp/build_index.py`, `stop_records.py`, `text_stream.py` | Offline index builder, stop records, token streams |
| Shader driver | `tools/shaders/naga-driver/` | Translation of built-in shaders at build time |

## Caliper JS and WebAssembly Targets

Caliper JS in `sdk/js/` supplies the custom elements, notebook modules and replay client.
The elements share the run bar, views and WebAssembly interface.
Caliper Web in `web/src/` uses these modules for the viewer and instrument pages.
The socket and the audio player both read the audio option through `sdk/js/client/audio.ts`.

`sdk/js/build.mjs` builds the element, notebook and replay bundles.
`web/build.mjs` copies those bundles and builds the viewer and instrument pages.
`tools/package/build_web.py` copies the [browser assets](../web/webgpu-and-renderers.md) into `sdk/python/caliper/_web/` for the Python server and the native executable.
The native executable embeds `blueprint.html` for the instrument page at `/v0/blueprint`.

<!-- by hand: The table selects example files for Caliper JS and Caliper Web. -->
| Folder | Key Files | Role |
|---|---|---|
| `sdk/js/client/` | `socket.ts`, `stream.ts`, `replay.ts`, `audio.ts` | WebSocket connections, subscriptions, replay and audio option |
| `sdk/js/controls/` | `run.ts` | Run bar and control requests |
| `web/src/audio/` | `player.ts` | Browser audio playback |
| `web/src/mock/` | `mock.ts`, `static.ts`, `tensor.ts` | Deterministic mock streams for tests |
| `web/src/page/` | `index.html`, `main.ts`, `viewer.ts`, `caliper-view.d.ts` | Standalone browser page shell |
| `sdk/js/protocol/` | `codec.ts`, `frame.ts`, `messages.ts`, `controls.ts`, `scenes.ts`, `programs.ts`, `timelines.ts`, `param-text.ts` | TypeScript wire protocol (version 3.2) codec and UTF-8 text parameters |
| `sdk/js/colors/` | `palette.gen.ts`, `colormaps.gen.ts`, `colormap.ts` | Shared color tables and colormap lookup |
| `web/src/blueprint/` | `index.html`, `main.ts`, `page.ts`, `client.ts` | Browser client over `/v0/blueprint` |
| `sdk/js/views/` | `base.ts`, `box3d.ts`, `camera.ts`, `heatmap.ts`, `heatmap-2d.ts`, `histogram.ts`, `info.ts`, `interact.ts`, `picker.ts`, `plot.ts`, `points.ts`, `series.ts`, `theme.ts` | Canvas 2D fallback views, 3D camera, pickers |

The WebAssembly project in `web/wasm/CMakeLists.txt` uses the Emscripten version in `web/wasm/emscripten-version.txt`. The `caliper-views` executable links the live views in `caliper_view_layer` and the instrument page in `caliper_page_runtime`. The page uses the same blueprint runtime as the app. The `caliper_blueprint_reader` target reads piece manifests. The `caliper_wire` target uses the codecs from `src/protocol/net/`.

The command `python3 tools/package/build_wasm.py` installs `caliper-views-loader.js`, `caliper-views.js` and `caliper-views.wasm` in `sdk/python/caliper/_web/`. The command `python3 tools/package/fetch_wasm.py` downloads the files from CI. [Setup and Build](setup-and-build.md) gives the build steps.

## Test Locations

[Testing](testing.md#test-structure) gives the placement rule. Module tests sit beside their sources. For example, `src/compute/live/tests/` checks the POSIX client and `src/runtime/live/tests/` checks view code. Caliper CLI has one module with tests in `src/cli/tests/`. The native packages use `sdk/cpp/tests/` and `sdk/instrument/tests/`. The example instrument has its own project in `examples/hello_world/` with tests in `examples/hello_world/tests/`.

Caliper Py uses `sdk/python/tests/`. Caliper JS uses `sdk/js/tests/` and Caliper Web uses `web/test/` for Playwright and Node. The WebAssembly project has its own browser checks in `web/wasm/test/`. The top-level `tests/CMakeLists.txt` registers tests across modules and some module tests. A test folder and a test target can still cover different sets of files.

<!-- by hand: The table gives examples of test placement. -->
| Folder | Examples |
|---|---|
| `tests/commands/` | Command scripts, interpretability checks and tool tests |
| `tests/interface/` | Hidden app, image comparisons and headless browser tests |
| `tests/acceptance/` | Real-model drivers and browser checks |
| `tests/install/` | Package probes and C header checks |
| `tests/support/` | Shared runners, wire fixtures, reference images and the browser harness |

[Migration State](system-architecture.md#migration-state) lists the remaining placement problems.
