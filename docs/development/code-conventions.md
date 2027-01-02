# Code Conventions

These rules state how production code is written in every language of Caliper. They apply to new and changed code. [System Architecture](system-architecture.md) gives the structure that the rules follow, [Source File Structure](source-file-structure.md) gives the rules for one file, [Testing](testing.md) gives the rules for tests, and [UI Principles](ui-principles.md) gives the rules for the interface.

## Naming

Every product surface uses one canonical name in documentation: `Caliper <Surface>`, plus **Instrument ABI** as part of **Caliper SDK**. Use the canonical name on first mention per page, in headings, navigation titles, the glossary, and `README.md`. After the first mention on a page, an unambiguous short form such as `the app` or `the package` is valid in prose.

Acronyms appear only inside their canonical surface names. The acronyms `SDK`, `ABI`, `MCP`, and `CLI` appear only in **Caliper SDK**, **Instrument ABI**, **Caliper MCP**, and **Caliper CLI**. The acronym `API` appears only in **Caliper API**, and `LIB` never appears in prose, headings, titles, or diagrams. Code identifiers keep the convention of each language rather than the prose name.

The repository defines canonical names once in `registry/names.toml`. [Naming](../reference/naming.md) is the generated reference for product surface names, code names, identifier separator rules, shared constants, and retired words. `tools/registry/registry.py` validates every entry, checks listed copies, and generates constant files and documentation tables from that file.

One term names one concept in code, commands, formats, docs and the interface. `registry/names.toml` decides each term, and `tools/registry/registry.py` generates the Terms table of the [Glossary](../reference/glossary.md#terms) from it. A new term goes into the registry before code uses it. The thing that a person opens in Caliper App is an instrument, and its kind is `library` or `blueprint`. An instrument id has the form `ai.caliperapp.<name>`, and Caliper Py keeps the import name `import caliper`.

Each retired word in the registry has the term that replaces it. The scan reads the text files that Git tracks, tests included. A word with the rule No Use has no use outside its allowed paths, which list the files that keep the word by design, such as a test that checks the refusal of an old key. `tools/registry/registry.py --check` fails on any other use.

A word with the rule No New Use still has uses that the rename items of the plan remove. `tools/registry/registry.py --check-retired` counts the uses of each name at the base commit and in the tree, and it fails when a count rises. Thus a new use fails, and a move, a split or a removal passes with no registry edit. `tools/registry/registry.py --retired-uses` lists the remaining uses and their files. When the uses of a word reach zero on main, the rename removes `renaming = true` from its entry, and the word gets the rule No Use.

The scan omits a generated block only if it reads all sources and [verifies the block](#bound-tables) in the same run. In both trees, the scan counts prose outside the block, checked tables and tables by hand.

## Domain Vocabulary

Every header, command descriptor, schema, and documentation page uses one term per concept. The [Glossary](../reference/glossary.md#terms) gives the one name and the meaning of each concept, such as piece, program, entity, panel, stream and camera. Its Terms table comes from `registry/names.toml`, thus this page holds no copy of it.

### `FeedStore` and `DrawFeed`

Keep `caliper_host::FeedStore` and `caliper_draw::DrawFeed` distinct despite their similar names. `FeedStore` (`src/core/stores/feed_store.h`) is a thread-safe per-channel ring buffer behind `caliper.feed.v1`. OS sensor threads (`src/core/platform/feed_provider_mac.mm` and `src/core/platform/feed_provider_win.cpp`) push `f32` samples into `FeedStore`. Each channel guards its ring with its own mutex, and `FeedCatalog` (`src/runtime/catalog_providers/feed_catalog.h`) exposes channels to blueprints.

`DrawFeed` (`src/runtime/draw/draw_host.h`) is a frame-thread interface for `SceneView` (`src/runtime/live/live_scene.h`). It supplies `PanelProgram` instances, cursor resource versions, packed parameters, and selection entries for each frame. `DrawHost` (`src/runtime/draw/draw_host.cpp`) implements `DrawFeed` for blueprint programs, and `ScenePieces` (`src/runtime/draw/scene_pieces.h`) implements it for built-in scene shapes and marks.

## File Placement and Includes

The layers of [System Architecture](system-architecture.md#layers) decide where a file goes and what it can include. Each of the eight layers has a folder under `src/`. [Migration State](system-architecture.md#migration-state) gives the current state of each architecture property. [Extension Rules](system-architecture.md#extension-rules) give the place of a new file, a generated table and an OS file. [Test Structure](testing.md#test-structure) gives the folders of tests. These rules apply to new and changed code:

- **OS conditions.** New shared code adds no OS conditions, and every change builds on macOS and on Windows.
- **C++ includes.** [Header and Source](source-file-structure.md#header-and-source) gives the include rules of a file: the order, the path of a project header, forward declarations and the headers that a layer allows.
- **Python imports.** Only modules in `caliper.agent` can import that package or its modules. The interpretation package `caliper.interp` sits above the base modules of Caliper Py. It can import them, but they cannot import it. The base includes `caliper/__init__.py` and all modules outside these two packages. These rules keep optional dependencies out of base imports.
- **TypeScript imports.** Caliper Web imports Caliper JS by the package name and an entry point in the `exports` map of `sdk/js/package.json`. A relative path can reach a private file, thus the check rejects it even for types. No file in `sdk/js/` can import from `web/` because the elements also run in notebooks and standalone pages.

### Current Build Boundaries

The builder modules in `src/core/` use `caliper_programs` and `caliper_subprocess` without a window or an agent. The blueprint module declares `LuauChecks`. The program and session libraries have no link to the Luau compiler.

Each host passes `LuauChecks` to `Session::open` and to blueprint validation. The session keeps the same source and lint functions for all commands. Core tests and the development host supply format checks for fixture sources. Runtime hosts supply the Luau compiler.

`src/app/builder/` holds the UI integration layer between the headless builder session and the ImGui window of the app. Its components cover `app_session.cpp`, `blueprint_page.cpp`, `app_providers.cpp`, `approval_cards.cpp`, `chat_pane.cpp`, `side_chat.cpp`, `inline_chat_surface.cpp`, `agent_settings.cpp`, `builder_pane`, and `runs_pane`. Keep pure blueprint, command, catalog, and session logic in `src/core/`, and keep ImGui rendering and frame-loop integration in `src/app/builder/` and `src/runtime/blueprint_runtime/`.

Under `src/`, `src/protocol/net/`, `src/compute/gfx/`, and `src/runtime/scene/` include no `pages`, `builder`, `live`, `blueprint_runtime`, or `embed` headers. Both `src/runtime/renderer/` and `src/app/api/` use headers from `src/compute/live/`. The embed core and the tensor bridge use the renderer interfaces. The platform files in `protocol` implement the path and process interfaces in `base`. No two modules in the same layer include each other. [Module Dependencies](system-architecture.md#module-dependencies) lists the directions that CI checks within each layer.

`caliper_gfx` and `caliper_scene` compile both as native C++17 and with Emscripten for WebAssembly. The producer in `src/compute/producer/` uses `src/compute/gfx/`, `src/compute/programs/`, and `caliper::wgsl`, and never GLFW windows, ImGui, `libcaliper`, or the LibTorch C++ binary interface.

The top `CMakeLists.txt` defines four link tiers under `src/`:

1. **Instrument host (`caliper_host_lib`)** checks manifests, negotiates services and loads instruments. The separate `caliper_stores` target keeps DuckDB types private. The `caliper_jobs` target uses `caliper_crash_guard`.
2. **Portable headless subsystems (`caliper_net`, `caliper_api`, `caliper_gfx`, `caliper_scene`):** Depend on no window chrome or ML runtime, so headless tests and `web/wasm/` compile them directly.
3. **Platform core (`libcaliper`):** Joins `caliper_host_lib`, `caliper_tensor_bridge`, `caliper_net`, `caliper_scene`, `src/runtime/live/`, `src/runtime/embed/`, and the OS renderer backend (`caliper_metal_backend` or `caliper_vulkan_backend`). The targets `libcaliper`, `caliper_embed`, `caliper_wire`, and `caliper_live_ownership` expose `sdk/c/include/` (which holds `sdk/c/include/caliper/embed.h`), while `caliper::sdk` exposes only `sdk/instrument/include/`. The `caliper_sdk_install` test (`tests/install/sdk_install_probe/`) verifies that instrument code cannot include `caliper/embed.h`.
4. **Caliper App (`caliper`):** The target compiles `src/app/main.cpp` and the source files in `src/app/application/`. It links `libcaliper`, `caliper_sternbild_ui`, UI chrome widgets, and optional builder host libraries (`caliper_builder_session`, `caliper_blueprint_runtime`, `caliper_api_session`, and `caliper_catalog_providers`).

Two scripts check host hygiene. CI checks instrument names. The Windows include check runs on request.

- **`tools/boundaries/check_windows_includes.py`:** Preprocesses every Windows translation unit on macOS with Clang for `x86_64-pc-windows-msvc` and `-nostdinc`. It fails if Windows code reaches a macOS-only or POSIX-only header (`unistd.h`, `dlfcn.h`, `pthread.h`, `sys/mman.h`) or non-MSVC extensions.
- **`tools/boundaries/check_app_names_no_instrument.py`** checks host literals in the merge run. [Package and Boundary Tests](testing.md#package-and-boundary-tests) gives its scope.

## File Shape, Unused Code and Repeated Code

Property 9 of [System Architecture](system-architecture.md#architecture-properties) applies to product code and tests alike. These rules apply it:

- **File shape.** [Unit of a File](source-file-structure.md#unit-of-a-file) decides what one file holds, and [Split of a File](source-file-structure.md#split-of-a-file) gives the findings that start a split. The reviewer checks each file against both.
- **Unused code.** Vulture checks Python and Knip checks TypeScript for the unused code of property 9. A check confirms that every source file under `src/` belongs to a CMake target.
- **Repeated code.** One piece of logic exists in one place. jscpd scans product code and tests and lists each new repeated block in the pull request. The reviewer decides each block: it moves to one shared place, or it stays with a stated reason, such as two tests that read better with their setup in view. The scan has no numeric threshold, because a count of repeated lines does not tell a harmful copy from a clear one.
- **Reach of checks.** A check builds or runs each part that the repository declares. Each CMake preset builds in a CI job. Each test belongs to the [Merge Run](testing.md#merge-run) or to the local real-model gate. Each build output names every input file that it copies or reads, thus a changed input builds it again. Each link of the site and the docs resolves in a check. A part that no check reaches gets a check or goes, because nobody knows whether it works.

[CI](ci.md#unused-code) checks for unused code. [Enforced Boundaries](../roadmap/plan.md#enforced-boundaries) covers the file splits. [One Name per Concept](../roadmap/plan.md#one-name-per-concept) covers jscpd. A change adds no unused file and copies no existing code.

Use one `[[vulture]]` row in `tools/ci/unused_code.toml` for each unused Python constant that the project keeps.
Give its `Name`, source `File`, `Class`, `Reason` and `Caller`. If no caller exists, say why.
The check fails if the module no longer defines the constant or Vulture no longer reports it.
Remove the row when you remove the definition or add a caller.
A reason cannot suppress an unused import, unreachable code, a Knip error or a CMake membership error.

## State Changes and Threads

Every state change of a workspace or of the app goes through a command, as [Command Path](system-architecture.md#command-path) describes. New code adds no other path. A button, a Luau control, a Caliper API route and an agent tool all submit a command.

New code keeps the thread rules of [Threads and Data Flow](system-architecture.md#threads-and-data-flow). A new background result reaches the frame thread through the command queue or the event stream. Work that the frame thread does not do runs in a job, and the interface shows the progress of the job. [Data Flow and Threads](data-flow-and-threads.md) gives the owner of each thread.

These rules hold for each thing that a second thread, process or test can see:

- **Whole publication.** An object, a file or a state becomes visible in one step, after it is complete. A constructor finishes before its object enters a shared list. A file that a second process reads appears through a write to a new file and a rename, which POSIX defines as one atomic step. A control accepts input only after the draw that shows it complete. The reason is that a reader cannot tell a partial state from a final one.
- **Completion signal.** A reader waits for the event, the version or the line that marks the state complete. It does not act when the object first appears.
- **One stated end.** Each run, stream, connection, worker and job has one owner. The owner ends it with one explicit message or state that carries the reason, such as a normal end, a shutdown or an error. The other side never concludes an end from silence, a lost connection or an empty queue. The reason is that a lost connection and a finished run need different reactions. [Wire Protocol](../reference/wire-protocol.md#close-codes) gives the reasons and the close codes of a stream.
- **Bounded lifetime.** A worker ends when its owner ends it or when its work is complete, and it keeps no owner alive after that.
- **One mechanism.** One shared helper serves each of these rules in each language. A change that needs such a step uses the helper, or it adds the helper and moves the existing cases to it.

## Error Handling and Refusal Codes

Each failure of a command, a load or a file operation reaches its caller. It arrives as an error result or an error event with a registered code. No path reports success, keeps an old value or stays silent after a failure.

No C++ exception crosses a public header. Public functions in `src/core/` and `src/runtime/draw/` never throw C++ exceptions. Functions return plain value structs whose empty `code` field denotes success, thus callers handle failures uniformly across C++, Caliper MCP, Caliper API, and WebAssembly.

General builder interfaces return `caliper_builder::Error` (`src/core/error.h`) with `code`, `message` and `where`. An error can also include a `job` ID or the current `session` for a stale cursor. `code` is a stable lowercase dotted identifier, `message` is one plain English sentence, and `where` locates the fault (`panel[2].bind.y`, `line:column`, or filename). Piece validation, WGSL compilation, and draw-runtime calls return `caliper_builder::programs::Verdict` (`src/compute/programs/reflection.h`), which adds 1-based `line` and `column` fields (0 when absent). Across Instrument ABI, `sdk/instrument/include/caliper/caliper.hpp` catches every C++ exception at the boundary and reports it through `caliper.log.v1`.

Every refusal code uses the lowercase `domain.reason` form with ASCII letters, digits, and underscores. The repository defines every domain prefix and refusal code once in `registry/codes.toml`. [Refusal Codes](../reference/refusal-codes.md) is the generated canonical list of active prefixes, codes, sources, and retired entries. `tools/registry/registry.py` validates every entry, checks code copies and unregistered literals, and generates that reference page.

## Instrument ABI Epochs and UI Tokens

Caliper versions Instrument ABI, service revisions, Caliper SDK, instruments, and stored data separately, as [Compatibility and Epochs](compatibility-and-epochs.md) specifies. [Instrument ABI Hygiene](compatibility-and-epochs.md#instrument-abi-hygiene) gives the rules for each type that crosses the contract boundary. [Instrument ABI Epoch and Service Revisions](compatibility-and-epochs.md#instrument-abi-epoch-and-service-revisions) and its [Growth Rules](compatibility-and-epochs.md#growth-rules) give the scope of the epoch and the rules for service revisions. A feature promotes into core only after a second instrument needs it.

All host chrome and instrument layouts follow [UI Principles](ui-principles.md), which give the visual direction and the text rules of the interface. Every host theme color reads from `sternbild_tokens.h` (pinned to `design-v2.1.0` in `cmake/SternbildTokens.cmake`). `src/runtime/ui/sternbild_theme_colors.inc` maps tokens into `sternbild::col`, and `sdk/js/colors/palette.gen.ts` mirrors them for TypeScript.

`tools/colors/check_theme_colors.py` scans `src/runtime/ui/sternbild_theme.h`, `src/runtime/ui/sternbild_theme_colors.inc`, `src/runtime/ui/sternbild_theme.cpp`, and `src/runtime/ui/sternbild_fonts.h`. It fails on any raw color literal outside the single `// BEGIN colours without a token` ... `// END colours without a token` block, and it runs `tools/colors/shared_colors.py --check` to verify every generated color copy.

## Limits, Behaviors and Permissions

Every limit, threshold, default and rule in the repository has a stated reason. This holds for product code, tests, workflows, tools, the structure and the reference pages alike. These rules decide each case:

- **Reason.** A reason is a measurement, a published reference or a real constraint. A measurement names its run or its data. A published reference is a platform guideline, a standard or a named production application. A real constraint is a fact of a platform, a machine or a cost, such as the job limit of the CI service.
- **No reason.** Existing code is not a reason, and a second file that does the same is not a reason. The age of a rule, an earlier choice with no record and the words "to be safe" are not reasons.
- **Purpose.** A limit serves one stated purpose, and the purpose decides its form. A guard against a job that never ends is not a bar for speed, and one value does not serve both.
- **Place.** The reason stands beside the value. An entry of `registry/limits.toml` names it in its `source` field, a workflow or a build file names it in a comment, and a reference page states it in a sentence.
- **One rule.** One kind of value follows one rule in every place. When two places need different values, each value has its own reason.
- **Removal.** A value or a rule with no reason goes. A pull request that changes a file removes each such value in the part that it changes, or it records the reason. The [Plan](../roadmap/plan.md) gives the items that remove the others.
- **Conflict.** A measurement overrules a reference, and a reference overrules a habit. When a reference conflicts with a measurement or with the product, the pull request states the conflict before code works around it.

A limit, a default, a timeout or a visible behavior in the product copies a named production reference, such as a platform guideline or a well-known application. The `source` field of each entry in `registry/limits.toml` names that reference or the measurement behind the value. Code invents no number, folder or timeout.

Protocol and interface code has no time threshold. A wait ends on the event that it waits for, and a slow computer gives a slow result, not a failure. A new protocol message or interface element adds no deadline, countdown or expiry. Older code still has some of these waits, and a change to such code removes them.

These rules decide the form of each duration in the product:

- **Own work.** A wait for something that the product does itself becomes a wait for that event.
- **Speed.** A time that judges the speed of a GPU program decides no outcome. The product shows the measured time as a number.
- **Notice.** A notice goes away by itself only where a named product does the same. A notice with an error or an action stays until a person closes it or the next action replaces it.
- **List entry.** An entry stays until a person removes it or a stated condition holds. No entry leaves a list by the clock.

A registered time can release a resource that nobody uses, such as an open recording with no viewer.

Only a person grants a lasting permission. No command, Caliper API route, agent tool or agent file write sets a permanent permission rule. A person sets one on an approval card, in the settings of the app, or in `agent-permissions.json`.

[Change Scope](development-practices.md#change-scope) in Development Practices gives the scope of a change and the place of a defect outside the task.

## Thread Safety Annotations

A comment such as "guarded by `mu_`" is a rule that no tool checks. Clang Thread Safety Analysis checks it. `src/protocol/base/thread_safety.h` gives five macros:

- **`CALIPER_GUARDED_BY(owner)`:** On a member that code reads and writes only with the mutex held, or only on the thread of a role.
- **`CALIPER_REQUIRES(owner)`:** On a function that its caller runs under the mutex, or on the thread of the role.
- **`CALIPER_CAPABILITY(name)`:** On a type that members can depend on, such as the thread role.
- **`CALIPER_ASSERT_CAPABILITY(role)`:** On a function that checks at run time that its caller has the role.
- **`CALIPER_NO_THREAD_SAFETY_ANALYSIS`:** On a function that the analysis cannot follow.

A member that belongs to one thread with no mutex depends on a thread role, the type `ThreadRole` of `src/protocol/base/thread_role.h`. The owner of the members holds one role. Each public operation of the owner calls `check`. The first call binds the role to its thread, and a later call on another thread throws the code `thread.not_owner`. A private function has `CALIPER_REQUIRES` and makes no check, thus a function that runs for each vertex has no cost. A destructor makes no check, because an exception there ends the process. A public accessor of an owner returns a value, because its caller could read a reference later with no check.

A source in `CALIPER_THREAD_SAFETY_SOURCES` of the top `CMakeLists.txt` compiles with `-Werror=thread-safety` on macOS. An access to a guarded member outside its mutex then fails the build, with the limits below.

The analysis follows `std::mutex` with `std::lock_guard`. It does not follow `std::unique_lock`, the predicate of a condition variable, or a lambda that runs under its caller's lock. Give such a lambda `CALIPER_REQUIRES`. Mark a function that waits with `std::unique_lock` with `CALIPER_NO_THREAD_SAFETY_ANALYSIS` and a comment that names the mutex. The analysis does not check constructors, destructors, functions with that mark, or a pointer to a guarded member after the unlock. It checks the locks in the code of one process. It does not see an order between two atomic words, a member that belongs to one thread and has no role, or shared memory between processes.

The network receiver (`src/runtime/live/live_net_source.mm`) is the first annotated source. The vector surface (`src/runtime/interface_engine/ui_vector.h`) is the first owner of a thread role. Its target `caliper_ui_vector` compiles with `-Werror=thread-safety` where Clang builds it. To add a module, annotate the members that its comments already name as guarded. Then add the source to the list and resolve each report. The list reaches the sources of targets that the top `CMakeLists.txt` creates. A source of a target in a subdirectory needs the same properties in that directory's `CMakeLists.txt`.

## Source Comments and Hygiene

Every file opens with a comment. [Order of a File](source-file-structure.md#order-of-a-file) gives its content, and [State and Ownership](source-file-structure.md#state-and-ownership) gives the forms of an owner and a thread in a comment.

Source files, comments, tests, commit messages, and documentation hold no sprint numbers, milestone tags, branch names, or ticket IDs. They hold no personal names, email addresses, or local paths. No clinical or patient data enters the repository. A request that code or a test sends to an outside service carries no personal name or email address. Describe the current implementation directly rather than historical diffs.

## Generated Files and Manual Mirrors

The first comment in a generated native header states its purpose before the generator notice.
Never edit generated artifacts by hand. Update the canonical source file, run its generator script, and commit both in the same pull request. CI checks every generated artifact for drift. Code holds no raw literal of a value that the registry defines, and it reads the generated constant.

<!-- by hand: The other generators have no common declaration for inputs, commands and outputs. -->
| Canonical Source | Generator and Check Command | Generated Outputs |
|---|---|---|
| `tools/colors/shared_colors.json`, `cmake/SternbildTokens.cmake` | `python3 tools/colors/shared_colors.py --write` and `--check` (also run by `tools/colors/check_theme_colors.py`) | C++ (`src/gpu/colormaps/colormap_coeffs.h`, `src/gpu/colormaps/colormap_tables.h`, `src/core/blueprint/colormaps.cpp`, `src/runtime/ui/sternbild_theme_colors.inc`, `src/runtime/scene/scene_palette.h`), TypeScript (`sdk/js/colors/palette.gen.ts`, `sdk/js/colors/colormaps.gen.ts`), HTML token blocks (`web/src/page/index.html`, `web/src/blueprint/index.html`), Python (`sdk/python/caliper/_colors_gen.py`) for all 16 colormaps, Sternbild v2 tokens, and the categorical palette |
| `src/gpu/shaders/`, `src/gpu/shaders/manifest.json` | `python3 tools/shaders/generate.py` and `--check` (uses `tools/shaders/naga-driver/`) | `src/gpu/shaders/generated/` (WGSL, MSL, SPIR-V headers, `uniforms.h`, `programs.h`, `programs_metal.h`, `programs_vulkan.h`, `programs_webgpu.h`, `programs.json`) |
| `src/compute/programs/piece.h`, `src/compute/programs/pieces.h`, `src/compute/programs/piece_checks.cpp`, `src/core/blueprint/schema/caliper-blueprint-v4.schema.json` | `python3 tools/docs/generate_piece_reference.py --write` and `--check` | [Piece Format](../reference/piece-format.md) (`docs/reference/piece-format.md`) |
| `pyproject.toml`, `.gitmodules`, `cmake/Dependencies.cmake`, `sdk/js/package.json`, `web/wasm/emscripten-version.txt` | Built during `mkdocs build` through `mkdocs-gen-files` (`docs-theme/gen_packages_reference.py` and `tools/docs/generate_packages_reference.py`) | [Packages and Dependencies](../reference/packages-and-dependencies.md) (generated at build time, not committed) |
| `sdk/js/`, `web/src/`, `web/wasm/` | `python3 tools/package/build_web.py` (`--check`) and `python3 tools/package/build_wasm.py` (or `tools/package/fetch_wasm.py`) | `sdk/python/caliper/_web/` (five committed TypeScript bundles, plus git-ignored `caliper-views-loader.js`, `caliper-views.js`, `caliper-views.wasm`, with `sdk/python/caliper/_web/blueprint.html` embedded by CMake) |
| `tests/commands/wgsl_host/expected_f32.py` | `python3 tests/commands/wgsl_host/expected_f32.py` and `python3 -m unittest tests/commands/tools/test_wgsl_devices.py` | The `f32` results of `defined.functions`, `defined.vectors` and `row_norms.measure` in `tests/commands/wgsl_host/expected.json` |
| `tests/support/fixtures/wire_v3/generate.py` | `python3 tests/support/fixtures/wire_v3/generate.py` and `--check` | Golden Caliper Net wire-protocol frames (`.bin` and `.json`) under `tests/support/fixtures/wire_v3/` |

Run `python3 tools/registry/registry.py --write` to update registry outputs. Run `python3 tools/registry/registry.py --check` to check them. The generated [Registry](../reference/registry.md) index lists the registry files and their outputs.

Each registry file declares its format in `schema_version`. The registry readers and the site check this integer against `SCHEMA_VERSION` in `tools/registry/registry_binding.py`.

<!-- by hand: HANDLERS in tools/registry/registry.py constructs output lists with RegistryHandler calls. -->
| Registry File | Output |
|---|---|
| `registry/versions.toml` | `cmake/caliper_versions.gen.cmake` |
| `registry/versions.toml` | `src/protocol/caliper_versions.gen.h` |
| `registry/versions.toml` | `sdk/python/caliper/_versions_gen.py` |
| `registry/versions.toml` | `sdk/js/versions.gen.ts` |
| `registry/versions.toml` | `docs/development/compatibility-and-epochs.md` |
| `registry/env.toml` | `src/protocol/env_gen.h` |
| `registry/env.toml` | `sdk/python/caliper/_env_gen.py` |
| `registry/env.toml` | `sdk/js/env.gen.ts` |
| `registry/env.toml` | `web/env.gen.ts` |
| `registry/env.toml` | `cmake/caliper_env.gen.cmake` |
| `registry/env.toml` | `tools/registry/env_gen.py` |
| `registry/env.toml` | `tools/sanitizers/env.gen.zsh` |
| `registry/env.toml` | `docs/reference/folders-and-environment.md` |
| `registry/names.toml` | `src/core/names_gen.h` |
| `registry/names.toml` | `sdk/python/caliper/_names_gen.py` |
| `registry/names.toml` | `sdk/js/names.gen.ts` |
| `registry/names.toml` | `cmake/caliper_names.gen.cmake` |
| `registry/names.toml` | `docs/reference/naming.md` |
| `registry/names.toml` | `docs/reference/glossary.md` |
| `registry/limits.toml` | `docs/reference/limits.md` |
| `registry/codes.toml` | `src/protocol/caliper_codes.gen.h` |
| `registry/codes.toml` | `sdk/python/caliper/_codes_gen.py` |
| `registry/codes.toml` | `sdk/js/codes.gen.ts` |
| `registry/codes.toml` | `docs/reference/refusal-codes.md` |
| `registry/demos.toml` | `src/cli/demos_gen.h` |
| `registry/demos.toml` | `src/cli/demos.gen.json` |
| `registry/demos.toml` | `sdk/python/caliper/_demos_gen.py` |
| `registry/devices.toml` | `src/compute/devices_gen.h` |
| `registry/devices.toml` | `src/compute/devices.gen.cmake` |
| `registry/devices.toml` | `sdk/python/caliper/_devices_gen.py` |
| `registry/devices.toml` | `sdk/js/devices.gen.ts` |
| `registry/devices.toml` | `sdk/instrument/include/caliper/services/device_v1.h` |
| `registry/devices.toml` | `sdk/cpp/include/caliper/caliper.hpp` |
| `registry/devices.toml` | `sdk/python/caliper/_load_stages.py` |
| `registry/devices.toml` | `sdk/python/caliper/loader_host.py` |
| `registry/devices.toml` | `sdk/cpp/include/caliper/embed.hpp` |
| `registry/messages.toml` | `sdk/python/caliper/_wire_messages.gen.json` |
| `registry/events.toml` | `src/core/events_gen.h` |
| `registry/events.toml` | `src/core/events_json.gen.h` |
| `registry/events.toml` | `docs/agents/run-control-and-events.md` |
| `registry/events.toml` | `docs/reference/wire-protocol.md` |
| `registry/commands.toml` | `src/core/commands/command_table.json` |
| `registry/commands.toml` | `src/core/commands/command_rows.gen.h` |
| `registry/commands.toml` | `src/core/command_keys.gen.h` |
| `registry/commands.toml` | Pass lists in `src/core/blueprint/schema/caliper-blueprint-v4.schema.json` |
| `registry/commands.toml` | `src/core/commands/former_names.gen.h` |
| `registry/commands.toml` | `src/app/api/command_callers.gen.h` |
| `registry/commands.toml` | `docs/reference/mcp-commands.md` |
| `registry/commands.toml` | `sdk/python/caliper/agent/_commands_gen.py` |
| `registry/commands.toml` | `sdk/python/caliper/_probes_gen.py` |
| `registry/commands.toml` | `sdk/python/caliper/_trace_defaults_gen.py` |
| `registry/commands.toml` | `sdk/js/commands.gen.ts` |

The CTest entry `caliper_registry` also runs the registry check. The registry generates [Caliper MCP Commands](../reference/mcp-commands.md), [Event Kinds](../agents/run-control-and-events.md#events), and [Command Events](../reference/wire-protocol.md#command-events).

Other registry outputs include [Naming](../reference/naming.md), [Product Limits](../reference/limits.md), and [Refusal Codes](../reference/refusal-codes.md). The registry also generates blocks in [Compatibility and Epochs](compatibility-and-epochs.md), [Folders and Environment](../reference/folders-and-environment.md), and [Glossary](../reference/glossary.md).

For devices, generated blocks retain the public values and constructors in `device_v1.h`, `caliper.hpp` and `embed.hpp`. The startup hook in `_load_stages.py` needs its own generated default because it runs before package import. The loader host in `loader_host.py` needs its own generated host name because it runs without the package.

Caliper Py ships the [Caliper Net](../reference/wire-protocol.md) metadata schemas from `registry/messages.toml`. In `$defs`, each uppercase name matches a member of `MsgType`. Lowercase names identify shared definitions. Use the [wire tests](testing.md#wire-golden-frames) to compare these declarations with the encoder.

Two cross-language subsystems remain manual mirrors and require synchronized edits plus parity tests whenever their contracts change:

- **Caliper Net wire-protocol codecs:** C++ (`src/protocol/net/wire.cpp`, `src/protocol/net/wire_controls.cpp`, `src/protocol/net/wire_scene.cpp`, `src/protocol/net/wire_timelines.cpp`, `src/protocol/net/wire_programs.cpp`), Python (`sdk/python/caliper/_wire.py` and the `_wire_*.py` modules), and TypeScript (`sdk/js/protocol/`). Regenerate and verify all three codecs against `tests/support/fixtures/wire_v3/` after any wire change.
- **Blueprint preparation, layout, and rendering:** C++ (`src/runtime/blueprint_runtime/`) and TypeScript (`web/src/blueprint/`). Keep primitive options, layout math, control behavior, and data preparation identical across both implementations and verify with parity suites.

## Documentation

All technical documentation under `docs/`, `README.md`, `CONTRIBUTING.md`, and `AGENTS.md` follows ASD-STE100 Simplified Technical English (Issue 9) and American English rules. Titles, headings, and table headers use declarative Title Case noun phrases without initial articles, `Your`, colons, questions, or mini-sentences. Connected prose makes up about 80 percent of each page, while tables hold only scannable lookup data. [Text](ui-principles.md#text) in UI Principles gives the title and text rules of the interface.

Write in active voice and simple tenses (present, past, or future) with no perfect or progressive verb forms. Avoid `-ing` verb forms outside standard technical nouns. Keep descriptive sentences to at most 25 words, procedural sentences to at most 20 words, and noun clusters to at most three words. Limit paragraphs to at most six sentences with a topic sentence first.

Never use semicolons or contractions. Join clauses with approved connectors (`and`, `but`, `because`, `thus`, `then`, `when`, `if`, `after`, `before`, `while`, `as a result`). Never use `however`, `therefore`, `so that`, or causal `since`.

These rules keep the documentation correct and in one place:

- **Same pull request.** A change to behavior or structure changes its reference page in the same pull request. [Documentation Changes](#documentation-changes) gives the rule for a commit trailer. [Generated Files and Manual Mirrors](#generated-files-and-manual-mirrors) gives the rule for generated reference pages.
- **One home per kind of document.** The docs site lives under `docs/`, in one folder per area. A page covers one topic, has a lowercase hyphenated file name, and sits in the folder of its area. Only `instruments/services/` goes deeper. Each `index.md` introduces its section, and a `.nav.yml` file sets the order of a folder.
- **Repository root.** Among documents, the root holds only `README.md`, `CONTRIBUTING.md`, `AGENTS.md`, `CLAUDE.md`, `LICENSE` and `NOTICE`. Every other document goes in `docs/`.
- **Living pages.** Tutorials, guides, references and explanations describe the current code. They hold no status tables, schedules or history. The [Plan](../roadmap/plan.md) is the only place for order and status.
- **Proposals.** A proposal is a GitHub issue or a pull request that changes the reference page. The repository holds no proposal pages.
- **No archive.** When a document goes stale, move what is still true into the right page and delete the rest. Git history is the archive, and the commit that deletes says where the content went.
- **Technical content.** Business plans, personal paths and process notes do not belong in the repository.
- **Canonical demo.** The built-in MNIST demo is the canonical example of the docs. Language-model examples, such as Circuit Trace, live in their own repositories, and `registry/examples.toml` lists them.
- **Published result.** After a docs or site change merges, check the published page when the Deploy Pages workflow ends.

CI checks the documentation in `.github/workflows/docs.yml` through `sternbild-docs check-headings`, `tools/docs/generate_piece_reference.py --check`, `tools/registry/registry.py --check`, and `tools/docs/check_doc_references.py`. CI also runs `mkdocs build --strict`, which generates [Packages and Dependencies](../reference/packages-and-dependencies.md) through `mkdocs-gen-files` (see [Setup and Build](setup-and-build.md#reference-generation-and-documentation-preview)).

### Bound Tables

Each Markdown table in `docs/` has one of three states. A generated table takes each cell from a source declaration. A checked table also has a column of prose that the source does not supply. Write a table by hand if it gives a judgment or if a fact has no declaration. A table without a marker fails the check.

The product and the page must use the same declaration for a fact. A reader can use a registry file, schema, preset, navigation file or other data file in TOML, JSON or YAML. It can also use a generated file, a `.d.luau` file or a TypeScript declaration file.

In a C or C++ header, read declarations at file, namespace or class scope. Use enums, struct fields and their initial values, `constexpr` values, `#define` constants and function signatures. In a C or C++ source file, read only constants at file scope. The same rule applies to Objective-C++.

In Python and TypeScript, use module declarations for literal assignments, signatures and class fields. Use the syntax tree for Python. In CMake, read only top-level `option()` and cache variable declarations. Exclude computed values and commands inside conditions, functions and loops.

Never take a fact from a comment, a docstring or the body of a function, method or getter. This rule includes return values, local constants and help text. It also applies to temporary checks. The [Module Map](module-map.md) reader alone uses the top comment or the module docstring as the only source of the purpose and the contract of a component.

The manifest reader takes the MNIST exemplar names from the instrument manifests in `examples/mnist/instruments/`. If the folder contains no manifests, the reader reports an error.

Use a generated block when the source supplies all cells. Use a checked block when you must add prose. Put each marker on a separate line with the table between the two markers.

<!-- fragment: Supply a reader name, a block name and the table between each pair of markers. -->
```markdown
<!-- BEGIN generated <reader> <name> -->
<!-- END generated <reader> <name> -->

<!-- BEGIN checked <reader> <name> -->
<!-- END checked <reader> <name> -->
```

Put `<!-- by hand: <reason> -->` directly above each table by hand. Explain the judgment or name the place that holds the fact without a declaration. Split a mixed table only if the parts stay clear. Otherwise, write the full table by hand.

Pages with a `Generated by` banner keep their generator. The site build also generates tables from Python docstrings and C headers. The registry program keeps its blocks on the pages that it names.

For a new source, add a Python module in `tools/docs/readers/`. Use its file name without `.py` for `<reader>`. Use `<name>` to select a table from that source. Define `read(name: str, root: Path) -> Table` in the module. Read the declaration from the repository at `root` each time the function runs. Use a schema, registry file, header declaration or fixture.

Import `Table` from `tools.docs.readers`. Return `Table(columns, rows, sources, code)` with column names, rows of text and paths relative to the repository root. The optional `code` argument names the columns that contain code. The tool supplies the Markdown. For a checked block, return only the columns of fact. Use the same column names and row order on the page.

Run `python tools/docs/bound_tables.py --write` to fill the generated blocks. Correct a checked table by hand. Run `python tools/docs/bound_tables.py --check` to compare the tables with their sources. The check reports the count for each state and the page and line of each table without a marker. It also fails if a block has no owner or if a fact differs.

### Bound Examples

Run `python tools/docs/bound_examples.py --check --base <commit>` to check the code fences in `docs/`. The report gives counts by language and state. The states are `included`, `checked`, `recipe`, `fragment`, `output` and `no marker`. The check fails if the total for `no marker` increases from the base. It lists the new unclassified fences on that failure.

Put a complete example in a file that a test runs, builds or validates. Use the Snippets directive `--8<-- "path"` for the file or `--8<-- "path:section"` for a named section. Use a separate directive for each section of the same file. The check rejects line numbers, different files in one fence, inline code beside a directive and a marker on an include.

Each included file needs a test owner. Under a `tests` directory, a file with the prefix `test_` and suffix `.py`, `.c`, `.cpp`, `.h` or `.cmake` can supply itself. Only `test_*_examples.py` files there can declare a glob with the module constant `EXAMPLES`. For other sources, list each file under its owner in `tools/docs/example_sources.toml`. The check requires both the owner and each input in the manifest to exist.

The check rejects a missing file, a missing section or an include without a declared owner. The source must match both the Docs scope filter and the Pages push filter. These checks establish which test declares the file. They cannot show that the test uses it. Run that test to verify the example.

Put Python examples in `examples/python/`. Give each file a doctest that checks its result. Keep code that starts a session or uses a device outside the doctest and the module initialization. The test for that runtime belongs in its own suite.

Leave an inline example without a marker if a validator can check it. The data validators check JavaScript syntax, HTML element pairs and scripts, JSON and TOML. Only some data has a schema. For example, the checker uses the blueprint schema for complete blueprints and the `blueprint.check` schema for recognized command arguments. A syntax check does not execute code.

Use a `mermaid` fence for a diagram. The site renders diagrams in fragments, output and excerpts from files. Thus the check passes each diagram to `mermaid.parse`. If the parser finds a syntax error, the check reports the page and the first line of the fence. Keep the Mermaid version in `tools/docs/package.json` equal to the version in the shared theme.

An unmarked `cpp` fence must list C++ prototypes with a semicolon after each one. The check compares their text with declarations in `sdk/cpp/include/caliper/**/*.hpp`. It accepts a template prefix, parameters with defaults, and the suffixes `const` and `noexcept`. Use an unqualified name or qualify a member with its type, as in `Scene::camera`. A qualified member needs a plain `class` or `struct` definition with an optional `CALIPER_CPP_API` before the name.

The check reports the unsupported declaration or type form, such as a union, a base list or a `final` class. It reports a missing owner separately from a signature mismatch. It does not compile prototypes or check access. Use a tested file for a program and a fragment marker for an incomplete call.

Put one marker directly above the fence. Use `<!-- recipe -->` for commands that a person types. Use `<!-- fragment: <missing context> -->` for an excerpt and state what the reader must supply. Use `<!-- output: <source> -->` for output and name the program or command that produced it. The check rejects a misplaced marker, a recipe with a reason, a fragment or output without a reason, and fences inside bound tables.

The check also parses JSON and TOML fragments and output. It accepts separate JSON replies on separate lines. These blocks keep their marked state. The check does not compare output with a live run.

A recipe accepts only `sh`, `bash`, `bat`, `text` or no language. The check rejects other recipe languages. Keep command output in a separate fence. The check verifies literal repository paths. For `sh` and `bash`, the shell also checks syntax with `-n`. No recipe runs.

For a session group in `registry/commands.toml`, the check compares the verb and its options with the command schema. For other Caliper CLI calls, it checks the command, action, operands and options against `registry/cli.toml`. An option can declare a set of values with `enum` or integer bounds with `minimum` and `maximum`. The check uses only these declarations for value constraints.

An unknown command or option fails the check. If a shell variable supplies the command name, the check cannot resolve the call. The report counts each recipe with one or more unchecked calls once.

If you change an included source, check the selected text and the instructions around it. Run its test and correct the page in the same pull request. If the page needs no change, give the reason in a [commit trailer](#documentation-changes).

### Documentation Changes

Check the related pages when a pull request changes a source file that a page in `docs/` names. A page that another page cites is not a source file. If none of those pages change, add a Git trailer to one commit in the pull request. Use `Docs-Unchanged: <reason>`. Replace `<reason>` with an explanation of why the pages still apply.

The Docs check excludes a file if only Dependabot changed it in the commit range. Dependabot writes no trailer, and a push by a person stops its updates to that branch. The check reads the `dependabot` row of `registry/names.toml` at the event base. Without that row, the check excludes no file on this basis. An invalid row stops the check.

The check uses the author of each commit except merges. If another author also changed the file, the check includes it. A clean merge of `main` adds no author. The check includes a file if the merge itself changes it to resolve a conflict.

Run `python3 tools/docs/check_doc_changes.py --base origin/main` with the full Git history. The check compares `HEAD` with the merge base. It lists each changed file that an inline path names, with the page and line number. This includes tool paths in inline commands. It reads the original pages and the new or changed pages. Thus the report keeps the original references after a move or deletion. A directory name does not identify its files.

The command reads trailers in `origin/main..HEAD`. In CI, the event supplies the base and head. The Docs check reads one range for the full merge group.

## Commits and Pull Requests

A commit holds one logical change, and its code, tests and documentation go in the same commit. These rules apply to every commit and pull request:

- **Small commits.** Stage files by explicit path, read `git diff --cached`, and commit small and often. No build output, virtual environment or changed submodule pointer enters a commit, unless the pointer update is the purpose of the commit.
- **Messages.** The subject line says what changed, in plain words. Start it with the area when that helps, as in `Site: ...`, `CI: ...` or `Docs: ...`. The body says why, and what a reviewer cannot see in the diff.
- **Agent identity.** An AI agent commits under an agent identity with an `@agents.invalid` address, never under the identity of a person.
  The `dependabot` row of `registry/names.toml` holds the two parts of the address that Dependabot uses. The `identity` job reads this row at the event base and accepts that exact address for the author or committer.
- **Diff scan.** Before a push, scan the diff for personal names, email addresses, local paths, clinical data and content of other products.
- **Pull request scope.** A pull request holds one coherent change with its tests and docs. It stays a draft until it is a candidate for merge.
- **Clean merge.** Before a pull request enters the queue, it merges cleanly with the current `main`, as `git merge-tree --write-tree origin/main HEAD` shows.
- **Other work.** Do not revert the work of another contributor. Before you edit a file, check the open pull requests that change it.
- **Blockers.** When the same blocker resists repeated attempts, stop and record it in the pull request or an issue. Do not build a workaround around it.
- **Merge.** Pull requests merge through the GitHub merge queue when the required checks pass, with `gh pr merge <n> -R sternbild-org/caliper --merge --auto`. Nobody merges past a required check or with `--admin`. [CI](ci.md) lists the required checks.
- **Releases.** A release is published only on the word of the project owner.
- **Cleanup.** When a task ends, remove its temporary build folders, environments and work trees. Never remove a work tree that holds uncommitted changes.
