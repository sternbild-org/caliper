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

In `src/runtime/live/`, `live_net_control_decode` reads run state, parameters and actions before the network thread publishes them to the frame thread.

`live_net_selection_map` uses the axes of the displayed snapshot to add item IDs to a selection.

`live_net_selection_state` keeps the latest selection for each item space and the axes that use it.

`live_net_resource_inbox` assembles resource versions and keeps the first arrival order when a new version replaces an old one.

`live_net_scene_inbox` assembles split scene updates for each view and passes complete batches to the frame thread.

`live_net_snapshot_slots` stores the snapshots of one view. Its slot claims protect the current and previous frames during a new publication.

`live_net_series_inbox` queues series deltas for the frame thread and applies them to the value and step rings.

`live_net_publication` publishes view identities, offers, replies and sequence numbers. The frame keeps its list until the next update.

The hub in `src/protocol/net/` separates lifecycle, flow control, producer sessions, scene bundles and viewer subscriptions. The wire codec in the same folder handles frames, controls, programs, scenes and timelines. On macOS and Linux, `src/compute/live/live_client.cpp` and `src/compute/live/live_run.cpp` read local sessions. The views in `src/runtime/live/` consume local or network data. The app and Caliper Viewer share the view code.

In `src/runtime/live/`, `live_panel_store.cpp` keeps the panel records and host settings. Separate components own the range, texture, points, numeric samples, audio and linked items. The grid in `live_views.cpp` assigns cells to panels with windows. The target `caliper_live_panels_tests` checks the panel components.

The points panel in `live_points_panel.cpp` keeps the hover cache and prepares the selected points for the renderer. The panel renderer and the blueprint runtime share draw declarations in `live_views_draw.h`.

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
| Caliper C++ | `sdk/cpp/` | `sdk/cpp/include/caliper/caliper.hpp`, `embed.hpp`, `rgba_image.hpp` and `torch.hpp` | `Caliper::Caliper`, `Caliper::Embed` |
| C interface for views | `sdk/c/` | `embed.h`, `live.h`, `live_views.h` and `live_net.h` under `sdk/c/include/caliper/` | `libcaliper`, `caliper_embed` |
| Caliper Py | `sdk/python/` | `sdk/python/caliper/` and the native sources in `sdk/python/src/` | `_native`, `_live`, `_netio`, `_producer` |
| Caliper JS | `sdk/js/` | `sdk/js/index.ts` and the custom elements | Browser bundles |

The component `src/runtime/blueprint_runtime/blueprint_scene_shot.h` draws entity scenes for panel requests and blueprint checks.
It keeps no state between calls. Each caller owns its canvas and result.

**`src/runtime/audio/`**

<!-- BEGIN generated module_map src/runtime/audio -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `audio_engine` | AudioEngine controls native playback of mono and stereo clips and reports the playhead position. | `src/runtime/audio/audio_engine.h`, `src/runtime/audio/audio_engine.cpp`, `src/runtime/audio/platform/audio_engine_web.cpp`, `src/runtime/audio/tests/test_audio_engine.cpp` |  |
<!-- END generated module_map src/runtime/audio -->

**`src/runtime/catalog_providers/`**

<!-- BEGIN generated module_map src/runtime/catalog_providers -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `bench_live_entropy` | caliper\_catalog\_providers\_bench: what a live panel costs per snapshot and per frame, for the acceptance case "plot attention entropy per layer while it trains". | `src/runtime/catalog_providers/bench/bench_live_entropy.cpp` | A \[layers, heads, tokens, tokens\] attention tensor (softmax rows) arrives as a live view through LiveCatalog::apply(), and a Session with the providers registered resolves a heatmap of its entropy over the last axis and mean over the query tokens, on the CPU reference transforms. Printed, per size: the snapshot's copy on the frame thread, a resolve after a new snapshot (read, transforms, cache store), a resolve with nothing new (the cached result), the generation probe, and the two transforms alone. Not a test: run it by hand on a quiet machine, with the load average beside it. |
| `catalog_providers` | catalog\_providers.h: the one call that gives a builder session the sources the app serves (design/builder-session.md, the wiring): the catalog providers of live views, feed channels and metrics, and the data sources that let Session::resolve() read them. | `src/runtime/catalog_providers/catalog_providers.h`, `src/runtime/catalog_providers/catalog_providers.cpp`, `src/runtime/catalog_providers/tests/test_catalog_providers.cpp` | Host-internal; built only with CALIPER\_WITH\_BUILDER. The app, after it opens its session: providers\_ = caliper\_host::register\_catalog\_providers(\*session, &amp;caliper\_host::host\_metrics\_store(), &amp;caliper\_host::host\_feed\_store()); once per frame, after the live poll and whatever page is shown (so that a detach is seen): providers\_.live-&gt;update(live\_); // live\_ is the app's caliper\_live::Attachment and before services\_shutdown() closes the stores: caliper\_host::unregister\_catalog\_providers(\*session); providers\_ = {}; // joins the metrics summary's thread The live catalog keeps the steps of the session's history (Session::history(), design/instrument-interface.md, Step History): unless `live_options` names its own, it appends to the session's history, pushes the cursor's `clamped` event to the session's ring, and takes the run's step from the session's run control for a snapshot without a step stamp. The providers are named `live`, `feed` and `metrics`, at priority 0 (their ids never meet the loader outputs', whose kinds are table and tensor). A null store leaves its kind out. |
| `catalog_util` | catalog\_util.h: small helpers shared by the host's catalog providers (live\_catalog.h, feed\_catalog.h, metrics\_catalog.h). | `src/runtime/catalog_providers/catalog_util.h`, `src/runtime/catalog_providers/catalog_util.cpp` | Host-internal. |
| `feed_catalog` | feed\_catalog.h: the channels of caliper.feed.v1 as sources of the builder's catalog (design/catalog.md, the kind `feed`), and their data for the session's resolve (caliper\_builder::CatalogDataSource). | `src/runtime/catalog_providers/feed_catalog.h`, `src/runtime/catalog_providers/feed_catalog.cpp` | Host-internal; built only with CALIPER\_WITH\_BUILDER. One source per channel of the FeedStore: the id is feed:&lt;channel id&gt; (sys.cpu.util), the title the channel's display name, the columns `seq BIGINT`, `t_ns BIGINT` and `value FLOAT`, `rows` the samples the ring holds now, `rate_hz` the channel's nominal rate (null when it is 0, an irregular channel), and the origin {service "feed", channel, units}. `updated_at` is the newest sample's time: its t\_ns on the host's steady clock, turned into wall-clock time by the offset between the two clocks now. A channel id that breaks the catalog's name rules is not listed. COSTS. Every call reads the store through its own surface: the registry mutex to find a channel (held for a scan of the channel list) and the channel's own mutex for its ring, which a push holds for one store of 24 bytes. Nothing waits on a provider thread, so every call may run on the frame thread. list() and describe() read each channel's ring state and its newest sample (O(channels)); sample() copies at most 1000 samples, read() at most the request's max\_rows (the ring holds 4096 by default). generation() is the channel's newest seq, so it changes with every sample. revision() grows with the channel count; channels are never removed in v0, so a channel id that is not registered is simply not found. Thread-safe; no function throws. |
| `live_catalog` | live\_catalog.h: the views of the attached live session or stream as sources of the builder's catalog (design/catalog.md, the kind `live`), and their newest snapshots for the session's resolve (caliper\_builder:: CatalogDataSource). | `src/runtime/catalog_providers/live_catalog.h`, `src/runtime/catalog_providers/live_catalog.cpp` | Host-internal; built only with CALIPER\_WITH\_BUILDER. One source per view: the id is live:&lt;view name&gt;, the title the name, the origin {session, view, view\_type}, `wire` true, and once a snapshot has been applied the dtype and shape of the newest one, its size in `bytes`, `rate_hz` (new snapshots per second over the last 5 s, from two on) and `updated_at` (when the newest one arrived here). The payload, by kind: heatmap f32 \[H, W\]; a tiled heatmap (wire protocol v3, "Payload axes") is cut back into its cells, f32 \[cells, rows, cols\], so axis 0 is the tile dim (a layer, say) and the mosaic's NaN fill is dropped image u8 \[H, W, 4\] points f32 \[N, 3\] (positions; the aux values are not given) series f32 \[M\], the values the view holds, oldest first histogram f32 \[B\], the bin counts A view that is announced but has drawn nothing yet has a null dtype and shape and answers catalog.no\_data and resolve.waiting. THE HAND-OVER. update() runs on the frame thread once per frame, after the live poll (Attachment::poll()). The live core has then applied the newest completed snapshot of each view, and that snapshot's slot stays claimed until the next poll takes a newer one (live\_source.h, the claim rules), so update() reads it in place without a lock and without ever making the producer wait. It copies a view's payload into a new owned TensorData when a newer snapshot was applied and the view is wanted (a reader asked for it within `wanted_ns`), or when the last copy is older than `idle_copy_ns`, or when there is none; a payload past `max_view_bytes` is not copied. Readers on any thread get the newest copy under a short mutex and share it, never changed afterwards; a copy is at most one frame older than the view while the view is wanted. The copy costs one memcpy of the payload on the frame thread (16 MiB for a 2048 x 2048 heatmap) once per new snapshot of a wanted view. generation() is the copy's number (0 before the first copy): it grows by one with every copy, across all views. revision() grows when a view appears or goes, when its kind, dtype or shape changes (for a series, which grows with its data, only its rank), and on attach and detach, not when snapshots arrive. After a detach (update with no attachment) every view is gone: describe() finds nothing and read() answers resolve.unavailable. A session that ended keeps its views and their last copies, as the live page keeps its last frames. Network snapshots enter StepHistory on receipt through retain\_snapshot(). Series append on the frame thread because that callback does not receive them. The frame thread does not append snapshot steps twice. Restored runs keep their catalog data after the live attachment ends. Thread-safe (update() from one thread at a time). |
| `metrics_catalog` | metrics\_catalog.h: the metrics of caliper.metrics.v1 as sources of the builder's catalog (design/catalog.md, the kind `metric`), and their data for the session's resolve (caliper\_builder::CatalogDataSource). | `src/runtime/catalog_providers/metrics_catalog.h`, `src/runtime/catalog_providers/metrics_catalog.cpp` | Host-internal; built only with CALIPER\_WITH\_BUILDER. One source per run and scalar tag of the MetricsStore: the id is metric:&lt;run id&gt;/&lt;tag&gt;, the title &lt;run name&gt; &lt;tag&gt;, the columns `step BIGINT` and `value DOUBLE`, `rows` the number of points, and the origin {service "metrics", experiment, run, run\_name, tag}. A run or tag whose id would break the catalog's name rules (a control character, more than 256 bytes) is not listed. `rate_hz`, `bytes` and `updated_at` are null: points arrive per training step and the store records no time. THE SUMMARY. A thread of this object keeps a summary of the store's series (one GROUP BY and the run list), refreshed when the store's revision() changed and at most every `refresh_ms`, so list(), describe(), revision() and generation() never touch the store: they read the summary under a short mutex and may run on the frame thread. The same refresh publishes the run\_snapshot() for the Runs panel. A series' generation is the store revision at the refresh that first saw its current point count and last step, so it changes when that series gains points, not when another does, up to `refresh_ms` after the write. revision() grows when a series appears or goes (a deleted run, clear\_all), not when points arrive. THE READS. sample() and read() query the store: the newest `limit + 1` points by step, one prepared statement under the store's lock, so a call waits for the write or query that holds it and for the calls that came before it (a scalar insert is microseconds; the summary's GROUP BY is the longest, a few milliseconds for a million points). sample() reads at most 1001 points; read() at most the request's max\_rows (100,000 by default), which costs milliseconds and should not run on the frame thread every frame: the blueprint runtime reads again only when generation() changed. A series whose run was deleted is not found by describe() and answers resolve.unavailable from read(). Thread-safe; no function throws. |
| `test_live_catalog_audio` | test\_live\_catalog\_audio.cpp: Condition 1 bounded StepHistory retention tests for CALIPER\_LIVE\_KIND\_AUDIO through LiveCatalog, plus panel\_data encode\_ui compact audio\_sources metadata checks. | `src/runtime/catalog_providers/tests/test_live_catalog_audio.cpp` |  |
| `test_live_catalog_restart` | These tests check series history after late samples, stamp corrections and view restarts. | `src/runtime/catalog_providers/tests/test_live_catalog_restart.cpp` | A stamp identifies a sample of the selected run, independent of arrival order. |
| `test_live_catalog_stamps` | These tests check how the live catalog reports samples without step stamps. | `src/runtime/catalog_providers/tests/test_live_catalog_stamps.cpp` | The frame thread publishes borrowed series data. Check the catalog note and the steps that each source keeps. |
| `test_live_catalog_steps` | The tests of the live catalog's steps (design/instrument-interface.md, Step History): the step of each view's newest snapshot, from its stamp or the run's step at arrival, and the history that each kept snapshot feeds. | `src/runtime/catalog_providers/tests/test_live_catalog_steps.cpp` |  |
<!-- END generated module_map src/runtime/catalog_providers -->

**`src/runtime/loading/`**

<!-- BEGIN generated module_map src/runtime/loading -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `load_frame` | Frame-thread state for one instrument load. | `src/runtime/loading/load_frame.h` | The renderer submits the frame after the page collects the status of all its visible panels. |
| `load_progress` | LoadProgress combines the progress of individual stages into a report for one load. | `src/runtime/loading/load_progress.h` |  |
| `load_ui_textures` | The draw function measures the time for Dear ImGui texture uploads. | `src/runtime/loading/load_ui_textures.h` | Dear ImGui lets the renderer service its texture list before a draw. |
| `loading_run` | LoadingRun supplies the same run status to all loading cards on a page. | `src/runtime/loading/loading_run.h` |  |
| `step_rate` | The rate at which a run makes steps, from the newest arrivals of its step. | `src/runtime/loading/step_rate.h` | The app computes it one time for each frame, with the step (LoadingRun), and gives it to each window. A window that counted its own arrivals would show another rate. |
| `test_loading` | The state of a load, without a page: the progress of its stages, what the views report of a wait, and what a loading card says of the run that supplies the sources. | `src/runtime/loading/tests/test_loading.cpp` |  |
| `view_loading` | ViewLoading combines reports from views to identify the current load stage. | `src/runtime/loading/view_loading.h` |  |
| `workspace_loading` | ProjectLoading tracks the progress of an instrument load and the status of its run. | `src/runtime/loading/workspace_loading.h`, `src/runtime/loading/workspace_loading.cpp` |  |
| `workspace_loading_surfaces` | The parts of ProjectLoading (workspace\_loading.h) that the app's blueprint page and Caliper Web's instrument page both compile: the run's status, the stage that the page cover reports, and how the strip and the cover draw. | `src/runtime/loading/workspace_loading_surfaces.cpp` | They read the run through LoadingRun, which each page sets over its own RunControl (the app's run control, or the browser's mirror of it). |
<!-- END generated module_map src/runtime/loading -->

**`src/runtime/scene/`**

<!-- BEGIN generated module_map src/runtime/scene -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `camera` | camera.h: the cameras of the scene core (design/renderer-core.md, "Entity tree, cameras and bounds"; design/scenes.md, "The up-axis switch" and "The starting camera"). | `src/runtime/scene/camera.h`, `src/runtime/scene/camera.cpp` | Three camera models cover the views. The orbit turns around a target at a distance with an azimuth and an elevation about one of the six up axes; the eye is at target + distance \* (cos(el) \* (cos(az) \* a + sin(az) \* b) + sin(el) \* u), u the up axis, a the first of +x, +y and +z perpendicular to u, and b = a x u, which with +y up puts azimuth 0 on the +x side and 90 degrees on the +z side, the points view's convention. Its field of view is 45 degrees and its near and far planes follow the bounds as the points view computes them. Its default angles and the fit's margin are the points view's (camera\_defaults.h). Pan and zoom is orthographic with y up or down. Looking through a pinhole projects with the intrinsics, letterboxed to the view. Clip space has x right, y up and depth in \[0, 1\] with near at 0; matrices are column-major. |
| `camera_defaults` | camera\_defaults.h: the default camera of the 3-D views, defined once for the live points view (live/live\_views\_state.h: kCamAz, kCamEl, kCamFit) and the scene core's orbit (camera.h), so that a scene opens exactly as caliper.points opens a cloud (design/scenes.md, "The starting camera"). | `src/runtime/scene/camera_defaults.h` | The TypeScript points view writes the same values out (sdk/js/views/camera.ts, CAMERA). It includes nothing, so that any view can take it. |
| `label_layout` | The placement of labels (design/instrument-interface.md, Label Placement): a pure function over rectangles, without ImGui, so that tests check it without a window and the browser can build it. | `src/runtime/scene/label_layout.h`, `src/runtime/scene/label_layout.cpp` | Labels are placed in order of priority. For each, eight positions around the anchor are tried, then the same eight at three times the distance with a leader line; the first that overlaps no placed label and no marker and stays inside the panel wins. A label with no free position shows only its anchor. The same input always gives the same placement, and a panel places at most kMaxLabels labels. Defined in label\_layout.cpp. |
| `labels` | The scene projects labels for visible points and boxes into screen coordinates. | `src/runtime/scene/labels.h`, `src/runtime/scene/labels.cpp` |  |
| `path` | path.h: the entity path grammar of a scene (design/scenes.md, "Entities and entity paths"). | `src/runtime/scene/path.h`, `src/runtime/scene/path.cpp` | An entity path is 1 to 16 segments, each matching \[A-Za-z0-9\_.-\]{1,63}, joined by '/', at most 255 bytes in all; the segments "." and ".." are refused. The empty path is the root, the scene's own space. |
| `pick` | pick.h: picking in a scene (design/renderer-core.md, "Picking"; design/programmable-graphics.md, Picking). | `src/runtime/scene/pick.h`, `src/runtime/scene/pick.cpp` | Every shape of a scene is drawn by a library piece, whose pick pass writes (its pick id, the item) into the ID target of the view's frame. A pick reads the window around the pointer from the newest frame's ID and depth targets with FramePick, and decode\_frame\_pick takes the texel nearest the pointer among the programs' pick ids; the view maps it back to a Hit: the entity, the primitive, the item, an image's pixel and, where a depth was read, the world position. |
| `scale_bar` | scale\_bar.h: the scale bar of a scene view (design/scenes.md, "The scale bar"): its length, its label and when it shows. | `src/runtime/scene/scale_bar.h`, `src/runtime/scene/scale_bar.cpp` | The view layer draws it with ImGui over the picture, natively and in a browser alike (live/live\_views\_draw.cpp); this header is the one statement of the rule. The length is the longest of 1, 2 and 5 times a power of ten, in scene units, whose bar fits in a fifth of the picture's width, so the bar takes 8 % to 20 % of the width. In 3-D the scale is the orbit target's, the centre of the picture, and the label says so; in 2-D it is exact. Through a pinhole the bar hides, because the picture has no single depth to measure at. |
| `scene` | scene.h: the scene store of the scene core (design/renderer-core.md, "The scene core"; design/scenes.md, "The scene model"). | `src/runtime/scene/scene.h` | A SceneTree holds one scene: its space, up axis and units; its entities by path, stored as arrays with each parent before its children; each entity's transform, camera and one batch per primitive type; the class table. A batch describes arrays that live in layer buffers (buffer, byte offset, count, stride and format, by role) and never copies their data. Every part has a stamped layer and a static layer, so that a clear removes stamped parts and keeps the scene's setup. update() recomputes, in one forward pass over the dirty subtrees, the world matrices (composed in double) and the bounds. Library pieces draw each batch. Decisions where the design was incomplete (each is in the step's report): - The root takes one of the 1,024 entity rows, because it may hold primitives and a batch names its entity's row; a scene therefore holds the root and 1,023 named entities. - Cameras are refused in a 2-D scene, on the root, inside a camera's pixel space and on an entity whose subtree holds 3-D batches or cameras. - A colour stream is 4 bytes an item (packed RGBA, f32 value bits or an i32 class id), and the break mask of strips is 4 bytes a vertex whose first byte is the flag: WebGPU allows only vertex strides that are multiples of 4, so (N, 3) colours and a one-byte mask are expanded by the producer. - The world bounds of a scene cover its 3-D batches and its cameras' centres. Batches in a camera's pixel space are left out, because their place depends on the plane distance, which depends on the bounds. |
| `scene_main` | The scene core's headless tests (src/runtime/scene): no GPU and no window. | `src/runtime/scene/tests/scene_main.cpp` |  |
| `scene_math` | scene\_math.h: the double-precision vectors and 4 x 4 matrices of the scene core. | `src/runtime/scene/scene_math.h` | Matrices are column-major (element (row r, column c) at m\[c \* 4 + r\]) and compose as clip = P \* V \* M \* p, the conventions of design/renderer-core.md ("Conventions"). The scene core composes in double and rounds a draw's matrix to f32 once. |
| `scene_palette` | scene\_palette.h: categorical palette and default point colour of the scene core. | `src/runtime/scene/scene_palette.h` | Generated by tools/colors/shared\_colors.py from tools/colors/shared\_colors.json; do not edit by hand. |
| `scene_tree` | scene\_tree.cpp: the scene store, its world matrices and its bounds (scene.h). | `src/runtime/scene/scene_tree.cpp` |  |
| `test_scene_cameras` | The cameras: the orbit's azimuth convention for every up axis, the up-axis switch, the 2-D pan and zoom, looking through a pinhole, fitting, the starting camera and reset (src/runtime/scene/camera.h). | `src/runtime/scene/tests/test_scene_cameras.cpp` |  |
| `test_scene_matrices` | World matrices: composition down a path in double, 2-D transforms, the camera's pixel-space matrix, hidden entities for non-finite poses, and the bounds that follow (src/runtime/scene/scene.h, SceneTree::update). | `src/runtime/scene/tests/test_scene_matrices.cpp` |  |
| `test_scene_pick` | Picking: the pick pass's draw list (pick entries into a 16 x 16 RG32Uint window reached by zooming clip space), the map from pick id to entity and primitive, and the decoding of read-back ID texels into hits (src/runtime/scene/pick.h); and the pick of a program, read from the ID target of a frame that the view drew, with the refusals of its pointer, window and bytes. | `src/runtime/scene/tests/test_scene_pick.cpp` |  |
| `test_scene_scale_bar` | The scale bar of a scene view (src/runtime/scene/scale\_bar.h; design/scenes.md, "The scale bar"): the chosen length over a table of zoom levels, the label with its prefixes, and the bar against the projection the view draws with, headless. | `src/runtime/scene/tests/test_scene_scale_bar.cpp` | The table of zoom levels is generated by one rule, so that the browser's fallback can check its own bar on the same table: units per pixel m x 10^e for m in {1, 1.3, 2, 3.7, 5, 7.9} and e from -9 to 9, at widths of 160, 201, 333, 640, 1000, 1920, 2560 and 4000 logical pixels. |
| `test_scene_store` | The scene store: the path grammar, the limits, the entity arrays, parts, clears and static items, and batch descriptions (src/runtime/scene/scene.h). | `src/runtime/scene/tests/test_scene_store.cpp` |  |
| `test_scene_surface` | The scene tests of the surface primitive and the depth offset (design/instrument-interface.md, Draw Kinds and Depth Offset). | `src/runtime/scene/tests/test_scene_surface.cpp` |  |
<!-- END generated module_map src/runtime/scene -->

**`src/runtime/tensor_bridge/`**

<!-- BEGIN generated module_map src/runtime/tensor_bridge -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `tensor_bridge` | TensorBridge — host-side core of caliper.tensor\_bridge.v1 (docs/instruments/services/caliper-tensor-bridge-v1.md). | `src/runtime/tensor_bridge/tensor_bridge.h`, `src/runtime/tensor_bridge/tensor_bridge.cpp`, `src/runtime/tensor_bridge/tests/test_tensor_bridge.cpp` | Pure logic over the HostRenderer texture seam: it validates a CaliperTensor against the frozen v1 acceptance rules, colormaps/expands it into RGBA8 on the CPU staging path, or forwards a device tensor to the backend's device path — and keeps the id -&gt; backend-handle bookkeeping (§5.4). It never links torch and never names a graphics API; the renderer stays swappable. This lives in the exe / gfx-test link scope, NOT caliper\_host\_lib: it depends on the HostRenderer interface only (header), so unit tests drive it with a stub renderer and no window. |
<!-- END generated module_map src/runtime/tensor_bridge -->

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

`builder_import.cpp` reads file replies and maps each new source to its loader. It keeps all refusals and reports the first one to the pane.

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

`ui_source_image_rgba` converts a tensor to RGBA bytes for the texture pool.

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

`ui_imgui` coordinates the widgets and draw surfaces of a piece. The backend records the widgets and counts the bytes for each draw.

`ui_imgui_look` supplies the fonts, sizes and colors of a piece from the Caliper App theme.

`ui_imgui_pointer` reads button, wheel and gesture input for the current item. It uses the bounds of the active surface for local coordinates.

`ui_piece_context_scope` saves the three current contexts on the caller’s thread. It restores them when the caller leaves the scope.

`ui_panel_loading` tracks progress and the start time of the current stage. The frame thread saves the values in the panel window.

`ui_piece_frame` keeps the private input, backend and recovery marks for one draw. A suspended draw keeps its source data until the browser resumes it.

`ui_imgui_key_marks` keeps the last mark picks and the key mask transaction for one piece.

`ui_text_layout` checks the text rectangles of one draw for clipping and overlap within the same region.

`ui_piece_body` records the vertex spans of a piece and checks which triangles remain visible after clipping.

`ui_image_texture_pool` retains the images of the displayed frame and the candidate frame until the destination can release them.

`ui_browser_panel_control` draws the Stop or Restart button and checks the display frame for a press. The panel controls the script.

`ui_panel_status` draws panel status and returns the stage of a retained frame. The panel owns its widget records.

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

**`src/core/jobs/`**

<!-- BEGIN generated module_map src/core/jobs -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `background_tasks` | BackgroundTasks starts asynchronous tasks and waits for them as a group. | `src/core/jobs/background_tasks.h` | The owner signals cancellation before join. A caller can abandon a result without blocking the frame that must answer a worker's command. |
| `job_control` | JobControl coordinates cancellation and commit for a command job. | `src/core/jobs/job_control.h` | A command worker checks cancellation between operations. A running library call can install an interrupt while its resource is alive. The mutex orders cancellation, release of the interrupt and commit. |
| `job_events` | The job event interfaces let workers publish status updates for each job. | `src/core/jobs/job_events.h` | A job owns its published record for exactly its lifetime in the tray. The command layer supplies the record implementation, but a build can omit that layer. A worker can report from any thread or outlive the ring. |
| `job_system` | JobSystem owns the worker list. | `src/core/jobs/job_system.h`, `src/core/jobs/job_system.cpp` | Worker faults become job failures. Each job serializes its progress and end before it releases its last worker reference. |
| `progress_watchdog` | progress\_watchdog.h: silence-based progress watchdogs for host and builder operations, replacing fixed wall-clock deadlines with liveness checks. | `src/core/jobs/progress_watchdog.h`, `src/core/jobs/tests/test_progress_watchdog.cpp` | Long-running work that continues to make forward progress (streaming bytes, tokens, chunks, rows, stderr output, or heartbeats) stays alive indefinitely; work that goes completely silent expires after the configured silence window. The default progress silence window is 30 s. It uses three intervals of the original 10 s heartbeat from Caliper Net wire protocol v3. Header-only C++17, zero background threads, zero link dependencies. |
| `test_jobs` | These tests check job progress, cancellation, shutdown and fault reports. | `src/core/jobs/tests/test_jobs.cpp` |  |
<!-- END generated module_map src/core/jobs -->

**`src/core/loaders/`**

<!-- BEGIN generated module_map src/core/loaders -->
| Component | Purpose | Files | Contract |
|---|---|---|---|
| `db` | Db: the workspace database (workspace.duckdb, or an in-memory database in tests) opened with the safety settings of design/loaders.md ("What the database may read"). | `src/core/loaders/db.h`, `src/core/loaders/db.cpp` | It hides DuckDB behind a small interface so that only db.cpp includes duckdb.hpp; every DuckDB call is wrapped so that no exception leaves it. Two kinds of SQL reach it. Trusted SQL, which this library builds with quoted identifiers and literals, goes through execute() and the helpers. ReadDb is the type of every connection that is not the one writer. Untrusted SQL (a loader's `sql`, a query) must pass check\_select() first, and query() runs it read-only inside a transaction that is rolled back, with a row limit and a time limit. Not thread-safe: the caller serialises. Internal to the loaders module. |
| `file_io` | InputFile: bounds-checked random reads of one regular file, for the readers. | `src/core/loaders/file_io.h`, `src/core/loaders/file_io.cpp` | Every read is checked against the file's size as measured when it opened, so a header's offsets can never send a read past the end. Internal to the loaders module. |
| `hdf5` | The HDF5 reader. | `src/core/loaders/hdf5.cpp` | This build has no libhdf5 (the build never fetches or installs one), so the reader is a refusal that points to the safe routes: a conversion to safetensors or .npy, or the Python loader, which reads the file with h5py. design/loaders.md ("HDF5") records the plan. |
| `image` | The image reader: PNG and JPEG through stb\_image, into u8 \[H, W, C\]. | `src/core/loaders/image.cpp` | Static linkage (STB\_IMAGE\_STATIC) prevents conflicts with other copies of stb\_image. This file includes only the PNG and JPEG decoders. The reader checks the dimensions before it decodes the image. |
| `inference` | Inference of the reader of a dropped file, and the default loader for it. | `src/core/loaders/inference.h`, `src/core/loaders/inference.cpp` | The reader comes from the extension first, then from the first bytes: - a pickle or a torch archive is refused first, whatever the extension says ("loader.pickle\_refused", see pickle.h); - when the extension names a reader and the bytes identify a different binary format, inference fails with "loader.reader\_mismatch", naming both; text formats (csv, json, jsonl) have no signature, so they clash only with bytes that identify a binary format; - when the extension names no reader, the bytes decide among the binary formats, and a file that matches none fails with "loader.no\_reader", which points to the Python loader. No function here throws. |
| `interpreter_path` | The interpreter search uses the directory separators of the operating system. | `src/core/loaders/interpreter_path.h`, `src/core/loaders/platform/interpreter_path_posix.cpp`, `src/core/loaders/platform/interpreter_path_win.cpp` | Read-only queries accept arbitrary command names and retain no state. |
| `loaded_source` | LoadedSource: one output of a loader run, a `table` or `tensor` source of the catalog. | `src/core/loaders/loaded_source.h` | Its fields match the catalog entry. The to\_json() method returns the entry in JSON format. {"id": "tensor:attn", "kind": "tensor", "name": "attn", "title": "attn", "origin": {"loader": "run42-weights", "file": "model.safetensors"}, "columns": null, "rows": null, "dtype": "f32", "shape": \[12, 64\], "rate\_hz": null, "bytes": 3072, "wire": true, "warnings": \[\], "updated\_at": "2026-11-15T12:00:00Z"} The storage fields after them say where the data lives; they are kept in caliper.sources and are not part of the catalog entry. The catalog module's CatalogProvider for loader outputs is a thin adapter over this struct. |
| `loader` | The loader format v0: a declarative recipe that turns files into catalog sources. | `src/core/loaders/loader.h`, `src/core/loaders/loader.cpp`, `src/core/loaders/tests/test_loader.cpp` | design/loaders.md ("The loader format v0") is the reference. caliper\_loader = 0 \[loader\] id, title, description \[input\] path (a file or a glob), reader (optional; inferred) \[reader\] the reader's options \[\[output\]\] name, title, mode, sql (tabular readers) or tensor and \[\[output.transform\]\] records (tensor readers); a Python loader's output selects one of the script's outputs with `tensor` (and may transform it) or `table` (with mode and sql) Parsing is strict: an unknown key, a wrong type or a missing key is an error whose `where` is the line and column ("12:7") when the text came from TOML, or the key path ("output\[0\].mode") when it came from JSON; the message names the key path either way. The canonical writer emits the keys in a fixed order and keeps no comments. The JSON form is the TOML tables as JSON objects. No function here throws. |
| `npy` | The .npy reader and writer. | `src/core/loaders/npy.cpp` |  |
| `npy_format` | The .npy format, shared by the npy and npz readers and by write\_npy: the header (magic, version, a Python dict literal), the dtype string, and the conversion of big-endian or Fortran-order data into the catalog's layout. | `src/core/loaders/npy_format.h` | Internal to the loaders module. |
| `npz` | The .npz reader: a zip archive of .npy members. | `src/core/loaders/npz.cpp` |  |
| `paths` | Path confinement and glob expansion for loader inputs. | `src/core/loaders/paths.h`, `src/core/loaders/paths.cpp` | A loader reads only files inside the workspace, inside a folder the user granted, or a file the user granted (AllowedRoots, all canonical paths). A path with a ".." segment is refused outright; every match is resolved to its canonical path, with every symbolic link followed, and must then lie inside one of the roots, so a symbolic link that points out of the workspace is refused too. A glob uses `*` (any characters within one path segment, not matching a leading dot), `?` (one character) and a segment that is exactly `**` (zero or more folders); the rest is literal. A relative pattern resolves against the workspace. The walk does not follow symbolic links to folders, goes at most 32 folders deep, visits at most 100,000 entries and returns at most 10,000 files, sorted. Errors: "loader.path\_not\_allowed", "loader.no\_match", "loader.too\_many\_files", "loader.bad\_value". No function here throws. |
| `pickle` | The pickle refusal. | `src/core/loaders/pickle.h`, `src/core/loaders/pickle.cpp`, `src/core/loaders/tests/test_pickle.cpp` | Loading a pickle runs code that the file chooses, so no native reader ever loads one; the loaders refuse such a file with "loader.pickle\_refused", whose message names the safe routes (convert the file to safetensors, or use the Python loader, which reads torch files weights-only and marks the catalog entry with a warning). A file is refused when any of these holds: - its extension is .pkl, .pickle, .pt, .pth, .ckpt or .joblib, whatever its bytes are; - its bytes start with the marker of pickle protocols 2 to 5 (0x80 and the protocol number), as a legacy torch .bin does; - its extension has no reader and its bytes look like a pickle of protocol 0 or 1 (a first opcode of "(", "\]", "}" or "c" and a final STOP opcode "."); - it is a zip archive with a member named data.pkl or ending in /data.pkl (the layout of torch.save), or a member that is a pickle by its name or its bytes; - it is an .npy file, or an .npz member, with the object dtype. The check reads at most the first and last bytes, a zip directory and the .npy headers inside it. No function here throws. |
| `python_loader` | The Python loader: a loader whose reader is "python" runs the user's script out of process, and Caliper reads back only files of formats its own readers already read safely. | `src/core/loaders/python_loader.h`, `src/core/loaders/python_loader.cpp`, `src/core/loaders/tests/test_python_loader.cpp` | design/loaders.md ("The Python loader") is the reference; LoaderStore::run() is the caller. The recipe names the script and, optionally, the interpreter and a limit: \[input\] reader = "python" \[reader\] script = "scripts/load\_ckpt.py" a file inside the workspace python = "/abs/path/to/python3" default: python3 on PATH; a bare name is looked up on PATH, and a relative path is refused timeout\_s = 120 1 to 3600 The script defines `def load(path, out)` and writes through `out`, an object of sdk/python/caliper/loader\_host.py, which this library embeds and writes next to each run. run\_python\_script() runs &lt;python&gt; -I loader\_host.py --script &lt;script&gt; --input &lt;file&gt; --output &lt;folder&gt; through acp::run\_process with a clean environment (PATH, HOME, TMPDIR, LANG, plus VIRTUAL\_ENV and the environment's bin folder first on PATH when the interpreter lies in a virtual environment), the empty output folder as its working folder, the time limit (after which the process group is killed), and at most 1 MiB kept of each output stream. read\_python\_manifest() then treats the folder as hostile: manifest.json is at most 1 MiB and nested at most 64 deep; unknown keys are refused; every name matches the id grammar and is unique per kind; every file is a plain name ("\[A-Za-z0-9\_\]\[A-Za-z0-9\_.-\]\*", at most 128 characters, ending in .npy for a tensor and .parquet or .csv for a table) of a regular file in the folder that is not a symbolic link and has one hard link; its declared size equals its real size; and the counts and sizes stay within PythonOutputLimits. Running a script runs the user's code with the user's privileges, so LoaderStore::run() refuses a Python loader unless the caller passes RunOptions::allow\_python, which the command layer sets after the user's approval (loader.python\_needs\_approval). Error codes: loader.python\_not\_available (no interpreter, no numpy, or a platform without process spawning), loader.python\_failed, loader.python\_timeout, loader.malformed, loader.path\_not\_allowed, loader.too\_large, loader.bad\_value, loader.unknown\_key, loader.missing\_key, loader.io. Process spawning is POSIX only for now; on Windows every run fails with loader.python\_not\_available. No function here throws. |
| `query` | The result of a read-only query of the workspace database, and the column description that a table source carries in the catalog. | `src/core/loaders/query.h` | Rows are JSON arrays in column order. Numbers, strings, booleans and null map directly; a non-finite float is the string "NaN", "Infinity" or "-Infinity"; every other DuckDB type (dates, decimals that do not fit a double, lists, structs, blobs, 128-bit integers) is its DuckDB text form. |
| `readers` | The reader names of the loader format, their extensions, and the formats that a file's first bytes identify. | `src/core/loaders/readers.h`, `src/core/loaders/readers.cpp` | A reader is one of csv, parquet, json, jsonl, arrow, npy, npz, safetensors, hdf5, image, wav and python. The first five produce tables through DuckDB; the others produce tensors, except python, the Python loader, which runs a script out of process and makes both (python\_loader.h). Extensions compare without case. No function here throws. |
| `refusals` | The refusal errors that several readers share. | `src/core/loaders/refusals.h` | Internal to the loaders module. |
| `safetensors` | The safetensors reader: an 8-byte header length, a JSON header and a byte buffer that the tensors index without holes or overlaps. | `src/core/loaders/safetensors.cpp`, `src/core/loaders/tests/test_safetensors.cpp` |  |
| `store` | LoaderStore: the loaders of one workspace, their runs and their outputs. | `src/core/loaders/store.h`, `src/core/loaders/store.cpp`, `src/core/loaders/tests/test_store.cpp` | The workspace folder holds the source of truth as text: loaders/&lt;id&gt;.loader.toml one saved loader each (loader.h) inputs.toml the files and folders the user granted tensors/&lt;name&gt;.npy derived tensors loader-outputs/&lt;id&gt;/run-&lt;n&gt;/ the checked outputs of a Python loader's last run: manifest.json, .npy, .parquet, .csv and workspace.duckdb holds the views and tables that loaders made plus two tables, caliper.loaders (one row per loader: the recipe text, timestamps and the last run's status) and caliper.sources (one row per output, the fields of LoadedSource). rebuild() recreates every row from the text files by running each loader again, except that a Python loader's sources are read back from its kept outputs and its script never runs; open() rebuilds a database that is missing or has no caliper schema, and otherwise brings the rows in line with the files. A Python loader (python\_loader.h) runs the user's code, so run() refuses one unless RunOptions::allow\_python is set for that run. Safety (design/loaders.md, "Safety"): every input path must lie in the workspace or in a grant; the database is opened with external access off, the allowed paths set to the workspace and the grants, autoload and autoinstall off and the configuration locked; every SQL text from a loader or a query must be exactly one SELECT. Only a user action should call grant(); a grant reopens the database with the new allowed paths. One LoaderStore per workspace per process. The store has exactly one write connection, and only StoreWriter holds it. The reason is that DuckDB resolves two writers by the failure of one transaction, and an order by convention fails at the first caller that does not know it. StoreWriter is move-only and exists once: take\_writer() hands it out, and whoever holds it is the only writer, on one thread at a time. LoaderStore itself only reads. Its functions use a read connection whose type has no write function (ReadDb in db.h), and they see the last committed state. The mutex of the store guards that connection and the published grants for a short read. No write holds it, except while a grant reopens the database. Failures return an error. |
| `store_fixture` | A unit test of the store is the one writer of its store. | `src/core/loaders/tests/store_fixture.h` | This fixture keeps the write handle beside the store: store-&gt; reads, and `store.writer` writes. The writer goes first at the end, so the store can close. |
| `tabular` | The tabular readers (csv, parquet, json, jsonl, and the arrow refusal): the relation that reads a list of files through DuckDB, and the view or table that one loader output makes from it. | `src/core/loaders/tabular.h`, `src/core/loaders/tabular.cpp`, `src/core/loaders/tests/test_tabular.cpp` | Internal to the loaders module. The files are canonical paths that already passed confinement; DuckDB's own allowed paths are the second line. An output's `sql` must be exactly one SELECT over the relation `input`; it is embedded as CREATE VIEW "name" AS WITH input AS (&lt;relation&gt;) SELECT \* FROM (&lt;sql&gt;) and the whole statement is parsed again and must be one CREATE. |
| `tabular_fixture` | Isolated workspace and database for loader queries. | `src/core/loaders/tests/tabular_fixture.h` | Each test owns a fresh fixture. |
| `tensor` | TensorData: a dtype, a shape and the bytes of a tensor, contiguous, row-major and little-endian, either owned in memory or mapped from a file at an offset. | `src/core/loaders/tensor.h`, `src/core/loaders/tensor.cpp`, `src/core/loaders/platform/tensor_posix.cpp`, `src/core/loaders/platform/tensor_win.cpp` | It is the value that the tensor readers produce, that the tensor transforms take and return, and that a tensor source of the catalog points to. A TensorData is cheap to copy: copies share one immutable block of bytes, which a mapping keeps mapped until the last copy goes. A tensor has at most kMaxTensorRank dimensions, every dimension is &gt;= 0, and a tensor of rank 0 is a scalar with one element. Element bytes may be unaligned (a safetensors buffer gives no alignment), so code that reads them uses element() or memcpy. On Windows the file is read into memory instead of mapped; the tensor still records its file and offset. No function here throws. |
| `tensor_ops` | The CPU reference implementation of the tensor transforms (slice, reduce, normalise) and the statistics that catalog.sample gives for a tensor. | `src/core/loaders/tensor_ops.h`, `src/core/loaders/tensor_ops.cpp`, `src/core/loaders/tests/test_tensor_ops.cpp` | A transform is a record of the contracts' fixed vocabulary, the same in a loader and in a blueprint. Its JSON form is {"op": "slice", "axis": 1, "start": 0, "stop": 4}, {"op": "reduce", "axis": \[2, 3\], "fn": "mean", "keepdims": false} or {"op": "normalise", "mode": "softmax", "axis": -1}. The rules, which a GPU version must match, are in design/loaders.md ("Tensor outputs and transforms"): - axes may be negative and count from the end; a list may not repeat one; - slice keeps the dtype; reduce and normalise compute in double precision and return f32 (f64 for f64 input); argmax and argmin return i64 and take exactly one axis; - std and var are population statistics; entropy divides by the sum and is in nats, skipping values &lt;= 0; NaN propagates everywhere else. Every result is a new owned tensor. Errors have codes "transform.\*", and apply\_transforms puts the failing transform's position in `where`. tensor\_stats and tensor\_sample read every element once and allocate only the sample. No function here throws. |
| `tensor_readers` | The native tensor readers: .npy, .npz, safetensors, PNG and JPEG images, WAV audio, and HDF5 (a refusal unless the build has libhdf5). | `src/core/loaders/tensor_readers.h` | Each reads a file that may be hostile: every size, count and offset in a header is checked against the file's real size and against ReaderLimits before anything is allocated or mapped, and every multiplication is checked for overflow. A reader returns its tensors in a TensorReadResult. A tensor whose bytes lie in the file in the catalog's layout (row-major, little-endian, a catalog dtype) is mapped where it lies; any other tensor is converted into owned memory (a "derived" tensor), within ReaderLimits::max\_derived\_bytes. A filter limits the work to the tensors a loader asked for; tensors it rejects are not read or inflated. Pickle never loads: an object dtype in an .npy file, or a pickle or torch archive inside an .npz file, fails with "loader.pickle\_refused". Errors use the codes "loader.io", "loader.truncated", "loader.malformed", "loader.unsupported", "loader.too\_large", "loader.pickle\_refused", "loader.hdf5\_not\_available", and the "tensor.\*" codes of check\_shape. Their `where` is the file's path. No function here throws. |
| `tensor_storage` | The tensor retains its backing store until the last view releases it. | `src/core/loaders/tensor_storage.h` | One writer opens a file range before publication. Readers borrow its immutable bytes. A failed open returns an error and no usable range. |
| `test_formats` | Builders of small test files in code: .npy files with any header, zip archives with stored or deflated members (and zip64 records or deliberate faults), safetensors files and WAV files. | `src/core/loaders/tests/test_formats.h` |  |
| `test_image_wav` | Tests of the image and WAV readers and the HDF5 refusal, on files made in code: PNGs through stb\_image\_write, a baseline JPEG fixture, and WAV files byte by byte. | `src/core/loaders/tests/test_image_wav.cpp` |  |
| `test_links_posix` | POSIX permits unprivileged link creation. | `src/core/loaders/tests/platform/test_links_posix.cpp` | Test each loader path at that boundary. |
| `test_loader_host` | Unit tests of sdk/python/caliper/loader\_host.py, run by ctest with the test interpreter in isolated mode: python -I test\_loader\_host.py &lt;loader\_host.py&gt; &lt;scratch folder&gt; The tests import loader\_host.py by path, as Caliper does. | `src/core/loaders/tests/test_loader_host.py` | They write files only in the scratch folder under the build tree. They use the standard library, NumPy and, when available, PyArrow. |
| `test_npy_npz` | Tests of the .npy and .npz readers on numpy-written fixtures and on files built in code, including hostile headers and archives. | `src/core/loaders/tests/test_npy_npz.cpp` |  |
| `test_util` | Helpers for the loaders tests: a fresh folder under the build tree for each test, and small file writers. | `src/core/loaders/tests/test_util.h` | Nothing here touches a path outside the build folder. |
| `torch` | A stand-in for torch in the Python loader tests, so that they need no torch. | `src/core/loaders/tests/fixtures/python/torch.py` | It has only what loader\_host.py uses: load(), Tensor and the bfloat16 dtype. load() refuses any call but load(file, map\_location="cpu", weights\_only=True), and it never unpickles anything: a test checkpoint is the pickle protocol marker b"\\x80\\x04" (so that Caliper's native readers refuse the file as a pickle) followed by JSON of the form {"\_\_record\_\_": "&lt;path where load() writes the arguments it got&gt;", "layers.0.weight": {"dtype": "float32", "shape": \[2, 3\], "data": \[...\]}, "nested": {"bias": {...}}, "epoch": 3} where a dict with "dtype" is a tensor, another dict nests, and anything else is a plain value. The dtype "bfloat16" gives a tensor whose numpy() fails, as torch's does, until float() converts it. |
| `wav` | The WAV reader: RIFF chunks, PCM 8, 16, 24 and 32 bit, IEEE float 32 and 64 bit, and WAVE\_FORMAT\_EXTENSIBLE, into \[frames, channels\] with rate\_hz. | `src/core/loaders/wav.cpp` |  |
| `zip_reader` | A small, strict reader of zip archives for the npz reader and the torch archive check: the central directory (with zip64 records), stored and deflated members, and CRC-32 checks. | `src/core/loaders/zip_reader.h`, `src/core/loaders/zip_reader.cpp` | It trusts no size in the archive: the directory must lie before its end record, each member's data must lie before the directory, members may not overlap, and every count is bounded by ReaderLimits. Multi-disk archives and encrypted members are refused. Internal to the loaders module. |
<!-- END generated module_map src/core/loaders -->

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

The module `sdk/python/caliper/_control_calls.py` supplies the public run controls. The package exports the calls. The control state stays in `_controls.py`.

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
