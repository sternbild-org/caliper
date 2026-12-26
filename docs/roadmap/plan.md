# Plan

This page is the one plan of Caliper. It gives the current trajectory with its entries in the order of the work, the later trajectories, and the work outside the plan. Each estimate on this page is an estimate, not a date.

## Plan Rules

These rules give the plan one fixed form:

- **Trajectory.** A trajectory takes one domain to a feature set that works. Only the current trajectory has entries.
- **Source.** An entry exists only if the user walk in [Product Direction](direction.md#user-walk) or the [architecture properties](../development/system-architecture.md#architecture-properties) have a line for it. Product Direction and the architecture properties change only on the word of the project owner, and agents do not add entries.
- **Fields.** Every entry section has the same three fields: A Person Can, Source and Done When. The table of [Current Trajectory](#current-trajectory) holds the status, Needs First, Runs Beside and estimate of each entry. Each estimate is labeled as an estimate, and the status is Done, In progress or Not started. An entry that is next or in progress also has a Pull Requests list.
- **Pull requests.** The Pull Requests list of an entry gives its pull requests in the order of the work, and each item states one result. One item can be a series of pull requests with one module, one file or one command each. A pull request that proves its item wrong changes the list in the same pull request.
- **Reasons.** An item of this page states its result and the check that proves it. A number on this page is a measurement with its date or an estimate with that label. [Limits, Behaviors and Permissions](../development/code-conventions.md#limits-behaviors-and-permissions) gives the rule for every limit and rule of the repository.
- **Other work.** Pull requests, tasks and ideas are not plan entries. A pull request or a task links to the entry that it serves, and an idea goes to a GitHub issue.
- **Done.** Done When is a demo that the project owner judges on the real model, or a check that fails visibly when the result is missing.
- **Gate and demo.** [Testing](../development/testing.md#local-real-model-gate) says when the real-model suites run on `main` and which pull requests of an entry run them. Each entry ends with a demo that the project owner judges.

## Current Trajectory

The current trajectory is MNIST Bench on Mac and Linux. It takes the user walk to a feature set that works on the MNIST demo, in Caliper App and Caliper Web, on Mac and Linux. Its end is the Beta. One Reference, Ordered Layers, Enforced Boundaries, One Command Path and One Name per Concept come from the architecture properties. The other six entries complete the user walk on that structure.

Two rules set the reach of the walk entries:

- **Machines.** The Done When of each walk entry holds on a Mac with Apple Silicon and on a DGX Spark, a Linux machine on arm64 with CUDA. Caliper App runs on both machines.
- **Browser.** Caliper Web does steps 2 to 5 of the user walk on a session that runs, with the same commands and the same state as Caliper App. Three parts stay in Caliper App only: the start of a session (install, open of a model or a workspace from disk, attach), the [Builder Pane](../builder/builder-pane.md) with the [Node Editor](../builder/node-editor.md), and the settings. In the browser, a person changes an instrument through the agent.

The table gives the entries in the order of the work, with the state of each entry. Most entries run one after the other, and the Runs Beside column names the entries that run side by side. One Name per Concept has two groups of pull requests, and its row has the place of the second group.

| # | Entry | Status | Needs First | Runs Beside | Estimate |
|---|---|---|---|---|---|
| 1 | [One Reference](#one-reference) | Done, 20 December 2026 | Nothing | | 1 week |
| 2 | [Ordered Layers](#ordered-layers) | Done, 24 December 2026 | One Reference | | 2 weeks |
| 3 | [Enforced Boundaries](#enforced-boundaries) | In progress | Ordered Layers | One Command Path | 7 weeks |
| 4 | [One Command Path](#one-command-path) | In progress | Enforced Boundaries. The work starts after the split of the main application file. | The rest of Enforced Boundaries, Remote Run | 5 weeks |
| 5 | [Watch](#watch) | In progress | One Command Path and the first group of One Name per Concept | Control from Any Window | 2 weeks |
| 6 | [Control from Any Window](#control-from-any-window) | In progress | One Command Path and the first group of One Name per Concept | Watch | 3 weeks |
| 7 | [One Name per Concept](#one-name-per-concept) | In progress | One Command Path. The second group starts after Control from Any Window. | Remote Run | 3 weeks |
| 8 | [Ask and Approve](#ask-and-approve) | Not started | Control from Any Window | | 1 week |
| 9 | [Keep and Reuse](#keep-and-reuse) | Not started | Ask and Approve | | 1 week for the saved instruments. The run store has no estimate before the proof of its first item. |
| 10 | [Remote Run](#remote-run) | Not started | Enforced Boundaries. The final check also needs Control from Any Window. | One Command Path, One Name per Concept | 2 weeks |
| 11 | [Open a Running Model](#open-a-running-model) | Not started | All other entries | | 1 week |

Each value in the Estimate column is an estimate, not a date. Ordered Layers, Enforced Boundaries, One Command Path and One Name per Concept take 17 weeks in sequence, and about 16 weeks with the overlap (estimate). Thus the trajectory takes about 23 to 24 weeks from the start (estimate).

### One Reference

One reference states the structure, the code rules and the plan, and every other page links to it. [System Architecture](../development/system-architecture.md) and the three standards pages exist.

- **A Person Can.** A contributor finds each rule on one reference page and each plan entry on this page.
- **Source.** Architecture property 1.
- **Done When.** The architecture page and the plan page are on `main`, and no second copy of a rule or of the plan exists in the repository.

### Ordered Layers

The source tree moves into the eight layer folders of [System Architecture](../development/system-architecture.md#layers), and the interfaces for other code move to `sdk/`. A script moves each file with `git mv` and changes the includes and the CMake source lists. A check runs the script again on the base and compares the result with the pull request. Tests move with their modules, other tests go to the four folders of `tests/` that [Testing](../development/testing.md#test-structure) names, and fixtures go to `support/` under `tests/`. The move rewrites no test and deletes no code, and it completes the cleanup of the top-level layout. The layer folders exist, and [Module Map](../development/module-map.md) lists the modules in them.

- **A Person Can.** A contributor finds each module in the folder of its layer and knows from the folder what the module can use.
- **Source.** Architecture property 2.
- **Done When.** The folder list on `main` equals the layer table, and the MNIST demo runs as before on the Mac and on the DGX Spark. No test file sits outside the folders that [Test Structure](../development/testing.md#test-structure) names.
- **Pull Requests.**
    1. **Move Preparation.** The move script, its rules file and the path map go to `tools/`. The workflows read the base-commit scripts from the new path first and then from the old path. This page gets the Pull Requests lists.
    2. **Workflow Time Limits.** Every `timeout-minutes` of a job or a step leaves the workflows, as [Time Limits](../development/ci.md#time-limits) states. The compiler cache saves directly after the build step. A later test failure thus does not discard it. This item comes before the move, because the move changes every source path. Its pull request run, its merge queue run and the next build of `main` thus compile with an empty cache.
    3. **Mechanical Move.** The first commit is the output of the script and nothing else. The second commit holds the code that builds a path from folder names or from its own depth, and the install rules. Merges stop from the last script run to the merge. The proof has four parts: a second script run on the base gives the first commit byte for byte, each preset builds, the list of tests and their results stay the same, and an install into a temporary folder gives the same files.
    4. **Move Completion.** The path fallback goes. The move script and its path map go too, because no later item plans a scripted move of the source tree. A CI check compares the folder list with the layer table, and a second check fails on a test file outside the named folders. [Module Map](../development/module-map.md) and the Migration State section state the new tree.

### Enforced Boundaries

The tools that [System Architecture](../development/system-architecture.md#layers) names check every include, import and link, and they replace the boundary check scripts of the project. The build fails on a dependency against the layer order. [Source Boundaries](../development/ci.md#source-boundaries) checks the direction of each include and import. CMake checks some links.

Each file holds a cohesive area that a maintainer works on as a unit. The main application file went first because it combined independent areas, such as workspace selection and the live session. These areas now have separate files in `src/app/application/`. A count on 19 December 2026 found 28 product files and 23 test files with more than 2,000 lines. This count sets no limit and has no effect on the split list.

GPU code for one vendor moves behind the device adapter interface of [System Architecture](../development/system-architecture.md#device-adapters). The live client, the producer, the renderer and Caliper Py use the Metal and CUDA adapters for tensor memory. The public header `sdk/instrument/include/caliper/adapters/exportable_pool.hpp` still makes its own CUDA memory calls. The [platform check](../development/ci.md#source-boundaries) identifies shared files with conditions on an OS or a GPU. Each condition moves into a platform file, a backend file or an adapter folder.

Each module gets one test target, and the shared test executable `caliper_tests` goes. A coverage run over the full suite and the real-model acceptance lists the functions that never run. Each of these functions goes, or it gets a named reason to stay.

- **A Person Can.** A contributor sees a change with a wrong include, import or link fail in CI before a review. A contributor adds a GPU with one adapter folder and one registry row, and edits no shared file.
- **Source.** Architecture properties 3, 8 and 9.
- **Done When.** A change with a wrong include fails CI, and the boundary checks pass on every test target. The split list is complete. For each listed file, a reviewer confirms that the code for its area stays together and that independent areas have separate files. The headless builder builds and passes its tests with no window. The unit suites run under the sanitizers on Linux, and the Mac sanitizer job covers the Mac platform files and the Metal backend. The three unused-code checks of [Code Conventions](../development/code-conventions.md#file-shape-unused-code-and-repeated-code) run in CI and pass. The platform check runs in CI and finds no OS or GPU conditions in shared code on `main`. The device adapter suite passes for the `metal` and `host` adapters in CI and for the `cuda` adapter on the DGX Spark. A test adapter that exists only in the tests folder registers and passes the suite with no edit to a shared file.
- **Pull Requests.**
    1. **Application File Split.** A script splits `src/app/main.cpp` into a class header and a small set of source files by area. For example, one file holds the workspace methods and another holds the live session methods. The frame order stays the same, and a second script run on the base gives the same tree.
    2. **Boundary Checks.** Each layer folder gets a `DEPS` file, and `checkdeps`, `import-linter`, the ESLint rule and the platform condition check run in CI. The platform check covers OS and GPU conditions outside platform folders, device adapter folders and graphics backend files. The include and import checks have no exceptions. The platform condition check fails when a condition has more uses than at the base commit. The repository stores no list of the present conditions, because each branch that moves a listed file would edit it.
    3. **Upward Include Removal.** `core` gets an interface for the Luau checks that `runtime` implements, and the copy counters of Caliper Py go through the embed C interface. One pull request holds one fix.
    4. **Mutual Module Pairs.** The module pairs that include each other in `app` and in `runtime` get one direction. One pull request holds one layer.
    5. **Narrow Targets and Module Test Targets.** Each layer target links only the layers below it, and each module gets its own test target. The work goes from the lowest layer up, with one pull request per layer. A CI job builds and tests `protocol`, `compute` and `sdk/` with no other layer. The last pull request removes `caliper_tests`.
    6. **Device Adapter Interface.** `compute` gets the `DeviceAdapter` interface, the registry, the registry file registry/devices.toml with its generated kind tables, the `host` adapter and the conformance suite. The interface sits below the public `CaliperTensor` and its `CaliperDeviceKind`, which keep their form. The neutral description of external memory moves below the graphics layer, and the snapshot of a live view carries it in place of a Metal buffer. An inventory in this pull request lists each call that differs by vendor and the interface part that takes it.
    7. **Metal and CUDA Adapters.** The Metal memory code and the CUDA memory code move into the adapter folders `src/compute/device/<name>/` named metal and cuda, with one adapter per pull request. The sources are the device queries, the live client, the tensor bridge, the producer, the CUDA driver table, the CUDA storage and pool, the CUDA kernels and the Vulkan slot import. The tensor bridge, the live client and the producer select an adapter by the device kind, with no condition. The memory budget of `protocol` takes its device figure as a value. Thus `protocol` includes no GPU header. The live views draw the same pixels, and the copy counters of the real-model acceptance stay the same.
    8. **Device Kinds in Caliper Py.** One Python module maps a tensor to its device kind through the DLPack protocol and asks the native registry for the capabilities. The other modules of Caliper Py and Caliper C++ name no device kind, and a lint rule holds this.
    9. **GPU Programs as CUDA Kernels.** On Linux with CUDA, a GPU program runs as a CUDA kernel in the CUDA context of the script. The WGSL library writes the CUDA text of each program, the adapter compiles it at run time, and the kernel reads each tensor at its own address with no copy. The Vulkan pool of the producer and the hand copies of the MNIST example go. The work has two pull requests: the CUDA output of the WGSL library with its test in host form, and then the kernels part of the CUDA adapter with the producer on it. The piece path, GPU programs and instrument building acceptance suites pass on Linux with CUDA, and a training with a program in each step gives the same weights, bit for bit, as the same training without a program.
    10. **Platform Conditions.** Each shared file loses its conditions on an OS. The code for one OS moves to a file with the OS in its name in a platform folder, and CMake selects the file. One pull request holds one module, and these pull requests run side by side.
    11. **File Splits.** The [file split list](#file-split-list) names each input and the files for its areas. The first pull request includes the list and the first group. Each commit splits one input without a change to behavior. The reviewer checks each group against the [file shape rule](../development/code-conventions.md#file-shape-unused-code-and-repeated-code).
    12. **Python and Web Boundaries.** The import cycle between `caliper` and `caliper.interp` goes. `web/src` splits, and its public part, Caliper JS, moves into `sdk/`.
    13. **Tools Folders.** `tools/` splits into folders by purpose.
    14. **Workflow and Build Values.** Each number, condition and option in the workflows, the composite actions, the CMake presets and the tools gets its reason beside it, or it goes. Examples are cache sizes, worker counts, path filters and runner versions. One pull request covers the full set because each separate review requires a complete hosted run and a merge queue run. Separate commits group the workflows and tools. The pull request lists the removed values and the reasons for the other values. Hosted checks verify the result.
    15. **Sanitizers on Linux.** The unit suites of the headless layers run under ASan and TSan on Linux runners, and the required checks `asan` and `tsan` include their results. The Mac sanitizer job keeps the Mac platform files and the Metal backend.
    16. **Reach of Checks.** A generated table lists each CMake preset and each test with the CI job, the lane or the local gate that reaches it, and a CI check fails on a preset or a test with no row. The site and docs links resolve in a check. Each preset, test and link that no check reaches today gets a check or goes, as [Code Conventions](../development/code-conventions.md#file-shape-unused-code-and-repeated-code) states.
    17. **Unused Code.** Vulture, knip and the CMake membership check run in CI. A coverage run over the full suite and the real-model acceptance, on the Mac and on Linux, lists the functions that never run. A function goes only when the run of each platform that compiles it shows it unused. Each other function on the list gets a named reason to stay.
    18. **Checks with No Exceptions.** The last pull request removes the comparison with the base commit. The platform condition check then rejects every OS or GPU condition in shared code. The Migration State section states the result.

#### File Split List

Each row names one input. Each output stays in the input folder unless the row gives a subfolder. A file name that appears again keeps part of the input. Each commit moves one input and keeps its behavior.

The first group uses existing targets. The other cuts follow the changes to the layer targets, devices, live client, producer, event stream and approvals. Their source lists or state owners change with that work.

| Group | Input | Areas and Output Files |
|---|---|---|
| Runtime | `src/runtime/interface_engine/ui_vm.h` | Piece checks and VM lifetime in `ui_vm.h`, frame data and results in `ui_frame.h`, draw options and host calls in `ui_backend.h` |
| Caliper CLI | `src/cli/cli.h` | Argument parser and command declarations in `cli.h`, command operations and their helpers in `cli.cpp` |
| Caliper C++ | `sdk/cpp/include/caliper/torch.hpp` | Model hooks and watch lifetime in `torch.hpp`, tensor conversion and view overloads in `detail/torch_tensor.hpp` |
| Caliper Py | `sdk/python/caliper/_dataview.py` | Request checks, offers and layout in `_dataview_request.py`, tensor execution and the live registry in `_dataview.py` |
| Caliper Py | `sdk/python/caliper/interp/_backend.py` | Model access and inference in `_backend.py`, dictionary access and feature hooks in `_features.py` |
| Caliper Py | `sdk/python/caliper/interp/_index.py` | Disk and live queries in `_index.py`, index format and construction in `_index_build.py` |
| Later | `src/protocol/net/ws.cpp` | Socket transport in `ws.cpp`, WebSocket handshake and frames in `ws_frames.cpp` |
| Later | `src/protocol/net/net_sender.cpp` | Connection and send loop in `net_sender.cpp`, subscriptions and sample queues in `net_subscriptions.cpp` |
| Later | `src/compute/live/live_run.cpp` | Session discovery and lifetime in `live_run.cpp`, shared slots and control exchange in `live_slots.cpp` |
| Compute | `src/compute/producer/producer_runtime.inc` | Device resources and program execution in `producer_runtime.inc`, checks of program and derive declarations in `producer_declarations.inc` |
| Core | `src/core/session/history.cpp` | Step retention, evaluation claims and results in `history.cpp`, cursor movement for the session and the browser mirror in `cursor.cpp` |
| Later | `src/core/runner/model_runner.cpp` | Child process and run state in `model_runner.cpp`, control exchange in `model_connection.cpp` |
| Later | `src/runtime/interface_engine/ui_vm.cpp` | Luau compilation and VM lifetime in `ui_vm.cpp`, source access in `ui_vm_sources.cpp`, state and command bindings in `ui_vm_state.cpp` |
| Later | `src/runtime/interface_engine/ui_vm_graphics.cpp` | Shared graphics bindings and theme in `ui_vm_graphics.cpp`, plots in `ui_vm_plots.cpp`, canvas and gestures in `ui_vm_canvas.cpp`, scenes in `ui_vm_scene.cpp` |
| Later | `src/runtime/interface_engine/ui_imgui.cpp` | ImGui backend in `ui_imgui.cpp`, panel lifetime and recovery in `ui_panel_host.cpp`, texture pool in `ui_image_pool.cpp` |
| Later | `src/runtime/interface_engine/ui_imgui_graphics.cpp` | Plot and image draw in `ui_imgui_graphics.cpp`, vector canvas in `ui_imgui_canvas.cpp`, scene interaction in `ui_imgui_scene.cpp` |
| Later | `src/runtime/interface_engine/ui_vector.cpp` | Vector surface and draw commands in `ui_vector.cpp`, fill and stroke geometry in `ui_tessellation.cpp` |
| Later | `src/runtime/blueprint_runtime/blueprint_runtime.cpp` | Frame preparation and state in `blueprint_runtime.cpp`, panel draw in `blueprint_panels.cpp`, scene picks and gestures in `blueprint_picks.cpp` |
| Later | `src/runtime/blueprint_runtime/blueprint_offscreen.cpp` | Render target and frame capture in `blueprint_offscreen.cpp`, replay sources and cursor state in `blueprint_replay.cpp` |
| Later | `src/runtime/live/ui_scene_host.cpp` | Viewports and overlays in `ui_scene_host.cpp`, source textures in `ui_scene_textures.cpp`, picks and gestures in `ui_scene_picks.cpp` |
| Later | `src/runtime/live/live_views_draw.cpp` | View chrome and selection in `live_views_draw.cpp`, image and heatmap draw in `live_images.cpp`, numeric plots in `live_plots.cpp` |
| Later | `src/runtime/live/live_net_source.mm` | Connection and stream state in `live_net_source.mm`, message and event dispatch in `live_net_messages.mm` |
| Later | `src/runtime/renderer/platform/vulkan_renderer_win.cpp` | Frame submission and swap chain in `vulkan_renderer_win.cpp`, external textures and copies in `vulkan_textures.cpp` |
| Later | `src/cli/cli_demo.cpp` | Command dispatch and reports in `cli_demo.cpp`, catalog in `demo_catalog.cpp`, environment and downloads in `demo_install.cpp` |
| Later | `src/app/pages/landing_screen.cpp` | Page layout and navigation in `landing_screen.cpp`, demo launch and progress in `landing_demos.cpp` |
| Later | `src/app/builder/agent_settings.cpp` | Settings state and persistence in `agent_settings.cpp`, provider probes in `agent_probes.cpp`, forms and dialogs in `agent_settings_draw.cpp` |
| Later | `src/app/builder/app_session.cpp` | Workspace and frame ownership in `app_session.cpp`, run controls in `app_run_control.cpp`, command and event delivery in `app_commands.cpp` |
| Later | `src/app/builder/blueprint_page.cpp` | Page lifetime in `blueprint_page.cpp`, edit and save actions in `blueprint_actions.cpp` |
| App | `src/app/builder/builder_pane_draw.cpp` | Pane layout, input and inspector in `builder_pane_draw.cpp`, node edits and live commands in `builder_graph.cpp` |
| Later | `src/app/builder/approval_cards.cpp` | Decisions and pending requests in `approval_cards.cpp`, card layout and input in `approval_card_draw.cpp` |
| Later | `sdk/cpp/src/run_impl.cpp` | Session lifecycle in `run_impl.cpp`, subscriptions and publication in `run_delivery.cpp`, scene updates in `run_scene.cpp` |
| Later | `sdk/cpp/include/caliper/embed.hpp` | Core and live views in `embed.hpp`, image encoding and export in `detail/png.hpp` |
| Later | `sdk/python/src/_native.mm` | Python bindings in `_native.mm`, embedded window and events in `_native_window.mm` |
| Later | `sdk/python/caliper/__init__.py` | Public calls and exports in `__init__.py`, route dispatch in `_routes.py`, window and readback in `_window.py` |
| Later | `sdk/python/caliper/_net.py` | Server and route lifetime in `_net.py`, link and producer delivery in `_net_delivery.py`, local stream files in `_stream_file.py` |
| Later | `sdk/python/caliper/_scene.py` | Scene objects and validation in `_scene.py`, batch admission and snapshots in `_scene_batch.py` |
| Later | `sdk/python/caliper/agent/loop.py` | Prompt turns and tool decisions in `loop.py`, request estimates in `context_size.py`, pane events in `pane_events.py` |
| Later | `web/wasm/src/main.cpp` | Browser startup and frames in `main.cpp`, source and view exchange in `view_bridge.cpp` |

The blueprint JSON reader and writer share the same field rules in `json_form.cpp`. The syntax visitors in `ui_lint.cpp` share one analysis. Both files stay intact. The tests for the first group still exercise the same modules and use the same fixtures.

### One Command Path

Every state change becomes a command in `CommandQueue`, and one thread drains the queue. The actions that the app window still runs outside the queue become commands. These are the actions that item 7 names as direct, the Luau run controls and the run bar. Slow commands become jobs that report through one event stream, and Caliper Web reads the same snapshot as Caliper App. Today Caliper API, Caliper MCP, Caliper AI and Caliper Web already submit commands to the queue.

The command table generates the Caliper API reference, the Caliper MCP tools, the Caliper CLI verbs and the bindings of Caliper Py and Caliper JS. It writes optional values in a form that tool clients with single-type schemas accept. Tests submit commands to a headless session with no GPU window and wait for the event that proves the result.

When a behavior gets a command-level test, the same pull request removes its old test that starts the app or drives the scripted interface. Every sleep and numeric time limit leaves the tests, and interface tests exist only in `interface/` under `tests/`. Today the tests have 189 sleep calls, 79 lines with a numeric wait or time limit and 338,000 lines in total. Of the test files, 98 start a process and 21 use the scripted drivers. The suite has no target size, and its size is a result that this entry reports.

- **A Person Can.** A person pauses or opens an instrument from any client, and every client shows the result.
- **Source.** Architecture properties 4, 6 and 7.
- **Done When.** The project owner pauses and opens an instrument from the browser window, and the app window follows. The time scan, the retry scan, the interface driver check and the skip check of [Testing](../development/testing.md#design-checks) run in CI and pass. Each old test that fails on and off under the sanitizers has a replacement or a rewrite under the test design. This page reports the new counts against those of today.
- **Pull Requests.** Each pull request that changes a behavior adds its command-level test and removes the old test of that behavior.
    1. **Test Scans.** The time scan, the retry scan, the interface driver check, the skip check and the raw read scan run in CI. Each scan counts the cases of each form over the whole tree and fails when a count is higher than at the base commit.
    2. **Job and App Events.** The event stream gets the `job` and `app` kinds, and the job system reports on it.
    3. **Approval Answers.** A command that needs approval returns its approval id at once, and the `approval` event carries the decision. The countdown of the approval card goes, and the tool descriptions state the new form.
    4. **Slow Commands as Jobs.** Each command that runs on a worker thread becomes a job with the same JSON result, with one command per pull request and `data.query` first.
    5. **One Drain Thread.** The second route into the session goes. The queue checks its sequence, and `capture.frame` is a barrier.
    6. **Controls as Commands.** The Luau run controls, the run bar and the viewer controls submit commands, and the journal shows each click.
    7. **App Actions as Commands.** Launch, open, Run Again, file drops, the first attachment, Home from Live and Detach go through the queue. One pull request holds these actions, because they share the `window` events and the private items of the queue. [App Actions](../development/app-actions.md) lists each action with its command. A second attachment that replaces the first, Home from a library or a blueprint page, the restart of a library, and the change of a workspace or a demo still change the state directly. These actions are the open work of this item.
    8. **Teardown and Stated Ends.** Teardown becomes commands with job cancellation, and the GPU release waits for the frame boundary. Each run, stream, connection, worker and job gets one owner and one stated end, as [State Changes and Threads](../development/code-conventions.md#state-changes-and-threads) requires. An inventory in the first pull request lists each of them with its owner, its end message and the place where a side still concludes an end from a loss.
    9. **Whole Publication.** One helper in C++ and one in Python write a file for a second process through a new file and a rename, and every such file uses it. Each object enters a shared list at the end of its construction. A scripted driver activates a control by its name after the enabled state of the control arrives as an event. An inventory in the first pull request lists the files, the shared lists and the driver actions.
    10. **Frame Snapshot.** The frame thread publishes one snapshot, and `page.snapshot` reads it. The draw then moves to the snapshot, with one page or panel kind per pull request.
    11. **Generated Command Surfaces.** `registry/commands.toml` holds one row for each command. `tools/registry.py` generates the descriptors, the [command reference](../reference/mcp-commands.md) with the callers of Caliper API, and the bindings of Caliper Py and Caliper JS. Caliper MCP and Caliper CLI build their tools and verbs from the descriptors. `tools/registry.py --check` compares each generated file in CI.
    12. **Registered Limits.** Each duration and each size limit in product code moves to `registry/limits.toml` with its source, or it goes. A pattern count on 20 December 2026 found 48 lines with a literal duration in 34 product files. A CI check then fails on a literal duration outside the generated tables.
    13. **Old Test Conversion.** Each test that the earlier pull requests did not reach takes its form under the test design. One pull request holds a group of modules, with separate commits for each module, because each pull request requires a complete hosted run and a merge queue run. Each pull request first judges each case of its modules by the subjects of [Testing](../development/testing.md#subjects-of-tests), removes the cases with no subject and the repeats, and converts the rest. A test of a behavior submits the command of the control to a session with no window. A test that stays in the app activates each control by its name and waits for a published state. Pointer steps stay only in the interface tests whose subject is the input. Each numeric bound of a test gets its source in a comment, or a check of the result itself replaces it. Each test reads its port, its scale and its paths from the product, and the waits of one kind use one helper of the support library. The limit option of the acceptance drivers, the test limit of the Playwright configuration and the wait factor `CALIPER_TEST_TIMEOUT_SCALE` go. Each pull request lowers the counts of the scans.
    14. **Zero Counts and Base Removal.** When all five scan counts reach zero, the last pull request removes the base-commit comparison and reports the new counts on this page.

### Watch

The MNIST demo has five instruments: Class Separation, Decision Boundary, Digit Occlusion, Spatial Robustness and Stroke Evidence. Class Separation, Stroke Evidence and Spatial Robustness are the acceptance set, and most of this entry exists. Each wait shows its current stage, and a view updates in place and never clears between two updates. Decision Boundary and Digit Occlusion get the same checks at the release. An instrument that fails a check leaves the demo list of that release.

This entry is the first one that Caliper App on Linux must pass. Today the Linux machine runs the producer of a session, and a Mac shows the views. Caliper App on Linux gets its live views, the GPU selection, the sensor feed, the viewer of a live session and the desktop GPU acceptance suites. Draft work for these parts exists from before the layer move, and this entry lands it on the new structure.

- **A Person Can.** A person watches Class Separation, Stroke Evidence and Spatial Robustness update live during training, in Caliper App and in Caliper Web, with no freeze and no partial draw.
- **Source.** User walk, step 2.
- **Done When.** The project owner watches the three instruments through a full MNIST training run and sees no freeze and no partial draw. The check holds in Caliper App and in Caliper Web, on the Mac and on the DGX Spark. The real-model acceptance suites of the three instruments pass on both machines.

### Control from Any Window

One session owns the state. Each window is a remote of that session, and this holds for the app window and for each browser page. A window draws what the session publishes, and it sends commands. Each question to the model is one for the session. A person who needs a separate question starts a second session, and many independent sessions give the scale.

Each window has a Follow switch. With Follow on, the window shows the view of the session, which is its instrument, its step and its selections. With Follow off, the window keeps its own instrument, its own step in the history and its own selections. It then reads results that the session has. A window also keeps its size, its scroll position, its panel arrangement, its connection and its input in progress.

Two rules are the test of this entry. What a window looks at is its own, and it is a read of data that the session has. What a person does to the model is a command of the session, and each window shows its result. The evaluation takes its pace from the session and never from a display. Thus the session evaluates and publishes while no window is visible, and a window that looks at another part adds no evaluation.

Today Caliper App opens its instrument in a browser window, and the C++ runtime of the app, compiled to WebAssembly, draws the page with WebGPU. That window has the tab row and the status bar of the app window, and it shows the instrument of the app window. A press on a tab opens the instrument in both windows, and each window can answer the question about unsaved changes. The browser window sends its picks, its cursor changes and its control states to the session. It starts no evaluation of the model, and it draws the results that the app window computed. These include the results for its own controls and the results from before it opened. A person can draw on the pad of Stroke Evidence in both windows, and both show the same drawing and the same answer. The page bar of both windows has Run, Stop and Run Again. A run start from the browser window shows a card in both windows, and the person answers it in one of them. This entry adds the rest of the commands, the events, the approval cards and the side chat to the browser window. It also adds the Follow switch, because today each window shows the instrument, the step and the selections of the session. The browser keeps its session after a reload. Run control means start, stop, pause, resume, step, hold and scrub in both windows. On Linux, Caliper App opens the browser window as it does on the Mac.

- **A Person Can.** A person pauses, steps, changes a parameter and chats from the browser window or the app window, and each window shows the result. A person turns Follow off in a window and looks at another instrument, another step or another selection of the same session.
- **Source.** User walk, step 4.
- **Done When.** The project owner controls the run from the browser only, and the app follows. With Follow off, the browser window keeps its own instrument and its own step while the app window asks the model. The check holds on the Mac and on the DGX Spark.
- **Pull Requests.** The first three items let a person ask the model each question of the MNIST demo from the browser page. They come first.
    1. **Page as a Remote.** The page of the person shows the instrument of the session with the bars and the tab row of the app window. A press on a tab or on a control is a command, and each window shows the result. The page shows each stored result of an instrument, also when it opens after the evaluation. A pass of a window that gets no image from its display takes the tick of the session. A test proves that such a pass still runs a command and publishes.
    2. **Pen From the Page.** The drawing of Stroke Evidence is a part of the frame, and a stroke is a command of the person. The page draws, and both windows show the same drawing and the same answer.
    3. **Run Start and Stop From the Page.** Run and Run Again start the run from the page, and the approval card of that start shows in the page. Stop stands where Run is, in both windows.
    4. **Follow Switch and Own View.** With Follow off, a window keeps its own instrument, its own step in the history and its own selections. Follow on returns it to the view of the session. A blueprint names each state that belongs to the view of a window, and each other state is one for the session. A control that makes the model evaluate, the pen and the run controls are commands of the session in each window. A browser page gets the switch first, and the app window gets it after that. A test turns Follow off in one of two windows. It proves that the other window keeps its view and that the model evaluates as often as with one window.
    5. **Session After a Reload.** A reload of the page keeps its session, and a page spec reloads the page and then presses a control.
    6. **Page Bar Buttons and Text Entry.** Each button of the page bar that changes the session is a command from both windows. A name that a person enters in the page, such as the name of a new instrument, is a command with its text.
    7. **Approval Cards and Side Chat.** Each approval card shows in both windows, and a decision in one window closes it in the other. The side chat works in the browser window.
    8. **Browser Window on Linux.** Caliper App on Linux opens the browser window, and the check of this entry runs on the DGX Spark.

### One Name per Concept

Each concept gets one name in the code, the commands, the formats, the docs and the interface. Workspace replaces project, and session means only the state of one open workspace. The terms panel, view, piece, program, entity and primitive overlap, and they become fewer concepts. Blueprint format 5 comes with a reader for format 4. The names registry, `registry/names.toml`, defines each term and each retired word. Older names such as project and widget remain in files and types, and `python tools/registry.py --retired-uses` lists each file that still uses a retired word.

Each MNIST piece keeps one version in the tree, and the demo blueprints pin that version. Blueprint format 5 comes later, and its script converts these blueprints. Test names state behaviors in the words of the [Glossary](../reference/glossary.md). A jscpd run on 19 December 2026 found 37,600 repeated lines. About 29,000 of them were in the numbered copies of the MNIST pieces, and the tree no longer holds these copies.

The pull requests of this entry have two groups. The first group comes before Watch, and it holds the names that Watch and Control from Any Window need and the single version of each piece. The second group comes after Control from Any Window, and it holds the wide renames and the repeated-code scan.

Watch and Control from Any Window give a person something to use, and they do not depend on the wide renames. The wide renames, such as Code Identifiers, Wire Names and Blueprint Format 5, touch most files and stop other merges while they run. Thus they come where they block the least work.

- **A Person Can.** A person meets the same word for workspace, instrument and run in Caliper App, Caliper Web, Caliper CLI and the docs.
- **Source.** Architecture properties 5 and 9.
- **Done When.** Workspace, instrument and run have one meaning in the app, the browser, the CLI help and the docs. The scan for retired words passes in CI and covers tests. Each piece folder holds one version. jscpd runs over product code and tests in CI and lists each new repeated block in its pull request. Each repeated block that the scan finds on `main` is in one shared place or has a stated reason to stay.
- **Pull Requests.** Items 1 to 3 are the first group, and items 4 to 10 are the second group.
    1. **Vocabulary in the Registry.** `registry/names.toml` gets each decided term and each retired word, and `registry.py` generates the Terms table of the [Glossary](../reference/glossary.md). The scan covers tests and compares the number of uses of each retired word with the base commit. A move passes, and a new use fails.
    2. **One Version per Piece.** Each MNIST piece keeps its newest version, and the demo blueprints pin that version. A search first shows that no blueprint, test or document binds an older version.
    3. **Command Names.** The command table takes the new names, and the generated surfaces follow in the same pull request.
    4. **Blueprint Format 5.** The format, its schema and the reader for format 4 arrive. A script converts the blueprints of the repository. Every format 4 file of the repository and a copy of a real saved workspace open with no hash error.
    5. **Wire Names.** The wire version steps once for the renamed messages, and the codec tests pass in C++, Python and TypeScript.
    6. **Public Call Names.** Caliper Py, Caliper C++, the C headers and Caliper JS take the new names. A CI check compares the public names of each public Python module with its `__all__`.
    7. **User Data.** The recent list, the manifest kind, the permission rules and the environment variables take the new names. An app-data folder of the current release opens with its recent list and its rules.
    8. **Code Identifiers.** A script renames the types and functions. Merges stop from the last script run to the merge, and a second script run on the base gives the same tree.
    9. **Interface Text, Docs and Test Names.** The interface strings, the docs and the test names take the words of the Glossary, and each retired word loses its last use. The registry then forbids every use of that word.
    10. **Repeated-Code Scan.** jscpd runs in CI over product code and tests and lists each new repeated block in its pull request, with no numeric threshold. The repeated blocks that remain after One Version per Piece get one shared place each, or a stated reason to stay.

### Ask and Approve

A person asks the agent in the side chat for a new instrument on the running model, and the agent builds it. Its approval card stays open until a person decides it, in the app or in the browser. The side chat checks an agent edit of a blueprint before the person answers its permission request. An instrument launch from an origin under review waits on its own approval card. When a person accepts a preview, the app compares the edit count and a text digest, and it refuses a changed preview. Today agents build instruments in the side chat and through Caliper MCP, but approval cards close after a wait.

- **A Person Can.** A person asks the agent for a new instrument on the running model. The person approves its card in the app or the browser at any later time and sees the instrument with live data. Nothing expires.
- **Source.** User walk, step 3.
- **Done When.** The project owner asks for an instrument on the real MNIST run and approves it later from the browser. The instrument then shows live data in both windows. The check holds on the Mac and on the DGX Spark, with the request once from the app and once from the browser.

### Keep and Reuse

This entry has two parts: the saved instruments and the run store.

Most of the first part exists. A person saves and edits an instrument, opens a built-in instrument as a saved copy, and keeps the undo history across restarts ([Saved Instruments](../builder/saved-instruments.md)). This entry checks the same path for an instrument that the agent built, and it adds save and open to the browser window. Caliper App on Linux gets the folder chooser and the file manager actions that the Mac has.

The second part is the run store. Recorded outputs and asked answers are one store, and an instrument reads both in one way. Memory holds one model. The weights of earlier steps are on disk as checkpoints, and a checkpoint loads into the model only while the run is paused or finished. A scrub to a step with weights shows its stored answers at once, and a new question runs on the loaded checkpoint. An answer stays in the store when the weights of its step are thinned.

The base of the run store exists (read on 24 December 2026). Caliper App keeps the recent values of each source in its memory. For an evaluation it keeps the newest answer, and more steps when the source asks for them ([Time Cursor](../builder/time-cursor.md#step-history)). That history holds the values that a script publishes, and no model state that can load. A run that the app starts saves checkpoints to disk. Each checkpoint holds the model state, the optimizer state, the step and the parameter values. A script loads a checkpoint before its first step ([Managed Runs](../agents/managed-runs.md#finished-runs)). Three limits bound these checkpoints today: 1 percent of the run time, a count of 32, and 2 percent of the RAM. None of the three has a named reference. Nothing loads weights into a process that already ran a step.

A new run from a checkpoint is outside this entry. The runner and the script side have it, and `run.fork` refuses each call ([Managed Runs](../agents/managed-runs.md#fork)). It stays with the later trajectory Run History.

- **A Person Can.** A person saves the instrument that the agent built, from Caliper App or from Caliper Web, closes Caliper, and opens the instrument on a new run. A person pauses a run, scrubs to an earlier step with weights, and asks the model of that step a question.
- **Source.** User walk, step 5.
- **Done When.** The project owner saves the agent instrument from the browser, opens it on a new MNIST run, and sees live data in both windows. The project owner pauses an MNIST run, scrubs to an earlier step with weights, and asks a new question there. A later scrub to that step shows the stored answer, and the run then continues from its newest step. The checks hold on the Mac and on the DGX Spark.
- **Pull Requests.** The run store depends on its first item, thus no other item of the store starts before that proof.
    1. **Weight Swap Proof.** On the MNIST demo, a paused run loads the weights of a kept checkpoint, answers a question, and loads its newest weights again. A test compares that answer with the answer of a process that started from the same checkpoint. It also proves that the run continues with its newest weights.
    2. **One Store.** A recorded output and an asked answer have one key: the run, the step, the question and the seed. An instrument reads both with one call, and a test reads an answer after the weights of its step are gone.
    3. **Checkpoint Interval.** The person or the script chooses the interval between two checkpoints by the size of the model, and this page sets no number. The three present limits of `main` have no reference, and the work of this entry decides them. The Trainer of Hugging Face Transformers, the checkpoint callback of PyTorch Lightning and the artifacts of Weights & Biases bound checkpoints by none of these three measures (read on 24 December 2026).
    4. **Checkpoint Pin.** A person pins a checkpoint, and no thinning removes a pinned checkpoint.
    5. **Step Bar With Weights.** The step bar marks the steps that have outputs and the steps that have weights. A scrub to a step with weights loads them while the run is paused or finished.
    6. **Stored Samples of a Generative Model.** A fixed set of prompts and seeds gives stored samples at each checkpoint, and a scrub shows them with no new run of the model.

### Remote Run

Today a training script on a Linux machine with CUDA streams to a Mac over an SSH tunnel. Caliper App and Caliper Web show the live run ([Network Streaming](../python/network-streaming.md)). This entry adds session containers. A session container runs one headless Caliper session on Linux, draws offscreen with Vulkan, and needs no display. The session runs with no window object. Today the window class of the app owns the pass of a session, which applies the commands, reads the live data, evaluates and publishes. This entry moves that pass into a session host of the runtime layer, and Caliper App and a session container use the same host. Each container has its own memory limit, data volume, port and token, and a memory measurement sets how many sessions one DGX Spark holds. A review of the stream security comes before the first session container.

- **A Person Can.** A person takes the whole walk while the model trains on a DGX Spark. The person uses the app over an SSH tunnel or a browser against a session container.
- **Source.** User walk, step 6.
- **Done When.** Two session containers run at once, one with MNIST and one with Gemma 2 2B, and a stop of one does not disturb the other.

### Open a Running Model

Today a one-command install places Caliper App on Apple Silicon macOS, and a Linux machine with CUDA runs the producer of a session ([Installation](../introduction/installation.md)). This entry makes one release for Mac and Linux. Caliper builds, tests and ships on Linux on arm64, with a Caliper Py wheel. The release has no Linux build for x64. A local live session on Linux arm64 uses POSIX shared memory.

- **A Person Can.** A person installs Caliper on a clean Mac or a clean Linux machine with one command, opens the MNIST demo, and attaches a PyTorch script.
- **Source.** User walk, step 1.
- **Done When.** The Beta release installs on a clean account on a Mac and on a Linux machine, and it reaches live instruments with no source build.

## Later Trajectories

A later trajectory gets entries when the trajectory before it ends. The later trajectories follow in this order:

1. **Language Model Bench.** The same walk runs on language models from Hugging Face model folders.
2. **Hosted Sessions.** Sign-in and a relay let a person outside the local network use a session.
3. **Run History.** A person records a run, scrubs through it, and restarts it from a checkpoint.

## Outside the Plan

This work has no entry and no trajectory:

- Windows work beyond the current core build in CI.
- A Linux release for x64. The real-model gate needs a machine with a GPU, and the project has no such x64 Linux machine.
- Sharing and marketplace features.
- Any idea with no line in the user walk. Such an idea is a GitHub issue.
