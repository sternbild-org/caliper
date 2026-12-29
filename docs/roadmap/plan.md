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
- **Mac and Linux.** From the close of [Watch](#watch), an item is done only when it works on the Mac and on Linux. A test of a behavior runs on both systems, or its difference stands in the declared list of system differences. A new gap between the two systems is a bug. The Done When of each later entry follows this rule.
- **Gate and demo.** [Testing](../development/testing.md#local-real-model-gate) says when the real-model suites run on `main` and which pull requests of an entry run them. Each entry ends with a demo that the project owner judges.

## Current Trajectory

The current trajectory is MNIST Bench on Mac and Linux. It takes steps 1, 2, 4 and 6 to 9 of the [user walk](direction.md#user-walk) to a feature set that works on the MNIST demo, in Caliper App and Caliper Web, on Mac and Linux. Its end is the Beta. One Reference, Ordered Layers, Enforced Boundaries, One Place per Fact, One Command Path, Standard Formats and Tools and One Name per Concept come from the architecture properties. The other seven entries take the steps of the walk on that structure. Steps 3 and 5 belong to the later trajectory [Research Flow](#later-trajectories).

Two rules set the reach of the walk entries:

- **Machines.** The Done When of each walk entry holds on a Mac with Apple Silicon and on a DGX Spark, a Linux machine on arm64 with CUDA. Caliper App runs on both machines.
- **Browser.** Caliper Web does steps 2, 4 and 6 to 9 of the user walk, with the same commands and the same state as Caliper App. Three parts stay in Caliper App only: the start of a session on the own machine (install, open of a model or a workspace from disk, attach), the [Builder Pane](../builder/builder-pane.md) with the [Node Editor](../builder/node-editor.md), and the settings.

The table is the full list of the entries in the order of the work, with the state of each entry. The later trajectories Research Flow and General 3D Scene follow in this order. Most entries run one after the other, and the Runs Beside column names the entries that run side by side. One Name per Concept has two groups of pull requests, and its row has the place of the second group.

<!-- by hand: The plan records the state of work, dependencies and estimates for each entry in the current trajectory. -->
| # | Entry | Status | Needs First | Runs Beside | Estimate |
|---|---|---|---|---|---|
| 1 | [One Reference](#one-reference) | Done, 20 December 2026 | Nothing | | 1 week |
| 2 | [Ordered Layers](#ordered-layers) | Done, 24 December 2026 | One Reference | | 2 weeks |
| 3 | [Enforced Boundaries](#enforced-boundaries) | In progress | Ordered Layers | One Command Path | 7 weeks |
| 4 | [One Place per Fact](#one-place-per-fact) | In progress | One Reference | The rest of Enforced Boundaries, One Command Path | No estimate before its first item lands. |
| 5 | [One Command Path](#one-command-path) | In progress | Enforced Boundaries. The work starts after the split of the main application file. | The rest of Enforced Boundaries | 5 weeks |
| 6 | [Standard Formats and Tools](#standard-formats-and-tools) | Not started | One Place per Fact. Of One Command Path, the items Generated Command Surfaces, Registered Limits, Errors to the Caller and Checked Input. | Watch, Show to an Audience, Control from Any Window | No estimate before its inventory lands. |
| 7 | [Watch](#watch) | In progress | One Command Path and the first group of One Name per Concept | Control from Any Window | 5 weeks |
| 8 | [Show to an Audience](#show-to-an-audience) | Not started | Watch | Control from Any Window | 5 weeks |
| 9 | [Control from Any Window](#control-from-any-window) | In progress | One Command Path and the first group of One Name per Concept. The Follow switch of the app window and the Collaborate level need Show to an Audience. | Watch, Show to an Audience, One Name per Concept | 3 weeks |
| 10 | [Remote Run](#remote-run) | Not started | Show to an Audience and Control from Any Window | One Name per Concept | 2 weeks |
| 11 | [Run History](#run-history) | Not started | Show to an Audience and Remote Run | One Name per Concept | 2 weeks |
| 12 | [Hosted Sessions](#hosted-sessions) | Not started | Remote Run and Run History | One Name per Concept | 2 weeks |
| 13 | [One Name per Concept](#one-name-per-concept) | In progress | One Command Path. The second group starts with Control from Any Window. | The entries from Control from Any Window to Hosted Sessions | 3 weeks |
| 14 | [Open a Running Model](#open-a-running-model) | In progress | All other entries | | 1 week |

Each value in the Estimate column is an estimate, not a date. Ordered Layers, Enforced Boundaries and One Command Path take 14 weeks in sequence, and about 13 weeks with the overlap (estimate). One Reference and the first group of One Name per Concept take 2 weeks. The seven entries of the walk take 20 weeks in sequence, and about 19 weeks with the overlap (estimate). Thus the trajectory takes about 34 weeks from the start (estimate). One Place per Fact runs beside these entries, and it has no estimate yet. Standard Formats and Tools has no estimate before its inventory.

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

[Source File Structure](../development/source-file-structure.md) states what one file is. A file holds one component, such as a type with its operations, an interface, an algorithm, a table or a script library. The main application file went first, because it combined independent areas, such as workspace selection and the live session. These areas now have separate files in `src/app/application/`. A count on 19 December 2026 found 28 product files and 23 test files with more than 2,000 lines. This count sets no limit and has no effect on the split list.

GPU code for one vendor moves behind the device adapter interface of [System Architecture](../development/system-architecture.md#device-adapters). The live client, the producer, the renderer and Caliper Py use the Metal and CUDA adapters for tensor memory. The public header `sdk/instrument/include/caliper/adapters/exportable_pool.hpp` still makes its own CUDA memory calls. The [platform check](../development/ci.md#source-boundaries) identifies shared files with conditions on an OS or a GPU. Each condition moves into a platform file, a backend file or an adapter folder.

Each module gets one test target, and the shared test executable `caliper_tests` goes. A coverage run over the full suite and the real-model acceptance lists the functions that never run. Each of these functions goes, or it gets a named reason to stay.

- **A Person Can.** A contributor sees a change with a wrong include, import or link fail in CI before a review. A contributor adds a GPU with one adapter folder and one registry row, and edits no shared file.
- **Source.** Architecture properties 3, 8 and 9.
- **Done When.** A change with a wrong include fails CI, and the boundary checks pass on every test target. Each row of the product part of the split list is on `main` with its test file. For each row, a lookup of its state finds no writer outside the component. The comment at the top of each new header, or the docstring of each new Python module, states one purpose. The headless builder builds and passes its tests with no window. The unit suites run under the sanitizers on Linux, and the Mac sanitizer job covers the Mac platform files and the Metal backend. The three unused-code checks of [Code Conventions](../development/code-conventions.md#file-shape-unused-code-and-repeated-code) run in CI and pass. The platform check runs in CI and finds no OS or GPU conditions in shared code on `main`. The device adapter suite passes for the `metal` and `host` adapters in CI and for the `cuda` adapter on the DGX Spark. A test adapter that exists only in the tests folder registers and passes the suite with no edit to a shared file.
- **Pull Requests.**
    1. **Application File Split.** A script splits `src/app/main.cpp` into a class header and a small set of source files by area. For example, one file holds the workspace methods and another holds the live session methods. The frame order stays the same, and a second script run on the base gives the same tree.
    2. **Boundary Checks.** Each layer folder gets a `DEPS` file, and `checkdeps`, `import-linter`, the ESLint rule and the platform condition check run in CI. The platform check covers OS and GPU conditions outside platform folders, device adapter folders and graphics backend files. The checks have no exceptions and no comparison with a base commit.
    3. **Upward Include Removal.** `core` gets an interface for the Luau checks that `runtime` implements, and the copy counters of Caliper Py go through the embed C interface. One pull request holds one fix.
    4. **Mutual Module Pairs.** Done. No two modules in the same layer include each other. `checkdeps` enforces the directions in [Module Dependencies](../development/system-architecture.md#module-dependencies) for product code and module tests.
    5. **Narrow Targets and Module Test Targets.** Each layer target links only the layers below it, and each module gets its own test target. The work goes from the lowest layer up, with one pull request per layer. A CI job builds and tests `protocol`, `compute` and `sdk/` with no other layer. The last pull request removes `caliper_tests`.
    6. **Device Adapter Interface.** `compute` gets the `DeviceAdapter` interface, the registry, the registry file registry/devices.toml with its generated kind tables, the `host` adapter and the conformance suite. The interface sits below the public `CaliperTensor` and its `CaliperDeviceKind`, which keep their form. The neutral description of external memory moves below the graphics layer, and the snapshot of a live view carries it in place of a Metal buffer. An inventory in this pull request lists each call that differs by vendor and the interface part that takes it.
    7. **Metal and CUDA Adapters.** The Metal memory code and the CUDA memory code move into the adapter folders `src/compute/device/<name>/` named metal and cuda, with one adapter per pull request. The sources are the device queries, the live client, the tensor bridge, the producer, the CUDA driver table, the CUDA storage and pool, the CUDA kernels and the Vulkan slot import. The tensor bridge, the live client and the producer select an adapter by the device kind, with no condition. The memory budget of `protocol` takes its device figure as a value. Thus `protocol` includes no GPU header. The live views draw the same pixels, and the copy counters of the real-model acceptance stay the same.
    8. **Device Kinds in Caliper Py.** One Python module maps a tensor to its device kind through the DLPack protocol and asks the native registry for the capabilities. The other modules of Caliper Py and Caliper C++ name no device kind, and a lint rule holds this.
    9. **GPU Programs as CUDA Kernels.** On Linux with CUDA, a GPU program runs as a CUDA kernel in the CUDA context of the script. The WGSL library writes the CUDA text of each program, the adapter compiles it at run time, and the kernel reads each tensor at its own address with no copy. The Vulkan pool of the producer and the hand copies of the MNIST example go. The work has two pull requests: the CUDA output of the WGSL library with its test in host form, and then the kernels part of the CUDA adapter with the producer on it. The piece path, GPU programs and instrument building acceptance suites pass on Linux with CUDA, and a training with a program in each step gives the same weights, bit for bit, as the same training without a program.
    10. **Platform Conditions.** Done. Each shared file loses its conditions on an OS. The code for one OS moves to a file with the OS in its name in a platform folder, and CMake selects the file. One pull request holds one module, and these pull requests run side by side.
    11. **File Splits.** Each component of the [file split list](#file-split-list) gets its own files and its own test file, as [Source File Structure](../development/source-file-structure.md) states. Three facts prove a row. The test of the component passes, the tests that exist keep their results, and a lookup of its state finds no writer outside the component. The comment at the top of each new header states the purpose of its component in one sentence. In a Python module, the docstring states it. The input under Deferred is outside this item.

        The work in one input has a fixed order. First, the components move that own their state already or have no state. Then each set of fields with more than one writer becomes a type with operations, and its component moves. Last, the center that remains divides over the new types. No commit moves a function to another file while the function still writes the fields of its former class.

        One commit moves one component or gives one state its owner. No commit changes behavior, except where a row states the change and its test. A move also changes each path that names the file, such as a path in a registry file, a CMake file or a reference page. These changes are in the same pull request.

        The split of a file starts when no branch that waits changes that file. Thus the inputs with no such branch start now. The Luau text of `ui_host_modules.cpp`, `ui_defs.h` and `ui_audio_defs.h` went first, as the worked example of Source File Structure. It is in `.luau` files now, and `test_ui_host_modules.cpp` runs the strict check of a piece on each file. The input `ui_vector.cpp` was the first one with an owner change, and its pull request brought the thread role helper. The read of an input can start before its split, because a read and its rows change no product file.

        On 28 December 2026 the list has 51 inputs. Twelve inputs are done, 23 have a component table, 11 wait for a read and five stay whole. The component tables hold 235 rows.

        Source File Structure names only tools that exist on `main`. These changes bring the other tools, and each change adds its tool to that page:

        - **Thread Role.** The helper exists in `src/protocol/base/thread_role.h`. It binds an object to the thread of its first call. In the Clang builds, Clang Thread Safety Analysis checks at compile time that the caller holds the role, and the helper refuses a later call from another thread at run time. The vector surface is its first owner. A surface runs on the frame thread or on a worker.
        - **Include Check.** A style file in `tools/` lets clang-format sort the include lines and change no other line. The check reads each added file from its first day. It reads all other files after one commit that sorts their includes, and that commit lands when no branch waits.
        - **Include Rules of clang-tidy.** A run on `main` measures the findings of `misc-include-cleaner`, `misc-header-include-cycle`, `google-build-namespaces` and `misc-use-internal-linkage`. The four checks run in CI after that measurement.
        - **Import Rules of Ruff.** The first Python row adds the import rules of Ruff. They also read each added file first, and all other files after one sort commit.

    12. **Python and Web Boundaries.** The import cycle between `caliper` and `caliper.interp` goes. `web/src` splits, and its public part, Caliper JS, moves into `sdk/`.
    13. **Tools Folders.** Each file in `tools/` sits in a purpose folder, with no loose file at the root of `tools/`. [Module Map](../development/module-map.md#caliper-py-interpretability-and-tools) lists these folders. `tools/docs/check_doc_references.py` checks each tool path in the docs, and the suites in `tests/commands/tools/` test the scripts in CI.
    14. **Workflow and Build Values.** Done. Each number, condition and option in the workflows, the composite actions, the CMake presets and the tools gets its reason beside it, or it goes. Examples are cache sizes, worker counts, path filters and runner versions. One pull request covers the full set because each separate review requires a complete hosted run and a merge queue run. Separate commits group the workflows and tools. The pull request lists the removed values and the reasons for the other values. Hosted checks verify the result.
    15. **Sanitizers on Linux.** The unit suites of the headless layers run under ASan and TSan on Linux runners, and the required checks `asan` and `tsan` include their results. The Mac sanitizer job keeps the Mac platform files and the Metal backend.
    16. **Reach of Checks.** Done. The [preset table](../development/ci.md#preset-selection) and [test table](../development/testing.md#ctest-selection) use the bound tables tool. The Docs check rejects a missing row. The Build report checks the jobs and local gates of each platform. The site check resolves local links across both published trees. The [external link check](../development/ci.md#documentation-checks) runs locally. Each new preset, test or link needs a check.
        The required `linux` check runs the same Caliper Py tests as `macos-release`. A failure in either pytest call fails the job.
    17. **Unused Code.** Vulture, knip and the CMake membership check run in CI. A coverage run over the full suite and the real-model acceptance, on the Mac and on Linux, lists the functions that never run. A function goes only when the run of each platform that compiles it shows it unused. Each other function on the list gets a named reason to stay.
    18. **Checks with No Exceptions.** Done. The platform condition check rejects every OS or GPU condition in shared code. The include check applies the rules to the file that each include names. The [Migration State](../development/system-architecture.md#migration-state) section states the result.

#### File Split List

Each row of a component table names one component of an input file. [Source File Structure](../development/source-file-structure.md) states what a component is. A row exists only after a full read of its input. The file names are proposals of that read. A split pull request can change a name, and it then changes the row.

The column Files gives the root name of the files. For example, `ui_affine` means the header `ui_affine.h`, the source file `ui_affine.cpp` and the test file `test_ui_affine.cpp`. A row gives the full names where the files differ from this form. New files go into the folder of the input, and new tests go into the test folder of its module.

The column State It Owns gives the state after the work of the row. The column Step has one of three words:

- **Move.** Only this component writes its state, or it has no state. One commit moves the component. A value that the component only reads becomes an argument.
- **Owner First.** Other code also writes the state, or the component writes the state of another row. One commit turns the state into a type with operations, and a later commit moves the component.
- **Center.** This component remains after the other rows. It keeps the input file or gets a file with its own name.

The rows of a table stand in the order of the work. A component that uses the component of another row follows that row. A row that waits for another item does not stop a later row that does not use it.

##### Done

The split of these inputs is complete. Each component of `ui_vector.cpp` and `loop.py` has a test file with its name. The test `test_ui_host_modules.cpp` checks the embedded Luau text. The tests of the other inputs use the same fixtures as before.

<!-- by hand: The file split list records completed work and names the files that each split produced. -->
| Input | Files Now |
|---|---|
| `src/runtime/interface_engine/ui_vm.h` | `ui_vm.h`, `ui_frame.h`, `ui_backend.h` |
| `src/cli/cli.h` | `cli.h`, `cli.cpp` |
| `src/compute/producer/producer_runtime.inc` | `producer_runtime.inc`, `producer_declarations.inc` |
| `sdk/cpp/include/caliper/torch.hpp` | `torch.hpp`, `detail/torch_tensor.hpp` |
| `sdk/python/caliper/_dataview.py` | `_dataview.py`, `_dataview_request.py` |
| `sdk/python/caliper/interp/_backend.py` | `_backend.py`, `_features.py` |
| `sdk/python/caliper/interp/_index.py` | `_index.py`, `_index_build.py` |
| `src/runtime/interface_engine/ui_host_modules.cpp` | `ui_host_modules.cpp`, `ui_host_modules_internal.h` and the six Luau modules in `host_modules/` |
| `src/runtime/interface_engine/ui_defs.h` | `ui_defs.h`, `ui_defs.d.luau` |
| `src/runtime/interface_engine/ui_audio_defs.h` | `ui_audio_defs.h`, `ui_audio_defs.d.luau` |
| `src/runtime/interface_engine/ui_vector.cpp` | `ui_plane_geometry`, `ui_affine`, `ui_triangulation`, `ui_vector_path.h`, `ui_vector_hit`, `ui_vector_batch`, `ui_tessellation`, `ui_vector` |
| `sdk/python/caliper/agent/loop.py` | `_context_estimate.py`, `_provider_errors.py`, `_turn_history.py`, `_turn_usage.py`, `_session_state.py`, `_request_context.py`, `_pane_events.py`, `_model_request.py`, `_tool_result.py`, `_tool_review.py`, `_inline_turn.py`, `_agent_graph.py`, `loop.py` |

The read of `ui_vector.cpp` named seven components. One of them, the draw list cursor, had no user in the product, and its pull request removed it. The split has two more files. `ui_plane_geometry` holds the operations on points that six components use. `ui_vector_path.h` holds the types of a path that the hit tests, the tessellation and the surface share. A name with no suffix means a header, a source file and a test file.

##### Components

The mark (done) identifies a complete row. The word Any in the column Thread means that calls from different threads share no state. The word Caller means the thread that calls the component.

The first six inputs are in the runtime layer, in the module `interface_engine`. The word Piece means the thread that draws the piece. It is the frame thread, or a worker when the piece draws in live mode.

**ImGui Graphics**

<!-- by hand: The full source read identifies the components, their owners and their order. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Plot Point Decoding | `ui_point_source` (done) | None | Any | Move |
| Theme Values | `ui_theme_values` (done) | None | Any | Move |
| 3-D Point Plot | `ui_imgui_plot3d` (done) | Plot context and presses | Piece | Owner First |
| Open Draw Surface | `ui_draw_surface` (done) | Vector surface, its kind, saved hit, canvas input and two mode flags | Piece | Owner First |
| Plot | `ui_imgui_plot` (done) | Open plot, its style, pan flags and saved input map. The row ends two copies of the pick report. | Piece | Owner First |
| Canvas | `ui_imgui_canvas` (done) | Canvas rectangles and image count | Piece | Owner First |
| Scene Viewport | `ui_imgui_scene` (done) | Open scene, its rectangles, fallback camera and staged bytes | Piece | Owner First |
| ImGui Backend | `ui_imgui_internal.h`, `ui_imgui.cpp`, `test_ui_imgui.cpp` (done) | Last mark pick | Piece | Move |

The graphics and widget components share one backend. The member functions of `ImGuiUiBackend` are in `src/runtime/interface_engine/ui_imgui.cpp`.

**ImGui Widgets**

<!-- by hand: The full source read identifies the components, their owners and their order. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Flow Layout | `ui_imgui_flow` (done) | Open rows and columns, and the mark for the same line. The row ends the copies of the column and group functions. | Piece | Owner First |
| Text Regions | `ui_text_regions` (done) | Region serial, open regions and scroll depths | Piece | Owner First |
| Field Row | `ui_imgui_field_row` (done) | Open field rows and the last field item. The row ends two copies of the column text. | Piece | Owner First |
| Sliders and Range | `ui_imgui_sliders` (done) | None. Field Row owns the last field item. The sliders share one body. | Piece | Owner First |
| Value Controls | `ui_imgui_controls` (done) | None | Piece | Move |
| Area Layout | `ui_imgui_area` (done) | Open areas, their order, their children and their links. | Piece | Owner First |
| Table | `ui_imgui_table` (done) | Open tables and their depth. | Piece | Owner First |
| Image Widgets | `ui_imgui_images` (done) | None. The row ends two copies of the image button. | Piece | Move |

Field Row, Sliders and Range, Area Layout and Table use Flow Layout, directly or through another component.

**`src/runtime/interface_engine/ui_imgui.cpp`**

<!-- by hand: The full source read identifies the components, their owners and their order. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Source Image Conversion | `ui_source_image_rgba` (done) | None | Any | Move |
| ImGui Look | `ui_imgui_look` (done) | None | Caller | Move |
| ImGui Pointer Input | `ui_imgui_pointer` (done) | None | Piece | Move |
| Piece Context Scope | `ui_piece_context_scope` (done) | Saved ImGui, ImPlot and ImPlot3D bindings | Caller | Move |
| Panel Loading Model | `ui_panel_loading` (done) | Panel progress, stage identity, first stage time and last frame | Frame | Owner First |
| Panel Status View | `ui_panel_status` (done) | None. The view returns the status to the panel. | Frame | Owner First |
| Foreign Review Card | `ui_foreign_review_card` | None. The card returns the approval and its widget record to the panel. | Frame | Owner First |
| Browser Panel Control | `ui_browser_panel_control` (done) | Last control rectangle and its display frame | Frame | Owner First |
| Image Texture Pool | `ui_image_texture_pool` (done) | Image records, texture pins, source leases, bank, byte count and retirement queue | Frame | Owner First |
| Piece Body | `ui_piece_body` (done) | Window loan, vertex spans, span start and byte count | Piece | Owner First |
| Text Layout Report | `ui_text_layout` (done) | Text rectangles and clip regions for one draw | Piece | Owner First |
| ImGui Key Marks | `ui_imgui_key_marks` (done) | Last mark pick, key-space loan and mask transaction | Piece | Owner First |
| Image Widgets | `ui_imgui_images` (done) | None. The row ends two copies of the image button. | Piece | Move |
| ImGui Backend | `ui_imgui.h`, `ui_imgui_internal.h`, `ui_imgui.cpp`, `test_ui_imgui.cpp` (done) | Backend bindings, disabled style stack, widget records and frame byte accounting | Piece | Owner First |
| Piece Frame | `ui_piece_frame` (done) | Private frame input, source loans, backend lifetime and recovery state | Frame | Owner First |
| Panel Publication | `ui_panel_publication` | Shown and candidate frames, their inputs and effects, staged scans and frame count | Frame | Owner First |
| Panel Host | `ui_panel_host` | Piece identity and status, provider loan, input router, VM, contexts and browser continuation | Frame | Center |

The split follows Platform Conditions. Flow Layout decides when text wraps and tracks whether a row has an item. The sliders call `UiSliderEdits::draw_track` to store edits. Plot reads and writes separate histories for the destination context and the native worker.

This input shares Image Widgets with ImGui Widgets. RGBA images and source images use the same button. The backend opens the draw surface for Plot and Scene Viewport.

ImGui Backend remains the center of the class. It records the last mark pick for plots, canvas marks and canvas images. The split gives ImGui Key Marks ownership of that pick. The backend sets and restores the panel bounds that Area Layout returns. Its step is Owner First because the backend adds widget records to a list that the frame clears or takes. The backend counts the bytes for each draw.

Piece Frame uses the backend and gives its result to Panel Publication. For a linked frame, `Placement::commit` now writes the frame count through a pointer. Panel Publication takes this write after promotion and before the page applies the result. Panel Host moves last. Its public declarations go to `ui_panel_host.h`, and `UiSceneProvider` stays in `ui_imgui.h`.

**`src/runtime/interface_engine/ui_vm.cpp`**

<!-- by hand: The review of ui_vm.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Piece Check | `ui_piece_check` (done) | Luau flags and the analysis mutex | Any, guarded | Move |
| Colormaps and Series Colors | `ui_colormap`, and `ui_backend.cpp` for the theme defaults (done) | None. It holds constant tables. | Any | Move |
| Raw Source Decode | `ui_raw_source` (done) | None | Any | Move |
| Pick Values | `ui_pick_value` (done) | None | Any | Move |
| Number Format Checks | `ui_number_format` (done) | None. The row ends two copies of the format check. | Any | Move |
| Image Options and Rasterizer | `ui_image_raster` (done) | None. The row ends two copies of the option parser. | Piece | Move |
| `params` Library | `ui_params_library` (done) | None | Piece | Move |
| Budget Guards | `ui_frame_guard` (done) | Limit flags, frame counters and peaks | Piece | Owner First |
| Luau Value Conversion | `ui_luau_value` (done) | None. It writes a guard counter today. | Piece | Owner First |
| `state` Library | `ui_state_library` (done) | Working states and state writes. It writes a guard counter today. | Piece | Owner First |
| `sources` Library | `ui_sources_library` (done) | None. It writes guard counters today. | Piece | Owner First |
| Pick Writes | `ui_pick_writes` (done) | Working picks, hover runs and pending writes | Piece | Owner First |
| `picks` Library | `ui_picks_library` (done) | None. It writes a guard counter today. | Piece | Owner First |
| `cmd` Library | `ui_cmd_library` (done) | Command queue of the frame. It writes guard flags and counters today. | Piece | Owner First |
| `cursor` Library | `ui_cursor_library` (done) | Cursor of the frame. The row ends a mutable `thread_local` variable at namespace level. | Piece | Owner First |
| UI VM | `ui_vm` (done) | Luau handles, borrowed input and borrowed backend. The row ends two lists that reset each field by hand. | Piece | Center |

The script `tools/docs/generate_piece_reference.py` reads the colormap names from `ui_colormap.cpp`.

**`src/runtime/interface_engine/ui_canvas_library.cpp`**

<!-- by hand: The review of ui_canvas_library.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Checked Script Arguments | `ui_vm_args` (done) | None | Piece | Move |
| Source Table Reader | `ui_source_table` (done) | None | Piece | Move |
| `theme` Library | `ui_theme_library` (done) | None | Piece | Move |
| Canvas Path Recorder | `ui_canvas_path` (done) | Recorded path, its bounds and its coordinate space | Piece | Owner First |
| Draw Scope | `ui_draw_scope` (done) | Open plot, canvas or scene, its hits and its transform depth. The row ends three copies of the hit load. | Piece | Owner First |
| `plot` Library | `ui_plot_library` (done) | None. It writes the draw scope today. | Piece | Owner First |
| `scene` Library | `ui_scene_library` (done) | None. It writes the draw scope and a guard counter today. The row ends two copies of the source options. | Piece | Owner First |
| `canvas` Library | `ui_canvas_library` (done) | None. It includes the gestures. | Piece | Center |

The canvas library is the center of the former `ui_vm_graphics.cpp` input. The scene library uses Budget Guards from the VM.

The graphics and widget libraries share the checks in `ui_vm_args.cpp`. The shared check records the argument name before it reports a nonfinite number. The test for [issue 390](https://github.com/sternbild-org/caliper/issues/390) passes a NaN value to `ui.dummy` and checks that the source list contains `dummy width`.

**`src/runtime/interface_engine/ui_widgets_library.cpp`**

<!-- by hand: The review of ui_widgets_library.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Layout Scopes | `ui_layout_scope` (done) | Depths of tables, tabs, disabled blocks and areas, and the nesting count. The row ends a mutable `thread_local` variable at namespace level. | Piece | Owner First |
| `ui` Library | `ui_widgets_library` (done) | None. It writes the scan request of the frame today. | Piece | Center |

The widget library is the center of the former `ui_vm_widgets.cpp` input. Layout Scopes uses Draw Scope.

**`src/compute/live/discovery.cpp`**

<!-- by hand: The full source read determines the components, their owners and the order of the work. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Run Reclamation | `live_run_reclamation` (done) | One claim on the session folder for each call. It removes the token, socket and record files of a dead session. | Caller | Owner First |
| Live Stream Discovery | `live_stream_discovery` (done) | Host identity and open records for one scan. The owner operation removes stale stream records. | Caller | Owner First |
| Run Discovery | `discovery` (done) | One data root string per thread | Caller | Owner First |

The split follows Platform Conditions. The cleanup operation reads the lock of the token file again under the folder lock before removal. Live Stream Discovery removes stale stream records independently of session cleanup.

The scan for runs stays in `discovery`. Each runtime owner takes the scan result and updates its own vector. The owner of the live error supplies operations to set, clear and read the error, and the C interface uses them.

**`src/compute/live/shared_source.h`**

<!-- by hand: The rows follow the reader's ownership and dependency order. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| View Segment Check | `live_view_segment_check` (done) | None | Any | Move |
| Reader Control | `live_reader_control` (done) | Session and producer identity, control mapping, admission, mode, borrowed stream adapter and heartbeat | Reader | Owner First |
| View Mapping | `live_view_mapping` (done) | View metadata, checked layout, segment mapping, local and shared slot claims and draw counters | Reader | Owner First |
| Shared Source | `shared_source` (done) | Last table generation, mapped views, device handle and borrowed adapter | Reader | Center |

The split follows Platform Conditions. Reader means the frame thread in the embed core or the caller thread in a standalone reader. The open operation stays in `live_run.cpp`. After admission, View Segment Check compares the table entry with the mapped header.

A Linux stream read retains its mapping, claim and admission until destruction, even after the read completes or the source closes. If the drain fails, they remain until process exit. Detach clears the heartbeat of an admitted viewer. The end of the last admission ends the connection, and the producer then clears the claims and the viewer PID.

**`src/runtime/live/ui_scene_host.cpp`**

This input is in the runtime layer, in the module `live`.

<!-- by hand: The review of ui_scene_host.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Source Column Readers | `scene_source_columns` (done) | None | Any | Move |
| Content Digest | `scene_digest` (done) | None | Any | Move |
| Viewport Overlays | `viewport_overlays` (done) | None | Frame | Move |
| Viewport Projection | `viewport_projection` (done) | None | Any | Move |
| Source Texture Cache | `source_texture_cache` (done) | Textures, retired textures, byte budget and colormap pipeline | Frame | Owner First |
| Staged Marks | `staged_marks` (done) | Marks of a viewport with their digests and paths. The row ends two copies of the source digest and the bounds. | Frame | Owner First |
| Viewport Picks | `viewport_picks` (done) | Click pick, hover pick and their requests | Frame | Owner First |
| Key Masks | `viewport_key_masks` (done) | Masks and highlights. The row ends a build switch that changes the fields of a type. | Frame | Owner First |
| Source Snapshot | `scene_source_snapshot` (done) | Sources and feeds of the frame, and the retained sources | Frame | Owner First |
| Scene Host | `ui_scene_host` (done) | Viewports, active viewport and camera drag | Frame | Center |

**`src/runtime/live/live_panel_store.cpp`**

This input is in the runtime layer, in the module `live`. The panel store is the center of the former `live_views.cpp`.

<!-- by hand: The review of live_views.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Panel Grid | `live_panel_grid` (done) | Grid of the panels and the cell of each panel. The row ends a second declaration in `embed_core.h`. | Frame | Move |
| Snapshot Check | `live_snapshot_check` (done) | None | Frame | Move |
| Auto Range | `live_auto_range` (done) | Value range of a panel. The row ends a second copy of the range rule in `live_core.cpp`. | Frame | Owner First |
| Texture Payload | `live_texture_payload` (done) | Texture claim, its source buffers and the GPU work that waits | Frame | Owner First |
| Points Payload | `live_points_payload` (done) | Points of a panel, their imports, their retired buffers and their color range | Frame | Owner First |
| Value Payload | `live_value_payload` (done) | Values of a series or a histogram, and their limits | Frame | Owner First |
| Audio Payload | `live_audio_payload` (done) | Audio samples and their format | Frame | Owner First |
| Panel Link | `live_panel_link` (done) | Link axis, linked items and link version | Frame | Owner First |
| Panel Store | `live_panel_store` (done) | List of the panels, host settings, pause flag, and the identity and counters of each panel | Frame | Center |

The panel store creates and replaces records for the live core and scene views. Each record counts its own updates. The embed interface declares the window operations for both kinds of view. The grid supplies the implementation.

The interface test `tests/interface/test_live_views.cpp` stays whole, because it drives the panels through the public C functions and proves no single component.

**`src/runtime/live/live_views_draw.cpp`**

This input is in the runtime layer, in the module `live`.

<!-- by hand: The review of live_views_draw.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Point Projection and Pick | `live_point_pick` (done) | None | Any | Move |
| Points Box | `live_points_box` (done) | Box of the points and its key | Frame | Move |
| Event Details | `live_panel_events` (done) | Item under the pointer, last hover report and its time. The panels also write them today. | Frame | Owner First |
| Point Selection | `live_point_selection` (done) | Selected points and their version. The row ends the copies of the clear code, two of them in `live_views.cpp`. | Frame | Owner First |
| Panel Gesture | `live_panel_gesture` (done) | Open gesture. The row ends two copies of the lasso step. | Frame | Owner First |
| Panel Chrome | `live_panel_chrome` (done) | Placement and geometry report. The panel store transfers the placement on replacement. Tensor windows and live panels share one tile cursor. | Frame | Owner First |
| Numeric Plots | `live_plots` | Plot buffers, pan, zoom, follow and log switches, draw request, and the step and bin selection | Frame | Owner First |
| Image and Heatmap Panel | `live_images` (done) | Image zoom and cell selection | Frame | Owner First |
| Scene Panel | `live_scene_panel` | Click and hover of the scene. It writes the gesture today. | Frame | Owner First |
| Points Panel | `live_points_panel` (done) | Hover cache, drawn selection, rotation and depth switches, and the requests for a fit and a redraw | Frame | Owner First |
| Panel Dispatch | `live_views_draw`, with a new header (done) | None. The header ends a second declaration in `blueprint_runtime.cpp`. | Frame | Center |

The file `live_panel_store.cpp` also writes the switches and requests of Numeric Plots. These writes become operations of that component. The row Points Panel follows the row Points Payload of `live_views.cpp`, because it loads the drawn selection through that component.

**`src/runtime/live/live_net_source.mm`**

<!-- by hand: The full source read proposes these owners and their order. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Control Values | `live_net_control_decode` (done) | None | Any | Move |
| Selection Mapping | `live_net_selection_map` (done) | None | Any | Move |
| Outbound Requests | `live_net_outbox` (done) | Queue of outgoing requests and shared control and program request ID | Frame enqueues. Network drains. The queue has a lock and the ID is atomic. | Owner First |
| Linked Selections | `live_net_selection_state` (done) | Received selections, their version and the published item axes | Network and Frame, guarded | Owner First |
| Program Mailbox | `live_net_program_mailbox` (done) | Server program flag, attachment epoch, its renewal state and queued program answers | Network and Frame, guarded. The process epoch counter is atomic. | Owner First |
| Resource Inbox | `live_net_resource_inbox` (done) | Server resource flag, partial resource versions, refusal count and complete resources in first arrival order | Network for parts. Network and Frame, guarded, for complete resources. | Owner First |
| Scene Inbox | `live_net_scene_inbox` (done) | Split scene updates, scene program resources that await their update, and batches with reset and stop state | Network for assembly. Network and Frame, guarded, for batches. | Owner First |
| Snapshot Slots | `live_net_snapshot_slots` (done) | Slot storage and metadata, current and previous claims, published slot, last loss, producer sequence, drop count and network event context | Network fills and publishes. Frame claims. The handoff is guarded. | Owner First |
| Series Inbox | `live_net_series_inbox` (done) | Pending deltas, their end and stamp, and the value and step rings with their extent | Network queues. Frame drains and updates the rings. The handoff is guarded. | Owner First |
| Control Exchange | `live_net_control_exchange` | Control values and version, freshness of intervention points, unanswered requests, terminal reservations and replies | Frame submits and drains. Network receives and resumes. The shared state is guarded. | Owner First |
| Network View Publication | `live_net_publication` (done) | View identities, offers and replies, view lists and generations, probe and cadence data, and the publication sequence of each view | Network publishes. Frame takes a copy of the list. The handoff uses the source lock. | Owner First |
| Network Source | `live_net_source.h`, `live_net_source.mm`, `test_live_net_source.cpp` | Connection and worker lifetime, attachment, diagnostics, subscription routes and IDs, shared capabilities and dispatch order | Network owns the connection. Frame accepts or stops the source. Shared state is guarded or atomic. | Center |

The split follows Metal and CUDA Adapters. Outbound Requests supplies one request ID sequence for controls and programs. Network Source keeps a separate sequence for subscription requests.

Network View Publication assigns a number in the same locked operation that publishes a slot, series delta or scene message. Network Source passes complete resource versions from Resource Inbox to Scene Inbox. It keeps the subscription and sends the request for a scene reset.

The panel payloads, Panel Link, Scene Host and Scene Panel keep their display state. The WebSocket components keep the transport.

**`src/runtime/blueprint_runtime/blueprint_offscreen.cpp`**

This input is in the runtime layer, in the module `blueprint_runtime`. In the app, the caller is the frame thread.

<!-- by hand: The review of blueprint_offscreen.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Source Diagnosis | `blueprint_source_diagnosis` (done) | None | Caller | Move |
| Link Dependencies | `blueprint_link_deps` (done) | None | Caller | Move |
| Bad Data Fixtures | `blueprint_probe_data` (done) | None | Caller | Move |
| Replay Panel Source | `blueprint_replay_source` (done) | Borrowed values, history and sources | Caller | Move |
| Entity Scene Draw | `blueprint_scene_shot` (done) | None. The row ends a second copy in `src/app/builder/blueprint_page.cpp`. | Caller | Move |
| Check Result | `blueprint_check_result` (done) | Result record and its merge. The row ends two copies of the text findings. | Caller | Owner First |
| Gesture Replay | `blueprint_replay` (done) | Values, runtime and pointer of the replay | Caller | Owner First |
| Panel and Control Check | `blueprint_check` (done) | Placed rectangles and slow frame times | Caller | Owner First |
| Panel Renderer | `offscreen_panel_renderer` | Inputs of the renderer. `base64_encode` of `src/protocol/net/sha1.h` replaces a second encoder. | Caller | Move |
| Offscreen Canvas | `blueprint_offscreen_canvas` (done) | UI contexts, canvas and textures. The row ends a mutable `thread_local` variable at file level. | Caller | Center |

The row Entity Scene Draw follows Frame Snapshot of [One Command Path](#one-command-path), because that item changes `blueprint_page.cpp`.

**`src/runtime/renderer/platform/linux_vulkan.cpp`**

<!-- by hand: The source read establishes the component boundaries, state owners and order of work. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Vulkan Capture Request | `vulkan_capture_request_linux` | State and failure reason of one window capture request | Frame | Owner First |
| Vulkan Frame Readback | `vulkan_frame_readback_linux` | Mapped transfer buffer, pixel extent and serial of the copy | Renderer thread | Owner First |
| Vulkan Display Binding | `vulkan_display_binding_linux` | Device and context pair, active and window display references, dispatch lock and scoped bindings | Renderer thread, with guarded shared dispatch | Owner First |
| Vulkan UI Textures | `vulkan_ui_textures_linux` | Descriptor and texture maps, image claims and last-use serials, graphics, tensor and slot renderer references | Renderer thread | Owner First |
| Vulkan Frame Submission | `vulkan_frame_submission_linux` | Targets, rebuild flag, acquired image index, frame resources and submission and completion serials | Renderer thread | Owner First |
| Linux Vulkan Renderer | `linux_vulkan.h`, `platform/linux_vulkan.cpp`, `test_linux_vulkan.cpp` | Renderer attachment, borrowed window and ImGui context, ImGui and GLFW backend state, retained window graphics reference, frame waits, draw provider and renderer failure | Renderer thread | Center |

The split follows Platform Conditions. The renderer thread is the desktop frame thread or the thread that owns the offscreen canvas. The five new components are private to `src/runtime/renderer/platform/`. Their tests use the same root names in the renderer test folder. The Linux and Windows factories stay separate.

**`sdk/cpp/include/caliper/embed.hpp`**

This input is in Caliper C++, which is a header library. Thus a component has a header and a test file, and it has no source file.

<!-- by hand: The review of embed.hpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| PNG Encoder | `detail/png.hpp`, `test_png.cpp` (done) | None | Any | Move |
| RGBA Image | `rgba_image.hpp`, `test_rgba_image.cpp` (done) | Its size and pixels | Caller | Move |
| Embedded Core | `embed.hpp`, `test_cpp_embed.cpp` (done) | Core handle, attachment, canvas size and error text. The row ends the copies of the attach functions. | Frame. The log callback has any thread. | Center |

**`sdk/python/src/_native.mm`**

This input is the native module of Caliper Py. The tests of its components are Python tests, such as `test_shared_buffer.py`. The suffix `_mac.mm` marks a source file that calls AppKit.

<!-- by hand: The review of _native.mm identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| DLPack Import | `dlpack_import` (done) | None. The row ends a second copy of the tensor struct in `_producer_common.h`. | Caller | Move |
| Shared Buffer | `shared_buffer` (done) | Its buffer and its size | Caller | Move |
| Log Ring | `log_ring`, test `test_log_ring.cpp` (done) | Last lines of the log | Any, guarded | Move |
| Input Translation | `glfw_input`, test `test_glfw_input.cpp` (done) | None | Main | Move |
| Heartbeat Panel | `heartbeat_panel`, test `test_heartbeat_panel.py` (done) | Pixels of the panel | Render | Move |
| Window Probes | `window_probes`, source file `window_probes_mac.mm`, test `test_window_probes.py` (done) | Open probes, their results and the occlusion log | Any, guarded | Owner First |
| Snapshot Slots | `snapshot_slots`, test `test_snapshot_slots.py` (done) | Snapshots that wait, slots in use and their counts | Any, guarded | Owner First |
| Snapshot Apply | `snapshot_apply`, test `test_snapshot_apply.py` (done) | Last value range of each panel and two fault counts | Any, guarded | Owner First |
| Render Owner | `render_owner`, source file `render_owner_mac.mm`, test `test_render_owner.py` (done) | Render thread, its tasks, its input queue and its statistics | Any, guarded | Owner First |
| Embedded Window | `embedded_window`, source file `embedded_window_mac.mm`, tests `test_embedded_window.py` and `test_window_real.py` (done) | Window, its size, its scale and the loop flag | Main | Owner First |
| Native Core | `_native.mm`, tests `test_native_core.py`, `test_kinds_offscreen.py` and `test_show_cpu.py` (done) | Core handle and UI contexts. The row ends two copies of the readback. | Render or main | Center |

**`sdk/python/caliper/_scene.py`**

This input is a module of Caliper Py. A Python component has one module and one test file. The mapping lock guards changes to `SCENES`. Each scene has a `SceneState.lock` for its retained fields. The network reader in `SceneRoute.join` holds the scene lock while it copies references to retained records and registers the subscriber.

<!-- by hand: The review of _scene.py identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Scene Records | `_scene_records.py`, `test_scene_records.py` (done) | Arrays and values of one record | Caller, then network | Move |
| Scene State | `_scene_state.py`, `test_scene_state.py` (done) | The scene mapping and the retained records, admission sets, sequence and counters of each scene | Caller and network thread | Owner First |
| Argument Checks | `_scene_checks.py`, `test_scene_checks.py` (done) | None | Caller | Move |
| Transform Composition | `_scene_compose.py`, `test_scene_compose.py` (done) | None | Caller | Move |
| Resource Limits | `_scene_limits.py`, `test_scene_limits.py` (done) | None | Caller | Move |
| Scene Routes | `_scene_routes.py`, `test_scene_routes.py` (done) | One callable type owns the route cache and the warning flag. | Caller | Move |
| Batch Snapshot | `_scene_snapshot.py`, `test_scene_snapshot.py` (done) | None. The caller assigns the batch sequence number at publication under `SceneState.lock`. | Caller | Owner First |
| Scene Calls | `_scene.py`, `test_scene.py` (done) | None | Caller | Center |

Each module has a test file. The network tests in `test_net_scene.py`, `test_net_scene_parts.py` and `test_net_scene_pieces.py` also cover these components.

**`sdk/python/caliper/__init__.py`**

This input is the package module of Caliper Py. After its rows it is the interface of the package and nothing else.

<!-- by hand: The review of __init__.py identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Run Control Calls | `_control_calls.py`, `test_control_calls.py` (done) | None | Caller. `step` has the training thread. | Move |
| Route Registry | `_route_registry.py`, `test_route_registry.py` | Routes, window, session, network server, series tap and publisher | Any. Each write holds the lock. | Owner First |
| Process End | `_process_end.py`, `test_process_end.py` | Handler of `SIGTERM`. It writes a flag of the network server today. | Main | Owner First |
| Snapshot Dispatch | `_snapshot_dispatch.py`, `test_snapshot_dispatch.py` | None. It writes two records of the network ring today. The row ends two copies of the dispatch loop. | Caller | Owner First |
| Final Reads | `_final_reads.py`, `test_final_reads.py` | None. It writes a record of the network ring today. | Training | Owner First |
| Stream Calls | `_stream_calls.py`, `test_stream_calls.py` | None | Caller | Move |
| Data View Calls | `_data_view_calls.py`, `test_data_view_calls.py` | None. It writes the update marks of a data view today. | Caller | Owner First |
| Window Calls | `_window_calls.py`, `test_window_calls.py` | Loaded native module. It writes the frame time of the window today. | Main | Owner First |
| Route Calls | `_route_calls.py`, `test_route_calls.py` | None. It writes the route state today. | Caller | Owner First |
| Server Calls | `_server_calls.py`, `test_server_calls.py` | None | Caller | Move |
| Package Interface | `__init__.py`, `test_import.py` | None | Caller | Center |

The list `__all__` had 53 names on 23 December 2026, and each name stays importable from `caliper`. The route state gets one owner. The other modules of the package read and change that state only through the operations of Route Registry.

No new module takes a name that the package binds as a variable, such as `_routes` or `_window`. Python binds a module as an attribute of its package, thus such a module replaces the variable. Three more conditions hold for these rows:

- **Module Names.** The file builds the names of two other modules from `__name__`. In a moved file this gives a wrong name with no error, thus the moved code uses `__package__`.
- **Readback Check.** A test in `test_dataview.py` refuses calls that read a value back from the device. It finds the functions of `__init__.py` by their names, and it passes when it finds none. The row that moves these functions changes the test to read the new module and to fail when it finds no function.
- **Route Uses.** Some modules reach the package through a variable, and a lookup does not find these uses. Thus the proof of Route Registry also has a word search for each old name.

**`src/app/builder/save_prompt.h`**

This input is in the app layer. It is a header with logic, thus its functions get a source file.

<!-- by hand: The review of save_prompt.h identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Save Prompt View | `save_prompt_view` (done) | None | Frame | Move |
| Save Prompt | `save_prompt` (done) | Question, answer and the action that waits. The row ends a build switch that changes the fields of a type. | Frame | Center |

The test of the Save prompt gives an answer and reads the action with no window. The prompt also counts frames before it reports, and [issue 381](https://github.com/sternbild-org/caliper/issues/381) covers that count.

**`src/app/pages/landing_screen.cpp`**

<!-- by hand: The full read assigns component boundaries, state owners and work order. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Landing Filter | `landing_filter` (done) | None | Any | Move |
| Demo Feature Guidance | `demo_feature_guidance` (done) | None | Any | Move |
| Host Status Items | `host_status_items` | Two providers for shared status facts | Frame | Move |
| Landing Event Log | `landing_event_log` | Bounded event history and entry kinds | Frame | Move |
| Landing Command Editor | `landing_command_editor` | Command text, focus request, active state and input ID | Frame | Owner First |
| Landing Navigation | `landing_navigation` | Section, Enter, step and scroll requests, and requests for Sessions, Live and run actions | Frame | Owner First |
| Landing Observations | `landing_observations` | Item rectangles, row status and inspector text for the current frame | Frame | Owner First |
| Recent Project List | `landing_recent_model` | Recent row cache, revision, open project, matches, selection and project requests | Frame | Owner First |
| Demo List | `landing_demo_model` | Matched rows and IDs, selection and requests to launch, update or install | Frame | Owner First |
| Installed Instrument List | `landing_instrument_model` | Rows, project count, sort order, selection and requests to launch or restart | Frame | Owner First |
| Session Selection and Attach | `landing_session_model` | Selected session, field text and focus, scroll request, attach requests and pending attach state | Frame | Owner First |
| Project Form and Folder Request | `landing_project_form` | Form values and refusal, open requests, chooser mode and answer | Frame | Owner First |
| Landing Controls | `landing_controls` | None. The resize callback writes text owned by other rows today. | Frame | Owner First |
| Projects View | `landing_projects_view` | Width of the project buttons from the previous draw | Frame | Owner First |
| Demo View | `landing_demo_view` | None. It writes selection, requests and frame observations today. | Frame | Owner First |
| Installed Instruments View | `landing_instruments_view` | None. It writes sort, selection, requests and frame observations today. | Frame | Owner First |
| Sessions View | `landing_sessions_view` | None. It writes selection, input, attach state and the request to show Live today. | Frame | Owner First |
| Project Form View | `landing_project_form_view` | None. It writes form and chooser state and the request to open a project today. | Frame | Owner First |
| Run Preview View | `landing_run_preview` | None. It writes activation and Enter state today. | Frame | Owner First |
| Landing Status View | `landing_status_view` | Event Log window state, status text, measured facts width and cached physical memory | Frame | Owner First |
| Landing Screen | `landing_screen` | Previous frame number, content bounds, live input, callbacks and action order | Frame | Center |

The split follows Platform Conditions. The views report input to Landing Navigation and frame data to Landing Observations. The lists and the form take frame inputs and return values or requests.

`RecentProjects` keeps its file, and `SessionList` keeps discovery. The demo workspace, feature probes and installer keep their current owners.

The screen gives the form its start folder. The form returns a request to open a project, and the screen passes it to Recent Project List. Thus the form and the list stay independent. After the draw of its windows, the screen dispatches deferred requests in their current order. The views keep the calls that they make before that point.

**`src/protocol/net/ws.cpp`**

<!-- by hand: The review of ws.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| WebSocket URL | `ws_url` (done) | None | Any | Move |
| HTTP Upgrade Codec | `ws_handshake` (done) | None | Any | Move |
| WebSocket Frame Codec | `ws_frame` (done) | None | Any | Move |
| Socket Poll | `ws_poll` (done) | Wake socket | Caller. Another thread can signal the socket. | Move |
| WebSocket Output | `ws_output` (done) | Output buffers, fragment position, byte and message counts, discarded bytes and send receipts | Caller | Owner First |
| HTTP Exchange | `ws_exchange` (done) | Partial header and body, request, key, status and excess bytes | Caller | Owner First |
| WebSocket Reader | `ws_reader` (done) | Partial frame, mask position, control payload and message fragments | Caller | Owner First |
| WebSocket Connection | `ws_connection` (done) | Socket, phase, deadlines, input receipt, close record and event order | Caller | Owner First |
| WebSocket Client | `ws_client` (done) | One connection, options, poll object and pending events | Caller. Another thread can call `wake`. | Owner First |
| WebSocket Server | `ws_server` (done) | Listener, connections, next ID, options, poll object, shutdown request and pending events | Caller. Another thread can call `wake` or `abort_shutdown`. | Center |

The client and server each have a header. Callers include the header of each endpoint that they use. Both headers include `ws.h`, which keeps the common values, options and events.

The connection controls setup and shutdown for both endpoints. It gives both paths one operation for excess bytes after Open. The frame codec supplies one length encoder for ordinary frames and frames with a prefix.

**`src/cli/cli_demo.cpp`**

<!-- by hand: The full source read determines the components, their owners and the order of the work. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Demo Catalog | `demo_catalog` (done) | None | Caller | Move |
| Demo Requirements | `demo_requirements` (done) | None | Caller | Move |
| Demo Folder | `demo_folder` (done) | Install paths, permission to remove the tree and rollback of a new installation | Caller | Owner First |
| Demo Receipt | `demo_receipt` (done) | Installed revision, accepted terms, download record and paths in both receipt files | Caller | Owner First |
| Demo Checkout | `demo_checkout` (done) | Repository and verified revision | Caller | Owner First |
| Demo Environment | `demo_environment` (done) | Interpreter and packages of one demo | Caller | Owner First |
| Demo Downloads | `demo_downloads`, `demo_download.py` (done) | Model files and result of each transfer | Caller and child process | Owner First |
| Demo Status | `demo_status` (done) | None | Caller | Move |
| Demo Report | `demo_report` (done) | None | Caller | Move |
| Demo Installation | `demo_install` (done) | Sequence of operations and result for each demo | Caller | Owner First |
| Demo Command | `cli_demo` (done) | Options for one call | Caliper CLI | Center |

Caliper CLI and Caliper App use one decoder for the receipt. Caliper App checks the launch requirements separately. Demo Folder distinguishes a new installation from an update in place.

Demo Checkout and Demo Environment each supply one operation for both installation and update. The build embeds `demo_download.py`. The Settings worker calls Demo Installation directly.

**`src/app/builder/builder_graph.cpp`**

<!-- by hand: The review of builder_graph.cpp identifies each component, its files, its state and its thread. The rows record work order and progress. -->
| Component | Files | State It Owns | Thread | Step |
|---|---|---|---|---|
| Builder Port | `builder_port` (done) | Default version counter | Caller | Move |
| Session Builder Port | `session_builder_port` (done) | Session reference and callbacks for availability, version and dimension names | Frame | Move |
| Source List | `builder_sources` (done) | Rows, filter, expanded keys, run limit switch and visible items | Frame | Move |
| Edit Simulation | `builder_plan` (done) | None. The simulation uses a copy of the blueprint. | Caller | Move |
| Option Value | `builder_option_value` (done) | None | Any | Move |
| Pane Controls | `builder_controls` (done) | None | Frame | Move |
| Text Fields | `builder_fields` (done) | Text buffer for each field with focus | Frame | Move |
| Gesture | `builder_gesture` (done) | Group prefix, count, current group and merge name | Frame | Move |
| Item Rectangles | `builder_items` (done) | Rectangles of the bar, pane and graph for one frame | Frame | Owner First |
| Edit Replies | `builder_inputs` (done) | Pending edits, commands sent, their origin and last error | Frame | Owner First |
| Pane Selection | `builder_selection` (done) | Row, column, panel and source focus, last page focus and proposed source names | Frame | Owner First |
| Piece List | `builder_piece_list` (done) | Scan request, last result and revisions of the files and result | Frame | Owner First |
| Piece Commands | `builder_pane_pieces` (done) | Request and result until the dialog takes the result | Frame | Owner First |
| Piece Dialog | `builder_piece_dialog` (done) | Pin, action, fork name, editable files and manifest | Frame | Owner First |
| Piece Dialog View | `builder_piece_dialog_draw` (done) | None. The view returns each action to the dialog. | Frame | Owner First |
| File Import | `builder_import` (done) | Reply, new sources, loader names and refusals | Frame | Owner First |
| Instrument Save | `builder_save` (done) | Copy offer and pending reply for one document | Frame | Owner First |
| Text Draft | `builder_draft` (done) | Edit flag, text, validation state, diagnostics and line to show | Frame | Owner First |
| Panel Bindings | `builder_bindings` (done) | Choices for each panel slot and index | Frame | Owner First |
| Source Transforms | `builder_transforms` (done) | Intermediate shapes and note for the step that the editor clamps | Frame | Owner First |
| Drop Planner | `builder_drop` (done) | Plans for Add, each primitive and each drop target | Frame | Owner First |
| Property Edits | `builder_properties` (done) | Edit plan and request for a change of focus | Frame | Owner First |
| Graph Selection | `node_editor_selection` (done) | Selected keys, last node, focus link and next selection | Frame | Owner First |
| Graph Edits | `builder_graph` (done) | One pane edit with a selection or view request | Frame | Owner First |
| Live Graph Commands | `builder_graph_live` (done) | One live command from a control or state and a frame snapshot | Frame | Owner First |
| Canvas Input | `builder_canvas_input` (done) | Claims, press, drag, drop hit and divider gesture | Frame | Owner First |
| Graph View | `builder_graph_view` (done) | Node editor instance and live snapshot for one frame | Frame | Owner First |
| Page Bar | `builder_page_bar` (done) | None. The bar returns actions to the pane. | Frame | Owner First |
| Palette | `builder_palette` (done) | None. The palette returns the choice and pointer input. | Frame | Owner First |
| Property Inspector | `builder_inspector` (done) | Prompt hooks | Frame | Owner First |
| Text Strip | `builder_text_strip` (done) | None. The strip reports edits and scroll requests. | Frame | Owner First |
| Pane View | `builder_pane_draw` (done) | Metrics, look, layout rule and chat callback | Frame | Owner First |
| Builder Pane | `builder_pane` (done) | Port, options, modes, open blueprint, catalog, source shapes and last edit version | Frame | Center |

This table also covers `builder_pane.h`, `builder_pane.cpp`, `builder_pane_draw.cpp` and `builder_pane_pieces.cpp`. The graph takes selection values and returns requests for changes to the selection or view. Thus a headless pane can edit the graph without an ImGui context. Its caller takes the place of the frame thread.

The node editor keeps its contexts and camera. The pane sends each reply to the owner of the affected state. The center keeps all remaining member functions of `BuilderPane`.

##### Deferred

The split of this input waits for the Windows work. No Windows-only work is in this entry. The rows stay as the record of the read.

**`src/runtime/renderer/platform/vulkan_renderer_win.cpp`**

<!-- by hand: The review of vulkan_renderer_win.cpp assigns owners and threads to the components. The status records deferred work. -->
| Component | Files | State It Owns | Thread | Step | Status |
|---|---|---|---|---|---|
| Device Messages | `vulkan_messages` | Messages that the log sent | Frame | Move | Later |
| Image Barrier | `vulkan_image_barrier` | None | Caller | Move | Later |
| Buffer Allocation | `vulkan_buffer` | Buffer, memory, capacity and mapping | Frame | Move | Later |
| Frame Statistics | `vulkan_frame_stats` | Samples, clock and counters | Frame | Owner First | Later |
| Device | `vulkan_context_win` | Instance, adapter, queue, device properties, capabilities and device pair | Frame | Owner First | Later |
| Allocation Imports | `vulkan_imports_win` | Imported buffers, duplicate handles and next allocation ID | Frame | Move | Later |
| Deferred Releases | `vulkan_releases` | Last fence, releases per fence and imports that wait for a fence | Frame | Owner First | Later |
| Frame Timeline | `vulkan_frame_timeline_win` | Frame signal, its export, frame count, pending waits and last update | Frame | Owner First | Later |
| Command Pool | `vulkan_commands` | Command buffers and fence for one submission | Frame | Owner First | Later |
| Colormap Pipeline | `vulkan_colormap` | Layouts, descriptor pool, global set and shared lookup buffer | Frame | Owner First | Later |
| Texture Transfer | `vulkan_transfer_win` | Shared buffer, producer event, sequence, command lease, set and private lookup buffer for each texture | Frame | Owner First | Later |
| Texture Images | `vulkan_textures_win` | Texture IDs, image pairs, layouts, mappings to public descriptors and upload storage | Frame | Owner First | Later |
| Direct Image Update | `vulkan_direct_win` | Policy for direct updates and device failure flag | Frame | Owner First | Later |
| Buffer Update | `vulkan_buffer_update` | Transfer result. The operation borrows the source range and destination. | Frame | Owner First | Later |
| Swapchain | `vulkan_swapchain_win` | Surface, window data, frame indices and request for a rebuild | Frame | Owner First | Later |
| Offscreen Target | `vulkan_canvas` | Pass, framebuffer, color image, readback storage and flag for a valid frame | Frame | Owner First | Later |
| Vulkan Renderer | `vulkan_renderer_win` | Host attachment, ImGui pool, canvas mode, size, startup state and last device path | Frame | Center | Later |

The suffix `_win` applies to the source file. The common headers omit the suffix and contain no Win32 types. Operations that need no OS interface go in `src/runtime/renderer/`. The Windows and Linux renderers have separate factories.

##### Test Inputs

Test files enter this list under the same rule, because the file shape rule applies to product code and tests alike. A count on 27 December 2026 found 23 test files with more than 2,000 lines, and 14 of them belong to modules that have a component table above. This count sets no limit and has no effect on the list. Item 17 of [One Command Path](#one-command-path) does the work of this part.

A row names one group of cases of a test input, the component that the group tests and the test file that gets the group. A row exists only after a full read of its input. The column Step has one of three words:

- **Follow.** The cases test one component that has its own product file. They move to the test file of that component with no change of a case.
- **Replace.** The cases start the app or drive the scripted interface, and a command-level test of One Command Path takes their place. They stay in the input until that pull request.
- **Center.** The cases test the module as a whole or span components. They keep the input file or get a file with the name of their subject.

**`src/app/builder/tests/test_blueprint_page_layout.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Window Open Record | Blueprint Page | `test_blueprint_page_open.cpp` | Center |
| Second Connection Capture | Blueprint Page | `test_blueprint_page_capture.cpp` | Center |
| Panel Run State | Blueprint Page | `test_blueprint_run_status.cpp` | Center |
| Source Fault Text | `ui_imgui` | `test_ui_imgui.cpp` | Follow |
| Capture Composition | `page_capture` | `src/app/pages/tests/test_page_capture.cpp` | Follow |
| Named Press | Blueprint Page | `test_blueprint_page_press.cpp` | Center |
| Press Readiness | Blueprint Page | `test_blueprint_page_press.cpp` | Center |
| App Open Work | Blueprint Page | `test_blueprint_page_press.cpp` | Center |
| Panel Press | Blueprint Page | `test_blueprint_page_press.cpp` | Center |
| Run Action | Blueprint Page | `test_blueprint_page_layout.cpp` | Center |
| Page Title | Blueprint Page | `test_blueprint_page_layout.cpp` | Center |
| Status Items | Blueprint Page | `test_blueprint_page_layout.cpp` | Center |
| Failed Run Publication | Blueprint Page | `test_blueprint_run_status.cpp` | Center |
| Pen Capture Sequence | `blueprint_ui_driver` | `test_blueprint_ui_driver.cpp` | Follow |
| Launch Refusal | `blueprint_ui_driver` | `test_blueprint_ui_driver.cpp` | Follow |
| Command Worker State | Blueprint Page | `test_blueprint_page_jobs.cpp` | Center |
| Save Publication | Blueprint Page | `test_blueprint_tab_save.cpp` | Center |
| File Dialog Return | `instrument_actions` | `test_instrument_actions.cpp` | Follow |
| Close Cancellation | `save_prompt` | `test_save_prompt.cpp` | Follow |
| Tab Save Decisions | Blueprint Page | `test_blueprint_tab_save.cpp` | Center |
| Unread Tabs | Blueprint Page | `test_blueprint_unread_tabs.cpp` | Center |
| Piece Refusal | Blueprint Page | `test_blueprint_panel_frames.cpp` | Center |
| Panel Frame Log | Blueprint Page | `test_blueprint_panel_frames.cpp` | Center |
| Stroke Evidence in Build | Blueprint Page | `test_blueprint_stroke_input.cpp` | Center |
| Held Cursor Input | Blueprint Page | `test_blueprint_stroke_input.cpp` | Center |
| Field Commit Order | Blueprint Page | `test_blueprint_field_commit.cpp` | Center |

Source Fault Text stays in `test_blueprint_page_layout.cpp` because the two files belong to different test targets. A move to `test_ui_imgui.cpp` would change the case lists of `caliper_builder_pane_tests` and `caliper_ui_tests`.

**`tests/commands/test_app_session.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Frame Command Order | App Session | `test_session_jobs.cpp` | Center |
| Stream Attach Intent | `stream_attach` | `src/app/shell/tests/test_stream_attach.cpp` | Follow |
| Save Job Isolation | App Session | `test_session_jobs.cpp` | Center |
| Workspace Adoption | App Session | `test_session_jobs.cpp` | Center |
| Capture Barrier | App Session | `test_session_jobs.cpp` | Center |
| Session End | App Session | `test_session_jobs.cpp` | Center |
| Window Navigation | App Session | `test_session_navigation.cpp` | Center |
| Stream Job Gate | App Session | `test_session_navigation.cpp` | Center |
| Launch Publication | App Session | `test_session_navigation.cpp` | Center |
| Host Command Binding | App Session | `test_session_navigation.cpp` | Center |
| Activity Routing | App Session | `test_session_navigation.cpp` | Center |
| Command Script Format | App Session | `test_session_navigation.cpp` | Center |
| Approval Publication | App Session | `test_session_navigation.cpp` | Center |
| Document Notifications | App Session | `test_session_documents.cpp` | Center |
| Staged Documents | App Session | `test_session_documents.cpp` | Center |
| Gateway Lifetime | App Session | `test_session_jobs.cpp` | Center |
| Detach Authorization | App Session | `test_session_attached_runs.cpp` | Center |
| Attached Run Approval | App Session | `test_session_attached_runs.cpp` | Center |
| Run Bar Dispatch | App Session | `test_session_attached_runs.cpp` | Center |
| Attached Intervention Commands | App Session | `test_session_attached_runs.cpp` | Center |
| Permission State and Actions | App Session | `test_session_permissions.cpp` | Center |

**`sdk/cpp/tests/platform/test_sending_posix.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Local Tensor Shapes and Values | Caliper C++ Sender | `test_sending_local_views_posix.cpp` | Center |
| Local Session Lifetime | Caliper C++ Sender | `test_sending_posix.cpp` | Center |
| Viewer Attachment | Caliper C++ Sender | `test_sending_posix.cpp` | Center |
| Source and Tile Selection | Caliper C++ Sender | `test_sending_data_views_posix.cpp` | Center |
| Publication Through a Hub | Caliper C++ Sender | `test_sending_posix.cpp` | Center |
| Pause and Data Delivery | Caliper C++ Sender | `test_sending_posix.cpp` | Center |
| Session Settings | Caliper C++ Sender | `test_sending_posix.cpp` | Center |
| Scene Updates and Removal | Caliper C++ Sender | `test_sending_scene_posix.cpp` | Center |
| Parameters and Run Controls | Caliper C++ Sender | `test_sending_posix.cpp` | Center |
| Selection Callbacks | Caliper C++ Sender | `test_sending_selection_posix.cpp` | Center |
| Image Layout and Slices | Caliper C++ Sender | `test_sending_data_views_posix.cpp` | Center |
| Shape Changes | Caliper C++ Sender | `test_sending_data_views_posix.cpp` | Center |
| Step Reports | Caliper C++ Sender | `test_sending_posix.cpp` | Center |

**`sdk/python/tests/test_net.py`**

<!-- by hand: The cases and their shared fixtures determine the subject of each file. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| CUDA Graph Capture | Caliper Net | `test_net.py` | Center |
| Snapshot Admission | Caliper Net | `test_net_snapshots.py` | Center |
| Server Lifetime | Caliper Net | `test_net.py` | Center |
| Stream Discovery | Caliper Net | `test_net.py` | Center |
| HTTP Admission | Caliper Net | `test_net.py` | Center |
| Session Handshake | Caliper Net | `test_net.py` | Center |
| Static Assets | Caliper Net | `test_net.py` | Center |
| Tensor Payloads | Caliper Net | `test_net_snapshots.py` | Center |
| Series Publication | Caliper Net | `test_net_series.py` | Center |
| CUDA Series Copy | `_net_ring` | `test_net_ring.py` | Follow |
| Subscription Lifecycle | Caliper Net | `test_net_snapshots.py` | Center |
| Snapshot Backpressure | Caliper Net | `test_net_backpressure.py` | Center |
| Viewer Events | Caliper Net | `test_net_events.py` | Center |
| Event Worker Exit | Caliper Net | `test_net_events.py` | Center |
| Interpreter Stream End | Caliper Net | `test_net.py` | Center |
| Queued Shutdown | Caliper Net | `test_net_close.py` | Center |
| Control Flood | Caliper Net | `test_net.py` | Center |
| Upstream Connection | Caliper Net | `test_net.py` | Center |
| Hub And Local Listener | Caliper Net | `test_net.py` | Center |
| Tick Cadence | Caliper Net | `test_net_cadence.py` | Center |
| Close Records | Caliper Net | `test_net_close.py` | Center |
| State Coalescing | Caliper Net | `test_net.py` | Center |
| Frame Limits | Caliper Net | `test_net_frame_limits.py` | Center |
| Token Redaction | Caliper Net | `test_net.py` | Center |
| Python Pump Accounting | Caliper Net | `test_net.py` | Center |

**`src/app/alive/tests/test_alive.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Run Heartbeat | Run Heartbeat | `src/runtime/ui/tests/test_run_heartbeat.cpp` | Follow |
| Evaluation Checkpoints | Freshness Tracker | `test_freshness.cpp` | Follow |
| View Age and Header Text | Freshness Tracker and View Header Format | `test_view_freshness.cpp` | Center |
| Panel Freshness Integration | Freshness Tracker, Run Controls, and AliveHost | `test_alive.cpp` | Center |
| Tab Activity | Tab Activity Tracker | `test_tab_activity.cpp` | Follow |
| Agent Presence | Agent Presence | `test_agent_presence.cpp` | Follow |
| Connection Pill | Connection Pill | `test_connection_pill.cpp` | Follow |
| Launch Log | Launch Log | `test_load_log.cpp` | Follow |
| View Load Reasons | Reason Line | `test_reason_line.cpp` | Follow |
| Alive Widgets | Alive UI, Run Heartbeat, and Window Bars | `test_alive_widgets.cpp` | Center |
| Header Freshness Hook | View Header Format | `src/runtime/blueprint_runtime/tests/test_view_header_format.cpp` | Follow |
| Host Launch and Connection | AliveHost Frame Wiring | `test_alive_connection.cpp` | Center |
| Host Attachment | AliveHost Attachment | `test_alive_connection.cpp` | Center |
| Host Run Step | AliveHost Heartbeat and Session History | `test_alive_session.cpp` | Center |
| Browser Panel Arrival | AliveHost and Session Window Frames | `test_alive_session.cpp` | Center |
| Host Tab Observations | AliveHost Tab Bindings and Evaluation Scope | `test_alive_tabs.cpp` | Center |
| Host Launch Overlay | AliveHost, Launch Log, and Alive UI | `test_alive_widgets.cpp` | Center |
| Host Launch Ownership | AliveHost Launch Lifecycle | `test_alive_launch.cpp` | Center |

**`src/runtime/interface_engine/tests/test_ui_vector.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Fill Rules and Contours | Vector Surface | `test_ui_vector_fills.cpp` | Center |
| Curved Paths | Vector Surface | `test_ui_vector_strokes.cpp` | Center |
| Draw List Batching | `ui_vector_batch` | `test_ui_vector_batch.cpp` | Follow |
| Hit Order and Unwind | Vector Surface | `test_ui_vector_interaction.cpp` | Center |
| Stroke Geometry and Hits | Vector Surface | `test_ui_vector_strokes.cpp` | Center |
| Vector Text | Vector Surface | `test_ui_vector_text.cpp` | Center |
| Hit Gates and Padding | Vector Surface | `test_ui_vector_interaction.cpp` | Center |
| Surface Recovery | Vector Surface | `test_ui_vector_recovery.cpp` | Center |
| Extreme Inputs | Vector Surface | `test_ui_vector_extremes.cpp` | Center |
| Surface Flush | Vector Surface | `test_ui_vector_recovery.cpp` | Center |

**`src/app/builder/tests/test_approval_cards.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Desktop Decisions | Approval Cards | `test_approval_decisions.cpp` | Center |
| Permission Notices | Approval Cards | `test_approval_decisions.cpp` | Center |
| Permission Rule Cards | Approval Cards | `test_approval_decisions.cpp` | Center |
| Browser Card Model | `page_approval_cards` | `src/runtime/blueprint_runtime/tests/test_page_approval_cards.cpp` | Follow |
| Refusal Dismissal | Approval Cards | `test_approval_decisions.cpp` | Center |
| Destructive Review | Approval Cards | `test_approval_review.cpp` | Center |
| Panel Creation Review | Approval Cards | `test_approval_review.cpp` | Center |
| Decision File | Approval Cards | `test_approval_decisions.cpp` | Center |
| Strip Geometry | `approval_strip` | `src/runtime/blueprint_runtime/tests/test_approval_strip.cpp` | Follow |
| Targeted Approval Text | Approval Cards | `test_approval_review.cpp` | Center |
| Managed Run Text | `approval_card` | `src/core/session/tests/test_approval_card.cpp` | Follow |
| Library Launch Review | Approval Cards | `test_approval_review.cpp` | Center |
| Interpreter Review | Approval Cards | `test_approval_review.cpp` | Center |
| Interpreter Details | Approval Cards | `test_approval_details.cpp` | Center |
| Warning Details | Approval Cards | `test_approval_details.cpp` | Center |
| Glyph Escapes | Approval Cards | `test_approval_details.cpp` | Center |

**`src/runtime/draw/tests/test_draw_runtime.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Draw State Uploads | Draw Runtime | `test_draw_passes.cpp` | Center |
| Recorded Passes | Draw Runtime | `test_draw_passes.cpp` | Center |
| Resource Versions | Draw Runtime | `test_draw_passes.cpp` | Center |
| Index Versions | Draw Runtime | `test_draw_passes.cpp` | Center |
| Draw Initialization | Draw Runtime | `test_draw_programs.cpp` | Center |
| Draw Pace | Draw Runtime | `test_draw_completion.cpp` | Center |
| Completion and Stop | Draw Runtime | `test_draw_completion.cpp` | Center |
| Shown Item Data | Draw Runtime | `test_draw_selection.cpp` | Center |
| Published Labels | `draw_text` | `test_draw_text.cpp` | Follow |
| Draw Memory | Draw Runtime | `test_draw_programs.cpp` | Center |
| Program Declaration | Draw Runtime | `test_draw_programs.cpp` | Center |
| Host Feed and Events | Draw Runtime | `test_draw_runtime.cpp` | Center |
| Host Readiness | `draw_host` | `test_draw_host.cpp` | Follow |
| Key Mask Lifetime | `key_mask` | `test_key_mask.cpp` | Follow |
| Runtime Selection Passes | Draw Runtime | `test_draw_selection.cpp` | Center |
| Retained Draw Resources | Draw Runtime | `test_draw_runtime.cpp` | Center |

**`src/app/builder/tests/test_node_editor.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Editor Modes | Node Editor | `test_node_editor_navigation.cpp` | Center |
| Graph Capture | Node Editor | `test_node_editor_navigation.cpp` | Center |
| Projection and Layout | Node Editor | `test_node_editor_projection.cpp` | Center |
| Graph Focus | Node Editor | `test_node_editor_navigation.cpp` | Center |
| Layout Algorithm | `node_editor_layout` | `test_node_editor_layout.cpp` | Follow |
| Invalid Layout Inputs | Node Editor | `test_node_editor_projection.cpp` | Center |
| Piece Projection | `node_editor_model` | `test_node_editor_model.cpp` | Follow |
| Piece Refresh and Canvas Drag | Node Editor | `test_node_editor_projection.cpp` | Center |
| Edit History | Node Editor | `test_node_editor_edits.cpp` | Center |
| Graph Editing Input | Node Editor | `test_node_editor_edits.cpp` | Center |
| Wire Queue | Node Editor | `test_node_editor_edits.cpp` | Center |
| Corpus Framing | Node Editor | `test_node_editor_projection.cpp` | Center |

**`tests/commands/tools/test_registry.py`**

<!-- by hand: The cases and their shared fixtures determine the subject of each file. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Device Registry Validation | `registry_devices` | `test_registry_devices.py` | Follow |
| Registry Text Formatting | Registry | `test_registry.py` | Center |
| Managed Blocks | Registry | `test_registry.py` | Center |
| Manual Registry Copies | Registry | `test_registry.py` | Center |
| Registry Invocation | Registry | `test_registry.py` | Center |
| Version Records | Registry | `test_registry.py` | Center |
| Docs Workflow Scope | Registry | `test_registry_workflow.py` | Center |
| Generated Files | Registry | `test_registry.py` | Center |
| Registries Index | Registry | `test_registry.py` | Center |
| Registry Discovery and Loading | Registry | `test_registry.py` | Center |
| Generic Registry Handler | Registry | `test_registry.py` | Center |
| Environment Registry | Registry | `test_registry.py` | Center |
| Names Registry | Registry | `test_registry.py` | Center |
| Naming Audits | Registry | `test_registry.py` | Center |
| Retired Names | Registry | `test_registry.py` | Center |
| Limits Registry | Registry | `test_registry_limits.py` | Center |
| Trace Defaults Ownership | Registry | `test_registry_trace_defaults.py` | Center |

**`src/runtime/interface_engine/tests/test_ui_limits_recovery.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Guard Recovery | Interface Engine | `test_ui_limits_recovery.cpp` | Center |
| Live Step Bound | Interface Engine | `test_ui_limits_recovery.cpp` | Center |
| Cumulative Guards | Interface Engine | `test_ui_limits_recovery.cpp` | Center |
| Large Script Scenes | Interface Engine | `test_ui_limits_recovery.cpp` | Center |
| Area Order of the Last Good Frame | Interface Engine | `test_ui_limits_recovery.cpp` | Center |
| Control Style Recovery | Interface Engine | `test_ui_limits_recovery.cpp` | Center |
| Frame Host Memory | Interface Engine | `test_ui_frame_host_memory.cpp` | Center |
| Atlas of a Kept Frame | `ui_replay` | `test_ui_replay.cpp` | Follow |
| Texture Leases | `ui_image_texture_pool` | `test_ui_image_texture_pool.cpp` | Follow |
| Command Buffers | `ui_cmd_library` | `test_ui_cmd_library.cpp` | Follow |
| Heap Shrink | `ui_vm` | `test_ui_vm.cpp` | Follow |
| Frame Read Sets | `ui_vm` | `test_ui_vm.cpp` | Follow |
| Source Gate | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |
| Upload Publication | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |
| Step Marks | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |
| Scan Progress | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |

The four groups of `ui_panel_publication` stay in `test_ui_limits_recovery.cpp` until the row Panel Publication of the component table above is done.

**`src/runtime/interface_engine/tests/test_ui_private_context.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| Popup Ownership | `ui_input` | `test_ui_input.cpp` | Follow |
| Pointer Routing | `ui_input` | `test_ui_input.cpp` | Follow |
| Wheel Routing | `ui_input` | `test_ui_input.cpp` | Follow |
| Keyboard Navigation | `ui_input` | `test_ui_input.cpp` | Follow |
| Input of a Held Frame | `ui_input` | `test_ui_input.cpp` | Follow |
| Capture Release | `ui_input` | `test_ui_input.cpp` | Follow |
| Draw List Replay | `ui_replay` | `test_ui_replay.cpp` | Follow |
| Snapshot Filter | `ui_snapshot_filter` | `test_ui_snapshot_filter.cpp` | Follow |
| Scene Requests | `ui_service` | `test_ui_service.cpp` | Follow |
| Late Collection | Interface Engine | `test_ui_display_frame_budget.cpp` | Center |
| Private Frame Recovery | Interface Engine | `test_ui_private_context.cpp` | Center |
| Cold Contexts | Interface Engine | `test_ui_private_context.cpp` | Center |
| Body Retention | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |
| Source Step Publication | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |
| Live Output Conflicts | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |
| Scan Publication | `ui_panel_publication` | `test_ui_panel_publication.cpp` | Follow |
| Worker Controls | `ui_panel_host` | `test_ui_panel_host.cpp` | Follow |

The groups of `ui_panel_publication` and `ui_panel_host` stay in `test_ui_private_context.cpp` until the rows Panel Publication and Panel Host of the component table above are done.

**`src/runtime/interface_engine/tests/test_interface_engine.cpp`**

<!-- by hand: Each group follows the subject that its cases prove. -->
| Case Group | Component | Test File | Step |
|---|---|---|---|
| VM Frame Contract | Interface Engine | `test_interface_engine.cpp` | Center |
| Graphics Integration | Interface Engine | `test_interface_engine.cpp` | Center |
| Image Pipeline | Interface Engine | `test_interface_engine.cpp` | Center |
| Frame Properties and Widget Bridge | Interface Engine | `test_interface_engine.cpp` | Center |
| Piece Validation | `ui_piece_check` | `test_ui_piece_check.cpp` | Follow |
| Limits and Interrupts | `ui_vm` | `test_ui_vm.cpp` | Follow |
| Run State Context | `ui_vm` | `test_ui_vm.cpp` | Follow |
| Piece Lint | `ui_lint` | `test_ui_lint.cpp` | Follow |
| Layout and Controls | `ui_widgets_library` | `test_ui_widgets_library.cpp` | Follow |
| Source Snapshots | `ui_sources_library` | `test_ui_sources_library.cpp` | Follow |
| Pick Calls | `ui_picks_library` | `test_ui_picks_library.cpp` | Follow |
| Command Calls | `ui_cmd_library` | `test_ui_cmd_library.cpp` | Follow |
| Canvas Scope, Pointer and Bounds | `ui_canvas_library` | `test_ui_canvas_library.cpp` | Follow |
| Plot Interaction and Heatmap | `ui_plot_library` | `test_ui_plot_library.cpp` | Follow |
| Cursor Calls | `ui_cursor_library` | `test_ui_cursor_library.cpp` | Follow |
| Scene Scope and Provider | `ui_scene_library` | `test_ui_scene_library.cpp` | Follow |
| Panel Canvas | `ui_imgui_canvas` | `test_ui_imgui_canvas.cpp` | Follow |
| Disabled Controls | `ui_imgui` | `test_ui_imgui.cpp` | Follow |
| Pen Before a Private Frame | `ui_input` | `test_ui_input.cpp` | Follow |
| Class Bars | Interface Engine | `test_ui_furniture.cpp` | Center |
| Bundled Pieces | MNIST Demo | `tests/interface/interface_engine/test_mnist_pieces.cpp` | Center |
| Layer Panels | MNIST Demo | `tests/interface/interface_engine/test_layer_panels.cpp` | Center |
| Digit Canvas | MNIST Demo | `tests/interface/interface_engine/test_digit_canvas.cpp` | Center |
| Stroke Evidence | MNIST Demo | `tests/interface/interface_engine/test_stroke_evidence_panel.cpp` | Center |
| Digit Occlusion | MNIST Demo | `tests/interface/interface_engine/test_digit_occlusion.cpp` | Center |
| Decision Boundary | MNIST Demo | `tests/interface/interface_engine/test_decision_boundary.cpp` | Center |
| Class Separation | MNIST Demo | `tests/interface/interface_engine/test_class_separation.cpp` | Center |
| Panel Recovery | `ui_panel_host` | `test_ui_panel_host.cpp` | Follow |
| Foreign Review | `ui_foreign_review_card` | `test_ui_foreign_review_card.cpp` | Follow |

The groups of `ui_panel_host` and `ui_foreign_review_card` stay in `test_interface_engine.cpp` until the rows Panel Host and Foreign Review Card of the component table above are done. The files of the MNIST demo stand beside the tests of its other panels.

##### Reads That Follow an Item

A read describes one state of a file. Thus the full read of each input comes after the item in its row, and its result then becomes a component table. The file `blueprint_runtime.cpp` had a full read, but the read repeats because Frame Snapshot changes the file.

<!-- by hand: Each prerequisite identifies the change that must precede the full read of the input. -->
| Input | Read Follows |
|---|---|
| `src/runtime/blueprint_runtime/blueprint_runtime.cpp` | Frame Snapshot |
| `src/app/builder/blueprint_page.cpp` | Frame Snapshot |
| `src/app/builder/app_session.cpp` | Frame Snapshot |
| `web/wasm/src/main.cpp` | Frame Snapshot |
| `tools/registry/registry_commands.py` | Generated Command Surfaces |
| `src/app/builder/agent_settings.cpp` | Whole Publication |
| `src/app/builder/approval_cards.cpp` | App Actions as Commands, then Control from Any Window |
| `src/protocol/net/net_sender.cpp` | Whole Publication |
| `src/core/runner/model_runner.cpp` | Whole Publication |
| `sdk/cpp/src/run_impl.cpp` | Whole Publication |
| `sdk/python/caliper/_net.py` | Whole Publication |

[Control from Any Window](#control-from-any-window) is an entry of its own. The other items are items of [One Command Path](#one-command-path).

The read of `approval_cards.cpp` also decides the layer of the card model.

##### Files That Stay Whole

These inputs are one component each, and no row divides them:

- **`src/core/blueprint/json_form.cpp`.** The JSON reader and the JSON writer of a blueprint share the same field rules.
- **`src/runtime/interface_engine/ui_lint.cpp`.** The syntax visitors share one analysis.
- **`src/compute/live/live_run.cpp`.** One operation checks the shared memory control, claims a reader and transfers the mapping to it.
- **`src/core/commands/command_table.cpp`.** One immutable table supplies the command names, schemas and JSON form.
- **`src/core/session/cursor.cpp`.** One value type holds the time cursor and its operations on the retained steps.

### One Place per Fact

Each fact has one place. A reference value lives in its declaration, an example lives in a file that a test runs, and the state of work lives on the project board. Each other copy is generated from that place, or a check holds it against that place. Thus a docs page cannot fall behind the code, and a docs correction rides in the pull request that causes it. No pull request exists only to bring pages up to date. The same holds inside the code: where two source files state one fact, one of them is its declaration.

The strict docs build checks links, repository paths, command names and public Python and C symbols. On 27 December 2026, the [table tool](../development/code-conventions.md#bound-tables) counted 404 generated tables, 114 checked tables and 191 tables by hand. Of the 72 tables without a marker, 50 need a declaration and 22 describe the state of work.

The initial survey on 27 December 2026 found 432 code blocks with a language mark. Only 18 lines included code from a file. Of the last 60 changes to `main` at that time, 46 changed a source file that a page names. Of these, 13 changed none of the pages that name the file.

- **A Person Can.** A contributor changes a declared value once, and each page that shows the value follows or fails its check. A reader runs an example of a guide as it stands on the page. A person reads the state of each plan item on the project board.
- **Source.** Architecture properties 1 and 6.
- **Done When.** A change of a declared value with no change of its page fails the Docs check, and the message names the page and the value. A broken example fails with its page and line. A pull request that changes a source file that a page names, with no change of that page and no stated reason, fails. The Docs check is a required check and passes on the merge group. Each reference page is generated, or a tool holds its tables against the source. The tables of the module map come from the source tree. No two source files state the same fact with no generator and no check between them. This page shows no status that a person wrote by hand.
- **Pull Requests.** The inventory of item 8 runs beside the work on the pages.
    1. **Docs Check on Each Landing.** Done. The Docs check is mandatory for each pull request and each merge group.
    2. **Generated Reference.** The table tool and the readers for the declared facts are complete. The readers cover the nine reference pages from the initial survey and other pages with declared facts. [Bound Tables](../development/code-conventions.md#bound-tables) gives the rules for each marker and the check. Each reader uses a declaration that the product reads or ships. A reader never infers a value from program behavior.

        Declare each remaining value before you bind its table. If two implementations declare the same fact, item 8 identifies the common declaration. Each reader must use that declaration.

    3. **Examples That Run.** Each code block of a guide comes from a file that a test runs, or the Docs check runs it. A block that shows output or a fragment carries a mark that says so, and the check reports the count of these marks. A block of commands that a person types carries the mark of a recipe, and the check holds each call of Caliper CLI in it against the declared commands and options.

        On 28 December 2026, the [example check](../development/code-conventions.md#bound-examples) found 69 blocks from tested files and checked 33 blocks on the page. It counted 95 recipes, 77 fragments, 52 output blocks and 126 blocks without a marker. It checks session commands against the registry. All 51 top-level Caliper CLI calls in 31 recipes matched the declarations from [Generated Command Surfaces](#one-command-path). No recipe had an unchecked call.

    4. **Change Bound to Its Page.** The Docs check reads which pages name each changed source file. A pull request that changes such a file and none of these pages gives the reason in a commit, with the trailer `Docs-Unchanged: <reason>`. The check keeps no second map, because each page already names its sources. The addition guides of `docs/development` are the first pages that the check binds, because new work starts from them: each guide names the source file of each of its steps, and the catch-up of item 7 confirms each step against the code.
    5. **State on the Board.** Each plan item names one issue, and the project board holds the state of that issue. The status column and the state sentences leave this page, and the Plan Rules change in the same pull request. A Migration State section of a development page stays, because it states a fact of the code that a check holds.
    6. **Board by Events.** Each pull request names the issues that it closes. The settings of the project board then move an item when its issue or its pull request closes, and the project owner turns these settings on.
    7. **One Catch-Up.** The corrections for the tables of item 2 are complete for each bound source. Item 3 corrects the examples that fail its checks. Each later change to a source includes the corrections that its checks require.
    8. **One Declaration in Code.** Where two source files state the same fact, one of them is its declaration. The other is generated from the declaration, or a check holds it against the declaration, and its text names the declaration. An inventory of these pairs comes first. For each pair it names the two places, the place that the product reads or ships, and what holds the two together today. A pair that an item of [One Command Path](#one-command-path) removes (Generated Command Surfaces, Errors to the Caller, Checked Input) stays with that item, and the inventory only counts it. Example: the data types of a frame section and their sizes stand in `sdk/c/include/caliper/live_net.h` and again in `sdk/python/caliper/_wire_frame.py`.

        The inventory also covers 75 tables by hand that need a common declaration. Each reason above a table names the source of the fact. Declare build and test inputs in presets or manifests. Give command options, agent presets and limits a registry entry or a constant at file scope. Declare interface fields, message types and fixture groups in schemas or declaration files. Then bind each table to the declaration that the product uses.

    9. **Generated Module Map.** A tool writes the tables of [Module Map](../development/module-map.md) from the source tree. The folder gives the layer and the module of a file, because the Layout check holds each file in the folder of its module. The files of one module that share one name form a component. The purpose of a component and its contract come from the comment at the top of its header. [Order of a File](../development/source-file-structure.md#order-of-a-file) requires that comment, with the owner of the state and the thread. The purpose of a component has its one place in that comment. Thus [Bound Tables](../development/code-conventions.md#bound-tables) gets one exception to its rule against facts from comments, in the pull request of the tool. The Docs check fails when the page differs from the output of the tool, and when a component has no purpose sentence. Text by hand stays on the page only where it explains what no source states.

        The component tables of the [file split list](#file-split-list) are a second copy of the owner and the thread. When File Splits closes, each table leaves this page after a read confirms that the header comment states both facts. The tool reads no table of this page. It reads the first comment of a file by its position, and Python gives the module docstring through its `ast` module. When item 5 of [Standard Formats and Tools](#standard-formats-and-tools) selects a parser for headers, the tool takes the comment from that parser. The map does not use the CMake file API, because the answer of that interface holds for one platform and one set of options. The map of a module starts when the product rows of that module in the file split list are on `main`.

        On 28 December 2026, the page had 374 lines and eight tables by hand. Of 732 product headers, 592 had a comment in their first three lines.

### One Command Path

Every state change becomes a command in `CommandQueue`, and one thread drains the queue. The actions that the app window still runs outside the queue become commands. These are the actions that item 7 names as direct, the Luau run controls and the run bar. Slow commands become jobs that report through one event stream, and Caliper Web reads the same snapshot as Caliper App. Today Caliper API, Caliper MCP, Caliper AI and Caliper Web already submit commands to the queue.

The command table generates the Caliper API reference, the Caliper MCP tools, the Caliper CLI verbs and the bindings of Caliper Py and Caliper JS. It writes optional values in a form that tool clients with single-type schemas accept. Tests submit commands to a headless session with no GPU window and wait for the event that proves the result.

When a behavior gets a command-level test, the same pull request removes its old test that starts the app or drives the scripted interface. Every sleep and numeric time limit leaves the tests, and interface tests exist only in `interface/` under `tests/`. Today the tests have 189 sleep calls, 79 lines with a numeric wait or time limit and 338,000 lines in total. Of the test files, 98 start a process and 21 use the scripted drivers. The suite has no target size, and its size is a result that this entry reports.

- **A Person Can.** A person pauses or opens an instrument from any client, and every client shows the result.
- **Source.** Architecture properties 4, 6 and 7.
- **Done When.** The project owner pauses and opens an instrument from the browser window, and the app window follows. The time scan, the retry scan, the interface driver check and the skip check of [Testing](../development/testing.md#design-checks) run in CI and pass. Each old test that fails on and off under the sanitizers has a replacement or a rewrite under the test design. The test part of the [file split list](#file-split-list) is complete. This page reports the new counts against those of today.
- **Pull Requests.** Each pull request that changes a behavior adds its command-level test and removes the old test of that behavior. Item 17 starts first, and item 18 comes after item 15. Both have the last numbers because issues name the other items by their numbers. Among the items that remove a class of fault, the work starts where the class has the most open issues. On 26 December 2026 the counts were 18 for a second path into the state (One Drain Thread, Controls as Commands, App Actions as Commands and Generated Command Surfaces), 16 for a dependence on time (Job and App Events and Registered Limits), 13 for a partial publication (Whole Publication), 9 each for a failure that does not reach the caller (Errors to the Caller), for input with no check (Checked Input) and for an object lifetime (Teardown and Stated Ends), and 3 for copied state (Frame Snapshot).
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
    11. **Generated Command Surfaces.** `registry/commands.toml` holds one row for each command. `tools/registry/registry.py` generates the descriptors, the [command reference](../reference/mcp-commands.md) with the callers of Caliper API, and the bindings of Caliper Py and Caliper JS. Caliper MCP and Caliper CLI build their tools and verbs from the descriptors. `tools/registry/registry.py --check` compares each generated file in CI. The invocations of Caliper CLI, with their options and the usage text, come from the registry in the same way. Until then the CLI tables stay by hand because the help text is inside `usage_text()`.
    12. **Registered Limits.** Each duration and each size limit in product code moves to `registry/limits.toml` with its source, or it goes. An inventory on 26 December 2026 found 290 fixed times in product code, and 220 of them name no source. Of the 290, 82 only pace work and 208 decide an outcome. Of the 208, a person or a caller sets 52, a named standard gives 24, 68 end a wait for another party, and 64 stand in for the product's own code. The 64 are of four kinds, and each kind has its rule. A wait for something that the product does itself becomes a wait for that event. A time that judges the speed of a GPU program decides no outcome, and the product shows the measured time as a number. A notice goes away by itself only where a named product does the same, and a notice with an error or an action stays until a person closes it. A rule that removes an entry after a time becomes a state: the entry stays until a person removes it or a stated condition holds. The project owner decided the rows whose change takes something from a person. A GPU program keeps its own rate where its author stated a time. A program with no stated time runs on each step and shows its cost as a number. The default time, the Slow badge, the warnings and the refusal of a stated time out of range go. A manifest or a message with the field still loads. A caller that checks a blueprint reads the measured time as a number, thus an agent keeps the signal. The hub list keeps its ended sessions up to the registered count, and no session leaves the list by the clock. An opened recording with no viewer still closes after a registered time, because that releases a resource that nobody uses. An error notice in a panel of a web page stays until the person closes it or the next action replaces it. The same rule holds for an error notice at the run controls. The stop of a GPU program that never ends stays as it is, with the GPU watchdog of Chromium as its registered source. The rows that change the wire protocol or the manifest format follow the version rules of the protocol. A CI check then fails on a literal duration outside the generated tables.
    13. **Errors to the Caller.** Each failure of a command, a load or a file operation reaches its caller as an error result or an error event with a registered code. No path reports success, keeps an old value or stays silent after a failure. An inventory in the first pull request lists each place that drops a failure, with the caller that does not learn of it. A test of each place gives the failing input to a session with no window and waits for the error. A message template that a reference page shows stands with its code in `registry/codes.toml`, and the code that refuses formats its text from that template. On 26 December 2026, nine open issues had this cause: [issue 253](https://github.com/sternbild-org/caliper/issues/253), [issue 255](https://github.com/sternbild-org/caliper/issues/255), [issue 258](https://github.com/sternbild-org/caliper/issues/258), [issue 288](https://github.com/sternbild-org/caliper/issues/288), [issue 319](https://github.com/sternbild-org/caliper/issues/319), [issue 325](https://github.com/sternbild-org/caliper/issues/325), [issue 408](https://github.com/sternbild-org/caliper/issues/408), [issue 509](https://github.com/sternbild-org/caliper/issues/509) and [issue 540](https://github.com/sternbild-org/caliper/issues/540).
    14. **Checked Input.** Each value that enters the product from outside is checked one time, at the place where it enters, against the range that the registry gives for its field. Such a value comes from a manifest, a wire message, a command argument, a file or an environment variable. A value out of range gets a refusal with a registered code, and the code behind the entry point reads the value with no second check. An inventory in the first pull request lists each entry point and each field with no check. A test of each field sends a value out of range and waits for the refusal. The registry holds the fields of each wire message with their types and ranges. It states the JSON fields with the keywords of JSON Schema, in the form of the argument schemas of `registry/commands.toml`. The codecs of the app, Caliper Py and Caliper JS take the fields from it, and the tables of the message reference pages come from it. A measurement on 27 December 2026 found 31 tables of the five message reference pages with no declaration to read, because their fields stand only in these codecs. On 26 December 2026, nine open issues had this cause: [issue 185](https://github.com/sternbild-org/caliper/issues/185), [issue 265](https://github.com/sternbild-org/caliper/issues/265), [issue 279](https://github.com/sternbild-org/caliper/issues/279), [issue 286](https://github.com/sternbild-org/caliper/issues/286), [issue 318](https://github.com/sternbild-org/caliper/issues/318), [issue 414](https://github.com/sternbild-org/caliper/issues/414), [issue 508](https://github.com/sternbild-org/caliper/issues/508), [issue 524](https://github.com/sternbild-org/caliper/issues/524) and [issue 546](https://github.com/sternbild-org/caliper/issues/546).
    15. **Old Test Conversion.** Each test that the earlier pull requests did not reach takes its form under the test design. One pull request holds a group of modules, with separate commits for each module, because each pull request requires a complete hosted run and a merge queue run. Each pull request first judges each case of its modules by the subjects of [Testing](../development/testing.md#subjects-of-tests), removes the cases with no subject and the repeats, and converts the rest. A test of a behavior submits the command of the control to a session with no window. A test that stays in the app activates each control by its name and waits for a published state. Pointer steps stay only in the interface tests whose subject is the input. Each numeric bound of a test gets its source in a comment, or a check of the result itself replaces it. Each test reads its port, its scale and its paths from the product, and the waits of one kind use one helper of the support library. The limit option of the acceptance drivers, the test limit of the Playwright configuration and the wait factor `CALIPER_TEST_TIMEOUT_SCALE` go. Each pull request lowers the counts of the scans.
    16. **Zero Counts and Base Removal.** When all five scan counts reach zero, the last pull request removes the base-commit comparison and reports the new counts on this page.
    17. **Test Files by Subject.** The [file split list](#file-split-list) gets a part for test inputs, under the same [file shape rule](../development/code-conventions.md#file-shape-unused-code-and-repeated-code) as product files. A row exists only after a full read of its input, and it gives each group of cases one of the three words of that part. A move changes no case. The case names and the assertion counts of each test target are the same before and after the move, on each platform. The test files of a module start when the product rows of that module are on `main`, and one merge commit holds one test input. A pull request holds one input or a group of inputs, because each pull request requires a complete hosted run and a merge queue run.
    18. **Test File and Test Run Counts.** This item waits for a decision of the project owner, and no check fails on either count before that decision. Two counts can show whether the test suite stays current with the code. The first is the count of product source files with no test file under [Test Files](../development/source-file-structure.md#test-files). The second is the count of product definitions that no test runs in a coverage run. When the work reaches this item, a pull request reports both counts on this page. The project owner then decides the form for each count: a check that fails when the count rises, a report with no failure, or nothing. The count of definitions holds product code only, because the diagnostic code of a test runs only when an assertion fails. The Mac coverage run of 27 December 2026 recorded no run for 6,341 of 39,776 definitions. Its table marks 3,387 of them as diagnostic code of test macros. Item 17 of [Enforced Boundaries](#enforced-boundaries) gives each definition of that run its reason first.

### Standard Formats and Tools

Where an established format, library or tool does a job, the project uses it and removes its own code for that job. This entry follows the entries that give each fact one declaration. The change is then a change of format and of tool, and no meaning changes. A format or a tool of the project stays only where no established one does the job. The inventory of item 1 then states the reason.

On 28 December 2026, the folder `tools/` held 7,996 lines of Python for the registry generators and 6,472 lines for the docs checks and readers. The boundary checks had 1,598 lines. These counts omit test files. The project already used established formats and tools at that time. The argument schemas of `registry/commands.toml` use the keywords of JSON Schema. The build settings are CMake presets. The pages include tested files with the Snippets directive, and mkdocstrings writes the Python reference. Ruff, Pyright, Vulture and Knip check the Python and JavaScript code, and Dependabot updates three kinds of pins.

Two parts of the project keep their own form:

- **The tensor path.** The local live protocol shares memory between two processes with no copy, and the frames of Caliper Net carry tensor bytes after a binary header. Both layouts are fixed in C headers. A general message format, such as Protocol Buffers, FlatBuffers or Cap'n Proto, replaces the encoding on the wire. That is a new protocol version for each client, and the JSON fields of a message gain nothing from it.
- **The layer and boundary checks.** The layer order holds for C++ includes, Python imports, web imports and link lists. Each established tool checks one language, and each would hold its own copy of the layer order.

The fields of this entry are:

- **A Person Can.** A contributor who knows JSON Schema, OpenAPI, CMake presets and MkDocs needs no page about a project tool. That contributor changes a command, a message field or a build setting with the standard tools. A person loads the description of Caliper API into a standard API tool.
- **Source.** Architecture property 10.
- **Done When.** Each folder of `tools/` has a row in the inventory, with the established tool that replaced its code or the reason that it stays. The registry check accepts a schema only as a valid JSON Schema document, and it fails on a keyword of the project. The validator of the app passes the official test suite of JSON Schema for each keyword that the registry uses. The OpenAPI document of Caliper API passes a standard validator. A reader of `tools/docs` reads a C or C++ header with patterns only for a fact that has no declared source. For each replaced tool, each fault that the project tool caught fails under the established tool.
- **Pull Requests.** One pull request replaces one tool, and it removes the project code for that job in the same change. Each replacement first proves the established tool on the faults that the project tool catches. One input with each such fault fails under both tools. A trial that shows a loss changes the row of the inventory to Keep, with the loss as the reason.
    1. **Inventory of Project Tools.** A table on a development page lists each folder of `tools/` and each format of the project. Each row gives the job, the line count, the established format or tool for that job, and one of three words. Replace means that the established tool takes the job. Format means that the declaration takes the established format and the project generator stays. Keep means that no established tool does the job, and the row states what is missing.
    2. **Command Schemas as JSON Schema Documents.** The argument schemas of `registry/commands.toml` become valid documents of JSON Schema draft 2020-12. The project keyword `$use`, with 355 uses on 28 December 2026, becomes `$ref` with `$defs`. The registry check validates each schema against the meta-schema of that draft. The validator of the app in `src/core/commands/schema.cpp` stays, because it returns the registered refusal codes. The official test suite of JSON Schema runs against it for each keyword that the registry uses, and the registry check rejects each other keyword.
    3. **Caliper API as an OpenAPI Document.** The registry generator writes an OpenAPI 3.1 document for Caliper API, with one path for each command and the argument schema as its request body. OpenAPI 3.1 takes a JSON Schema document as it stands. A standard validator checks the document in CI. The generators of the Caliper MCP tools, the Caliper CLI verbs and the bindings stay, because they form the public surface of each interface. The app serves the document only after a decision of the project owner.
    4. **Message Fields in the Same Schema Language.** Item 14 of [One Command Path](#one-command-path) declares the JSON fields of each wire message with the keywords of JSON Schema from its start. This item makes these declarations documents of the same form as item 2, with the same check. The binary header and the frame sections keep their declaration in the C header.
    5. **Docs Readers of C and C++ Headers.** Closed on 29 December 2026 with the word Keep. A trial compared the readers of `tools/docs` with a standard parser, tree-sitter, on 97 headers. Both gave the same 2,520 facts. The parser also found 12 rows that the project readers left out, and their correction is a separate pull request. The parser needed a recovery from a parse error in 26 headers, and the rules of each page still needed project code, thus the trial found no clear reduction of code. A page takes a fact from a declared source when one exists, such as a schema, the registry or the message definitions. When such a source arrives, the header reader for that fact goes. A reader that stays is compared with a different source where one exists. The tables that a tool writes into a page stay, because the app bundle and the repository show a page as text.
    6. **Product Text and Term Rules.** Product text stays in the code that shows it. A message catalog, such as gettext or Fluent, serves translation, and translation has no line in the user walk. The scan for retired terms on pages moves to a prose linter, such as Vale, if its trial reports each fault of the present scan. The scan of text in code stays, because a prose linter reads only the comments of a source file.
    7. **Pins and Build Settings.** Each configure, build and test setting of a workflow or of a recipe is a CMake preset. The workflow or the recipe names the preset. Each pinned version gets a row in the inventory with the tool that updates it. Dependabot stays for its three kinds of pins. A pin of an archive with a hash stays manual until an updater can write the hash, and its row says so.

### Watch

The MNIST demo has five instruments: Class Separation, Decision Boundary, Digit Occlusion, Spatial Robustness and Stroke Evidence. Class Separation, Stroke Evidence and Spatial Robustness are the acceptance set, and most of this entry exists. Each wait shows its current stage, and a view updates in place and never clears between two updates. Decision Boundary and Digit Occlusion get the same checks at the release. An instrument that fails a check leaves the demo list of that release.

The entry closes with full parity of Caliper App on the Mac and on Linux: each behavior of the app on the Mac works on Linux. On 29 December 2026, a read compared the 85 behaviors that this entry needs. Of these, 53 were on `main`, 11 were there in part and 21 were absent. A register of the Linux desktop app held 31 gaps on the same day, and drafts exist for most of them. A difference that stays comes only from the system, such as the installer and the GPU backend. One declared list names each such difference with its reason, and a check reads that list.

The entry ends with the first form of a presentation tool for teaching. Caliper App shows live demos and animations of a running model through a whole presentation, on the screen of the presenter and in a browser. The browser is on the same machine, or on a second machine through the [SSH tunnel](../python/network-streaming.md) of today, and the server still answers only on its own machine. Pages over a network without a tunnel belong to [Show to an Audience](#show-to-an-audience).

- **A Person Can.** A person watches Class Separation, Stroke Evidence and Spatial Robustness update live during training, in Caliper App and in Caliper Web, with no freeze and no partial draw. The person finds the same features on a Mac and on a Linux machine. The person presents the running model on a screen and in a browser, on the same machine or through the SSH tunnel of today.
- **Source.** User walk, step 2.
- **Done When.** The project owner watches the three instruments through a full MNIST training run and sees no freeze and no partial draw. The check holds in Caliper App and in Caliper Web, on the Mac and on the DGX Spark. The real-model acceptance suites of the three instruments pass on both machines. Each behavior of Caliper App on the Mac works on Linux or stands in the declared list of system differences. The project owner judges the first form of the presentation tool for teaching: the desktop app with live demos and animations that hold, on a screen of the person and in a browser, on the same machine or through the SSH tunnel of today.
- **Pull Requests.**
    1. **Live Session on Linux.** The Live page opens the MNIST demo on the selected session, and Caliper App opens its browser window as it does on the Mac. The display uses the GPU of the live stream, and a session with a late start keeps its identity.
    2. **Desktop Behaviors on Linux.** The menus, the function keys, the folder chooser, the action that shows a folder in the file manager and the pointer position at a press act as on the Mac. The app checks for a desktop session before it opens a window.
    3. **System Sensors on Linux.** The sensor feed gives the use of the processor and of the memory. It also gives the fan speed and the use, the temperature and the power of the GPU when the machine has these values. A value that the machine does not have shows as absent.
    4. **Caliper Viewer on Linux.** The separate viewer opens with its session picker and attaches to a local session or to a stream. It also writes an offscreen image and shows its statistics.
    5. **Desktop Package on Linux.** The archive has the contents and the local help of the Mac package. A test installs, upgrades, repairs and removes the app on a clean account. The public release of the archive belongs to [Open a Running Model](#open-a-running-model).
    6. **Frame Records on Linux.** The frame statistics, the latency log, and the image and the CPU time of a pen frame exist on Linux. The desktop GPU acceptance suites and the live pen suite of Stroke Evidence run on both systems.
    7. **Declared List of System Differences.** One file in `registry/` has a row for each difference, with the behavior, the two systems and the reason. The check of test reach reads the file. It fails for a test of a behavior that runs on one system only, unless a row names that behavior. A case of the check adds such a test with a row and without one.
    8. **Presentation Run.** A suite takes the steps of a presentation on both systems: a start, a change between the instruments, a reload of the browser page, an end and a new start. It proves by the order of the events that no view clears and that no draw is partial.

### Show to an Audience

A person who shows a running model gives an audience links to the session. That person is the presenter. Today a session listens on its own machine only, thus a browser on another machine needs an SSH tunnel. A viewer link exists, and a pick or a control value stays in its page ([Caliper API](../agents/http-api.md)). This entry makes links that work from outside the local network, for any number of pages, and that the presenter can change and end. The presenter runs the session on an own machine, thus the entry does not need the session containers of [Remote Run](#remote-run).

Each action in a window is one of three kinds, and the two kinds of state follow from them:

- **View change.** It needs only data that the session has. The view state is one for each window: its tab, its step, its camera and its selection. View state never writes session state.
- **Question.** It needs a new evaluation for one person.
- **Session change.** It changes the run or an instrument. The session state has one copy, and each window shows it.

The lead view is the view of the presenter: the tab, the step, the camera and the selection of that window. A page with Follow locked or with Follow on shows it. A link is the permission, and its level says which kinds of action its holder can take. The entry has no approval card and no sign-in. A session for an audience runs built-in demos only. This is fixed at the start of the session, and no link changes it. Thus the start of a run in that session needs no approval card. Each option of this entry is a setting that a command sets, thus a presenter or an agent can set it.

- **A Person Can.** A person shows a running model to an audience outside the local network. Each member opens a link in a browser, enters its code, needs no account, and watches the instruments update live. A member with Follow free looks at another instrument or another step. A member with an Ask link asks the model a question.
- **Source.** User walk, step 7.
- **Done When.** The project owner starts the MNIST demo and gives out links of the two levels. An audience of the size that the project owner names watches the three instruments of [Watch](#watch) through a full training run. The audience is outside the local network and sees no freeze and no partial draw. A command from a Read Only link is refused. A person with Follow free looks at another instrument and another step while the lead view stays. A person with an Ask link gets a private answer.
- **Pull Requests.**
    1. **State Scopes.** Each state of an instrument has a declared scope in the instrument format: session, window or question. The piece check refuses a write against the scope, and a test makes one such write for each scope. The reference and the authoring guide state the rules. An instrument with no declared scope keeps the present behavior, and each of its states is one value of the session.
    2. **Session Evaluation with No Window.** The session evaluates each current instrument itself, in turn, on the newest weights. The evaluation takes its pace from the session and never from a display. Each result goes into one store with one key: the run, the step, the input and the seed. A window shows a result with its step. A setting names the instruments that stay current, and a window adds no evaluation. A test opens and closes windows during a run, and it proves that the model evaluates as often as with no window. [Remote Run](#remote-run) uses the same evaluation.
    3. **Levels on a Link.** Each command has one class in the command table: view change, question or session change. The session checks the class at the one command door. A Read Only link permits view changes, and an Ask link also permits questions. A test sends one command of each class over a link of each level.
    4. **Links and Codes.** The presenter gives out, changes and ends links by commands, and no link permits these commands. The session makes each link and its code, and the session refuses a page that has no right code. A stop of the session ends its links. A test proves that a link alone shows nothing, and that a page with an ended link gets no further state.
    5. **Connection Outward.** The session connects out to a relay address from its settings. Thus no member of the audience needs a route into the local network. This is the first way into a session from outside that network, thus a review of the stream security comes before this item. A test opens a page that reaches the session through that address only.
    6. **Late Join, Reload and Many Pages.** A page that opens or reloads at any time shows the current state of the session. It shows each stored result of an instrument, also when it opens after the evaluation. The session keeps its pace with any number of pages, and a slow page goes to the newest state. A test holds one page back and reloads a second page during a run. It proves the results by the order of the events and not by a time.
    7. **Follow and Lead View.** The presenter sets Follow to locked or free, for one link or for all links. With Follow locked, a page shows the lead view. With Follow free, a person can turn Follow off in the page and choose its own tab, step, camera and selection. Follow on returns the page to the lead view. A test moves one page with Follow off and finds no change in the lead view.
    8. **Questions.** With an Ask link, an input that needs a new evaluation is a question. The inputs are the picks and the control states that a page sends today. The answer is private, and it has its own key in the store of item 2. An instrument reads a stored result and an answer with one call. One question runs at a time, in the order of the session. Each page has one open question, and a new question of a page takes the place of its open one. The presenter can pause the questions. A test asks one question from each of two pages with the same link, and it finds each answer only in its own page.

### Control from Any Window

One session owns the state. Each window is a remote of that session, and this holds for the app window and for each browser page. A window draws what the session publishes, and it sends commands. [Show to an Audience](#show-to-an-audience) gives a page the read side: the stored results, its own view and the questions. This entry gives each window the commands that change the session. Many independent sessions give the scale.

The app window gets the Follow switch that a page has. With Follow off, it keeps its own instrument, its own step in the history and its own selections. It then reads results that the session has. A window also keeps its size, its scroll position, its panel arrangement, its connection and its input in progress.

Two rules are the test of this entry. What a window looks at is its own, and it is a read of data that the session has. What a person does to the run or to an instrument is a command of the session, and each window shows its result.

Today Caliper App opens its instrument in a browser window, and the C++ runtime of the app, compiled to WebAssembly, draws the page with WebGPU. That window has the tab row and the status bar of the app window, and it shows the instrument of the app window. A press on a tab opens the instrument in both windows, and each window can answer the question about unsaved changes. The browser window sends its picks, its cursor changes and its control states to the session. It starts no evaluation of the model, and it draws the results that the app window computed. These include the results for its own controls and the results from before it opened. A person can draw on the pad of Stroke Evidence in both windows, and both show the same drawing and the same answer. The page bar of both windows has Run, Stop and Run Again. A run start from the browser window shows a card in both windows, and the person answers it in one of them. This entry adds the rest of the commands and the events to the browser window. It also adds the Follow switch to the app window, because today each window shows the instrument, the step and the selections of the session. Run control means start, stop, pause, resume, step, hold and scrub in both windows.

- **A Person Can.** A person pauses, steps and changes a parameter from the browser window or the app window, and each window shows the result. A person with a Collaborate link does the same from another machine. A person turns Follow off in the app window and looks at another instrument, another step or another selection of the same session.
- **Source.** User walk, step 4.
- **Done When.** The project owner controls the run from the browser only, and the app follows. With Follow off, the app window keeps its own instrument and its own step while the browser window asks the model. A collaborator changes a parameter, and each window shows it. The presenter gives the lead view away and takes it back. The check holds on the Mac and on the DGX Spark.
- **Pull Requests.** The first three items let a person ask the model each question of the MNIST demo from the browser page. They come first.
    1. **Page as a Remote.** The page of the person has the bars and the tab row of the app window. A press on a tab or on a control is a command, and each window shows the result. A pass of a window that gets no image from its display takes the tick of the session. A test proves that such a pass still runs a command and publishes.
    2. **Pen From the Page.** The drawing of Stroke Evidence is a part of the frame, and a stroke is a command of the person. The page draws, and both windows show the same drawing and the same answer. In a page with an Ask link, a drawing is a question of that page.
    3. **Run Start and Stop From the Page.** Run and Run Again start the run from the page, and the approval card of that start shows in the page. Stop stands where Run is, in both windows.
    4. **Follow Switch of the App Window.** With Follow off, the app window keeps its own tab, step, camera and selection. Follow on returns it to the lead view. A control that makes the model evaluate, the pen and the run controls are commands of the session in each window. A test turns Follow off in the app window. It proves that the other window keeps its view and that the model evaluates as often as with one window.
    5. **Session After a Reload.** A page sends its commands to the same session after a reload. A page spec reloads the page and then presses a control.
    6. **Page Bar Buttons and Text Entry.** Each button of the page bar that changes the session is a command from both windows. A name that a person enters in the page, such as the name of a new instrument, is a command with its text.
    7. **Collaborate Level.** A Collaborate link permits questions and session changes, thus its holder controls the run and the instruments. The presenter can give the lead view to a collaborator and take it back. A test sends one command of each class over such a link. It then gives the lead view to that page, and each window with Follow locked shows the view of that page.

### Remote Run

Today a training script on a Linux machine with CUDA streams to a Mac over an SSH tunnel. Caliper App and Caliper Web show the live run ([Network Streaming](../python/network-streaming.md)). This entry adds session containers. A session container runs one headless Caliper session on Linux, draws offscreen with Vulkan, and needs no display. An operator starts such a session on another machine and gives out its links, and nobody needs an account. The Collaborate link is the control of that session.

The session runs with no window object. Today the window class of the app owns the pass of a session, which applies the commands, reads the live data, evaluates and publishes. The item Session Evaluation with No Window of [Show to an Audience](#show-to-an-audience) takes the evaluation out of that class. This entry moves the rest of the pass into a session host of the runtime layer. Caliper App and a session container use the same host. Each container has its own memory limit, data volume, port and token, and a memory measurement sets how many sessions one DGX Spark holds. A review of what a container adds to the stream security comes before the first session container.

- **A Person Can.** A person watches, controls and shows a model that trains on a DGX Spark. The person uses the app over an SSH tunnel or a browser with a link to a session container.
- **Source.** User walk, step 6.
- **Done When.** Two session containers run at once on another machine, each with the MNIST demo, and a stop of one does not disturb the other. A person with a Collaborate link and no account controls one of them from a browser.

### Run History

A person records a run of a demo, and replays and scrubs it with no model at work. Today a page can replay a recorded stream of a training script ([Recording Replay](../web/recording-replay.md)). That file holds the values that the script sent, and no result that an instrument asked for. The store of [Show to an Audience](#show-to-an-audience) holds those results with their keys while the session runs. This entry adds the record on disk and a session that reads it. The restart from a checkpoint and the pin of a checkpoint stay in [Research Flow](#later-trajectories).

- **A Person Can.** A person records a run of a demo and opens it later. Each person with a link scrubs through its steps and sees the stored results, with no model at work.
- **Source.** User walk, step 8.
- **Done When.** The project owner records a full MNIST run with the three instruments of [Watch](#watch) and closes Caliper. A session container on a machine with no GPU then opens the record. Two people with Follow free scrub to two different steps, and each page shows the stored results of its step. The session runs no evaluation.
- **Pull Requests.**
    1. **Recording Format Trial.** One trial decides whether the record of a run can be Arrow or the file of Rerun. It comes before the project writes a new format of its own. The trial writes the stored results of one MNIST run in both, reads them back, and compares each key and each value. The result names the format or states what both lack.
    2. **Record of a Run.** The stored results go to disk with their keys. A test records a run, opens the record in a new process, and finds each key with the same values.
    3. **Replay.** A replay session publishes the stored results and evaluates nothing, and each page draws them. With Follow free, each person scrubs the own step. Questions are off, because no model runs. A replay needs no GPU, and the design note of this item says what a session container must not draw for that. A test replays a record on a machine with no GPU and finds no evaluation.

### Hosted Sessions

A person with no install starts a session on a hosted machine from a browser. The session container of [Remote Run](#remote-run) is the session, and the links of [Show to an Audience](#show-to-an-audience) are its permissions. This entry adds the sign-in and the start by the person. Until the release, a hosted session runs only the built-in demos and the recorded runs of [Run History](#run-history). A hosted session with a script of a person belongs to [Research Flow](#later-trajectories).

- **A Person Can.** A person signs in from a browser and starts a built-in demo or a recorded run on a hosted machine. The person then shows it to an audience with a link.
- **Source.** User walk, step 9.
- **Done When.** The project owner signs in from a browser on a machine with no Caliper. The project owner starts the MNIST demo and one recorded run, and gives out a link to each. A start with no sign-in is refused, and a start of another script is refused.

### One Name per Concept

Each concept gets one name in the code, the commands, the formats, the docs and the interface. Workspace replaces project, and session means only the state of one open workspace. The terms panel, view, piece, program, entity and primitive overlap, and they become fewer concepts. Blueprint format 5 comes with a reader for format 4. The names registry, `registry/names.toml`, defines each term and each retired word. Older names such as project and widget remain in files and types, and `python tools/registry/registry.py --retired-uses` lists each file that still uses a retired word.

Each MNIST piece keeps one version in the tree, and the demo blueprints pin that version. Blueprint format 5 comes later, and its script converts these blueprints. Test names state behaviors in the words of the [Glossary](../reference/glossary.md). A jscpd run on 19 December 2026 found 37,600 repeated lines. About 29,000 of them were in the numbered copies of the MNIST pieces, and the tree no longer holds these copies.

The pull requests of this entry have two groups. The first group comes before Watch, and it holds the names that Watch and Control from Any Window need and the single version of each piece. The second group runs beside the entries from Control from Any Window on, and it holds the wide renames and the repeated-code scan.

Watch and Control from Any Window give a person something to use, and they do not depend on the wide renames. The wide renames, such as Code Identifiers, Wire Names and Blueprint Format 5, touch most files and stop other merges while they run. Thus each wide rename lands alone, between two entries of the walk. The other items of the second group run beside those entries.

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

### Open a Running Model

Today a one-command install places Caliper App on Apple Silicon macOS, and a Linux machine with CUDA runs the producer of a session ([Installation](../introduction/installation.md)). This entry makes one release for Mac and Linux. It is the release of the install and of the MNIST demo with the entries above. Caliper builds, tests and ships on Linux on arm64, with a Caliper Py wheel. The release has no Linux build for x64. A local live session on Linux arm64 uses POSIX shared memory. The attach of a script stays as it is today, and more of it belongs to [Research Flow](#later-trajectories).

- **A Person Can.** A person installs Caliper on a clean Mac or a clean Linux machine with one command and opens the MNIST demo.
- **Source.** User walk, step 1.
- **Done When.** The Beta release installs on a clean account on a Mac and on a Linux machine. The MNIST demo then reaches live instruments with no source build.
- **Pull Requests.**
    1. **Caliper Py Wheel for Linux Arm64.** The Linux Wheel workflow builds the [wheel](../development/setup-and-build.md#linux-arm64-wheel) on a published release or a manual run. A clean container installs it without a checkout or build tools, imports the three native modules and runs MNIST with `--mode none`. The workflow keeps the wheel as a run artifact. The [Linux CUDA producer](../introduction/installation.md#linux-cuda-producer) still builds from source.

## Later Trajectories

A later trajectory gets entries when the trajectory before it ends. The later trajectories follow in this order:

1. **Research Flow.** A person works with an agent on a model of their own. This trajectory takes steps 3 and 5 of the user walk, and it has four parts:
    1. **Own Training.** A person attaches a training script of their own, beyond the attach of today. A hosted session then also runs a script of a person.
    2. **Ask and Approve.** A person asks the agent in the side chat for a new instrument on the running model, and the agent builds it. The person approves its card at any later time and sees the instrument with live data. Each approval card shows in the app window and in the browser window, and a decision in one closes it in the other. The side chat works in the browser window too. It checks an agent edit of a blueprint before the person answers its permission request. When a person accepts a preview, the app compares the edit count and a text digest, and it refuses a changed preview. An instrument launch from an origin under review waits on its own approval card. An agent also reads and sets the camera of a new scene before a person sees it ([issue 1006](https://github.com/sternbild-org/caliper/issues/1006)).
    3. **Keep and Reuse.** A person saves the instrument that the agent built, from Caliper App or from Caliper Web, and opens it on a new run ([Saved Instruments](../builder/saved-instruments.md)). A person also scrubs to an earlier step with weights and asks the model of that step a question. The items that load weights start with one proof: a paused MNIST run loads a kept checkpoint, answers a question, and then continues with its newest weights. After that proof come the interval between two checkpoints, the pin of a checkpoint and a step bar that marks the steps with weights. The restart of a run from a checkpoint and stored samples of a generative model follow. The person or the script chooses the interval. The three limits that bound the checkpoints of today have no named reference, and this part decides them ([Managed Runs](../agents/managed-runs.md#finished-runs)). An answer stays in the store when the weights of its step are gone.
    4. **View in a Notebook.** A person sees a live instrument in a notebook, beside the code of the model.
2. **General 3D Scene.** A person and an agent draw general 3D scenes from the tensors of a running model: shapes, meshes, splats, volumes, and whole scenes with a hierarchy, materials and imported files. The work has two groups, each in this order:
    1. **Draw Kinds for Tensors.** Instances of built-in shapes (box, ellipsoid and arrow) come first, with a pose for each instance. A mesh with one fixed light comes next. The same light then applies to `surface` and to instances, and a mesh can have instances. Gaussian splats follow, and then textures from tensors on a mesh and on a surface. Volumes come last, first as slices and then with ray marching.
    2. **Scene System.** A transform hierarchy along the entity path comes first. Cameras and sensors then become objects of the scene, and a person can look through a scene camera. Materials, lights as objects and shadows follow. The import of scene files starts with glTF, and USD comes only for a real need. Skeletal animation has playback only. Large scenes come last, after a measurement shows the need.

Product benches are deferred and have no place in this order. One is named:

- **Language Model Bench.** The same walk runs on language models from Hugging Face model folders.

## Outside the Plan

This work has no entry and no trajectory:

- Windows work beyond the current core build in CI.
- A Linux release for x64. The real-model gate needs a machine with a GPU, and the project has no such x64 Linux machine.
- Sharing, but for the links of [Show to an Audience](#show-to-an-audience).
- Marketplace features.
- Any idea with no line in the user walk. Such an idea is a GitHub issue.
