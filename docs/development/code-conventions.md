# Code Conventions

These rules state how production code is written in every language of Caliper. They apply to new and changed code. [System Architecture](system-architecture.md) gives the structure that the rules follow, [Testing](testing.md) gives the rules for tests, and [UI Principles](ui-principles.md) gives the rules for the interface.

## Naming

Every product surface uses one canonical name in documentation: `Caliper <Surface>`, plus **Instrument ABI** as part of **Caliper SDK**. Use the canonical name on first mention per page, in headings, navigation titles, the glossary, and `README.md`. After the first mention on a page, an unambiguous short form such as `the app` or `the package` is valid in prose.

Acronyms appear only inside their canonical surface names. The acronyms `SDK`, `ABI`, `MCP`, and `CLI` appear only in **Caliper SDK**, **Instrument ABI**, **Caliper MCP**, and **Caliper CLI**. The acronym `API` appears only in **Caliper API**, and `LIB` never appears in prose, headings, titles, or diagrams. Code identifiers keep the convention of each language rather than the prose name.

The repository defines canonical names once in `registry/names.toml`. [Naming](../reference/naming.md) is the generated reference for product surface names, code names, identifier separator rules, shared constants, and retired terms. `scripts/registry.py` validates every entry, checks listed copies, and generates constant files and documentation tables from that registry.

One term names one concept in code, commands, formats, docs and the interface. `registry/names.toml` and the [Glossary](../reference/glossary.md) decide each term, and they win over every other page. A new term goes into the registry or the glossary before code uses it. The thing that a person opens in Caliper App is an instrument, and its kind is `library` or `blueprint`. `scripts/registry.py --check` rejects each retired term, such as the old word for an instrument. An instrument id has the form `ai.caliperapp.<name>`, and Caliper Py keeps the import name `import caliper`.

## Domain Vocabulary

Every header, command descriptor, schema, and documentation page uses one term per concept. Never mix these five core names in interfaces, identifiers, or prose.

| Term | Exact Scope | Primary Definition |
|---|---|---|
| `piece` | Reusable programmable-graphics folder (`piece.toml` plus up to three WGSL files: `common.wgsl`, `derive.wgsl`, `draw.wgsl`) with typed inputs, parameters, and resources | `src/builder/include/caliper_builder/blueprint/piece.h`, [Pieces](../agents/pieces.md) |
| `program` | Blueprint instance of a piece (pinned by name, version, and hash with bound inputs and parameters) or a one-pass WGSL compute shader in a blueprint | `src/builder/include/caliper_builder/blueprint/program.h` |
| `entity` | Named 3D scene primitive (`points`, `lines`, or `surface`) declared under `panel.entity` or held in `SceneTree` with a slash-separated path and optional pose | `src/host/scene/scene.h`, [Scene Entities](../builder/scene-entities.md) |
| `panel` | Tiled rectangular display region inside an instrument written as a blueprint (`[[panel]]`), backed by one `blueprint::Primitive` (`series`, `heatmap`, `points`, `histogram`, `table`, `image`, `text`, or `scene`) | `src/builder/include/caliper_builder/blueprint/blueprint.h`, `src/host/blueprint_runtime/` |
| `view` | Live streaming display consumer (`heatmap`, `image`, `points`, `series`, `histogram`, or `scene`) fed from shared memory (`ShmSource`) or Caliper Net (`NetSource`) | `include/caliper/live_views.h`, `src/host/live/` |


### `FeedStore` and `DrawFeed`

Keep `caliper_host::FeedStore` and `caliper_draw::DrawFeed` distinct despite their similar names. `FeedStore` (`src/host/feed_store.h`) is a thread-safe per-channel ring buffer behind `caliper.feed.v1`. OS sensor threads (`src/host/feed_provider_mac.mm` and `src/host/feed_provider_win.cpp`) push `f32` samples into `FeedStore`. Each channel guards its ring with its own mutex, and `FeedCatalog` (`src/host/catalog_providers/feed_catalog.h`) exposes channels to blueprints.

`DrawFeed` (`src/host/draw/draw_host.h`) is a frame-thread interface for `SceneView` (`src/host/live/live_scene.h`). It supplies `PanelProgram` instances, cursor resource versions, packed parameters, and selection entries for each frame. `DrawHost` (`src/host/draw/draw_host.cpp`) implements `DrawFeed` for blueprint programs, and `ScenePieces` (`src/host/draw/scene_pieces.h`) implements it for built-in scene shapes and marks.

## File Placement and Includes

The layers of [System Architecture](system-architecture.md#layers) decide where a file goes and what it can include. Until the layer folders exist, the table in [Migration State](system-architecture.md#migration-state) maps each current folder to its layer. These rules apply to new and changed code:

- **Lowest layer.** A new file goes into the lowest layer whose allowed dependencies cover all of its includes. It includes no file of a later layer.
- **Tests beside modules.** A unit test sits in a `tests/` folder beside its module. The top-level `tests/` folder holds end-to-end, install, parity and multi-module tests, with their helpers and fixtures.
- **OS files.** A file for one OS carries the OS in its name, such as `_mac`, `_win` or `_posix`. New shared code adds no OS conditions, and every change builds on macOS and on Windows.
- **Generated code.** Generated code sits at the root of the lowest layer that uses it, and `registry/` is its only source.
- **Include roots.** In the layer tree, every include of a file under `src/` starts at the `src/` root, as in `#include "core/commands/queue.h"`. Public headers keep the `<caliper/...>` spelling. Until the move, new code follows the include style of its folder, and it adds no include that climbs out of its folder with `../`.
- **Python imports.** In Caliper Py, no module outside `caliper.agent` imports `caliper.agent`.

### Current Build Boundaries

The current tree keeps some boundaries through its CMake targets. `src/builder/` holds the headless builder in eleven modules (`blueprint`, `programs`, `text`, `operators`, `catalog`, `commands`, `loaders`, `acp`, `session`, `mcp`, and `agent`), with public headers under `src/builder/include/caliper_builder/`. Code in `src/builder/` links no GLFW, ImGui, Metal, Vulkan, or LibTorch, and `src/builder/CMakeLists.txt` configures without Caliper App. New code in `src/builder/` includes no header from `src/host/`. Older code still includes generated tables, base utilities and the Luau interface engine from there.

`src/host/builder/` holds the UI integration layer between the headless builder session and the ImGui window of the app. Its components cover `app_session.cpp`, `blueprint_page.cpp`, `app_providers.cpp`, `approval_cards.cpp`, `chat_pane.cpp`, `side_chat.cpp`, `widget_surface.cpp`, `agent_settings.cpp`, `builder_pane`, and `runs_panel`. Keep pure blueprint, command, catalog, and session logic in `src/builder/`, and keep ImGui rendering and frame-loop integration in `src/host/builder/` and `src/host/blueprint_runtime/`.

Inside `src/host/`, foundation folders (`gfx`, `scene`, `renderer`, `net`, `api`) include no application folder (`pages`, `builder`, `live`, `blueprint_runtime`, `embed`), and no two folders include each other. No tool checks this rule, and some older includes break it. `caliper_gfx` and `caliper_scene` compile both as native C++17 and with Emscripten for WebAssembly. The producer in `src/host/producer/` uses `src/host/gfx/`, `src/builder/programs/`, and `caliper::wgsl`, and never GLFW windows, ImGui, `libcaliper`, or the LibTorch C++ binary interface.

The top `CMakeLists.txt` defines four link tiers inside `src/host/`:

1. **Headless host core (`caliper_host_lib`):** Owns manifest checks, negotiation, crash guard, loader, jobs, DuckDB stores, and `FeedStore`. It links `caliper::sdk` and `sternbild::tokens`, never links any renderer or LibTorch, and hides DuckDB behind pimpl (`src/host/metrics_store.h`).
2. **Portable headless subsystems (`caliper_net`, `caliper_api`, `caliper_gfx`, `caliper_scene`):** Depend on no window chrome or ML runtime, so headless tests and `web/wasm/` compile them directly.
3. **Platform core (`libcaliper`):** Joins `caliper_host_lib`, `caliper_tensor_bridge`, `caliper_net`, `caliper_scene`, `src/host/live/`, `src/host/embed/`, and the OS renderer backend (`caliper_metal_backend` or `caliper_vulkan_backend`). Only `libcaliper` exposes `include/` (`include/caliper/embed.h`) for the Caliper C++ view part, while `caliper::sdk` exposes only `sdk/include/`. The `caliper_sdk_install` test (`tests/sdk_install_probe/`) verifies that instrument code cannot include `caliper/embed.h`.
4. **Caliper App (`caliper`):** `src/main.cpp` links `libcaliper`, `caliper_sternbild_ui`, UI chrome widgets, and optional builder host libraries (`caliper_builder_session`, `caliper_blueprint_runtime`, `caliper_api_session`, and `caliper_catalog_providers`).

Two repository scripts check host hygiene on request, and CI runs neither of them:

- **`scripts/check_windows_includes.py`:** Preprocesses every Windows translation unit on macOS with Clang for `x86_64-pc-windows-msvc` and `-nostdinc`. It fails if Windows code reaches a macOS-only or POSIX-only header (`unistd.h`, `dlfcn.h`, `pthread.h`, `sys/mman.h`) or non-MSVC extensions.
- **`scripts/check_host_names_no_instrument.py`:** Collects every `[instrument]` ID, name, and `ImGui::Begin(...)` title from `instruments/` and `examples/`. It fails if any appears as a C or C++ string literal under `src/` or `include/`. Its local CTest entry is `caliper_host_names_no_instrument`, with the `manual` label.

## State Changes and Threads

Every state change of a workspace or of the app goes through a command, as [Command Path](system-architecture.md#command-path) describes. New code adds no other path. A button, a Luau control, a Caliper API route and an agent tool all submit a command.

ImGui and the GPU resources belong to the frame thread, and no other thread calls them. A new background result reaches the frame thread through the command queue or the event stream. Slow work never runs on the frame thread. File access, network waits, SQL queries and model waits run in a job, and the interface shows the progress of the job. [Data Flow and Threads](data-flow-and-threads.md) gives the owner of each thread.

## Error Handling and Refusal Codes

No C++ exception crosses a public header. Public functions in `src/builder/` and `src/host/draw/` never throw C++ exceptions. Functions return plain value structs whose empty `code` field denotes success, thus callers handle failures uniformly across C++, Caliper MCP, Caliper API, and WebAssembly.

General builder interfaces return `caliper_builder::Error` (`src/builder/include/caliper_builder/error.h`) with three fields. `code` is a stable lowercase dotted identifier, `message` is one plain English sentence, and `where` locates the fault (`panel[2].bind.y`, `line:column`, or filename). Piece validation, WGSL compilation, and draw-runtime calls return `caliper_builder::programs::Verdict` (`src/builder/include/caliper_builder/programs/reflection.h`), which adds 1-based `line` and `column` fields (0 when absent). Across Instrument ABI, `sdk/include/caliper/caliper.hpp` catches every C++ exception at the boundary and reports it through `caliper.log.v1`.

Every refusal code uses the lowercase `domain.reason` form with ASCII letters, digits, and underscores. The repository defines every domain prefix and refusal code once in `registry/codes.toml`. [Refusal Codes](../reference/refusal-codes.md) is the generated canonical list of active prefixes, codes, sources, and retired entries. `scripts/registry.py` validates every entry, checks code copies and unregistered literals, and generates that reference page.

## Instrument ABI Epochs and UI Tokens

Caliper versions Instrument ABI, service revisions, Caliper SDK, instruments, and stored data separately, as [Compatibility and Epochs](compatibility-and-epochs.md) specifies. Instrument ABI epoch 4 freezes `sdk/include/caliper/abi.h`, `CaliperHost`, and the UI-stack pin (ImGui, ImPlot, ImPlot3D, ImGuiFileDialog, and `imconfig.h`). Published service tables are immutable, and additive revisions append entries under a new suffixed service ID (`v1_1`, `v1_2`). A feature promotes into core only after a second instrument needs it. Only plain C types with `struct_size` first cross the contract boundary, never `torch::Tensor`, `duckdb::*`, `std::string`, `std::vector`, exceptions, or raw GPU handles.

All host chrome and instrument layouts follow [UI Principles](ui-principles.md). The workstation design uses monochrome parchment on a warm night ground, bronze as the sole accent, square corners, 1 px rules, and zero UI taglines. Every host theme color reads from `sternbild_tokens.h` (pinned to `design-v2.1.0` in `cmake/SternbildTokens.cmake`). `src/host/ui/sternbild_theme_colors.inc` maps tokens into `sternbild::col`, and `web/src/render/palette.gen.ts` mirrors them for TypeScript.

`scripts/check_theme_colors.py` scans `src/host/ui/sternbild_theme.h`, `src/host/ui/sternbild_theme_colors.inc`, `src/host/ui/sternbild_theme.cpp`, and `src/host/ui/sternbild_fonts.h`. It fails on any raw color literal outside the single `// BEGIN colours without a token` ... `// END colours without a token` block, and it runs `scripts/shared_colors.py --check` to verify every generated color copy.

## Limits, Behaviors and Permissions

A limit, a default, a timeout or a visible behavior copies a named production reference, such as a platform guideline or a well-known application. The `source` field of each entry in `registry/limits.toml` names that reference or the measurement behind the value. Code invents no number, folder or timeout. When a reference conflicts with a measurement or with the product, the pull request or an issue states the conflict before code works around it.

Protocol and interface code has no time threshold. A wait ends on the event that it waits for, and a slow computer gives a slow result, not a failure. A new protocol message or interface element adds no deadline, countdown or expiry. Older code still has some of these waits, and a change to such code removes them.

Only a person grants a lasting permission. No command, Caliper API route, agent tool or agent file write sets a permanent permission rule. A person sets one on an approval card, in the settings of the app, or in `agent-permissions.json`.

A change does its task and nothing more. A defect outside the task becomes an issue, not part of the change. Before you build a capability, look for an established tool or library that provides it, and build only what is new.

## Thread Safety Annotations

A comment such as "guarded by `mu_`" is a rule that no tool checks. Clang Thread Safety Analysis checks it. `src/host/thread_safety.h` gives three macros:

- **`CALIPER_GUARDED_BY(mutex)`:** On a member that code reads and writes only with the mutex held.
- **`CALIPER_REQUIRES(mutex)`:** On a function that its caller runs under the mutex.
- **`CALIPER_NO_THREAD_SAFETY_ANALYSIS`:** On a function that the analysis cannot follow.

A source in `CALIPER_THREAD_SAFETY_SOURCES` of the top `CMakeLists.txt` compiles with `-Werror=thread-safety` on macOS. An access to a guarded member outside its mutex then fails the build, with the limits below.

The analysis follows `std::mutex` with `std::lock_guard`. It does not follow `std::unique_lock`, the predicate of a condition variable, or a lambda that runs under its caller's lock. Give such a lambda `CALIPER_REQUIRES`. Mark a function that waits with `std::unique_lock` with `CALIPER_NO_THREAD_SAFETY_ANALYSIS` and a comment that names the mutex. The analysis does not check constructors, destructors, functions with that mark, or a pointer to a guarded member after the unlock. It checks the locks in the code of one process. It does not see an order between two atomic words, a member that belongs to one thread without a mutex, or shared memory between processes.

The network receiver (`src/host/live/live_net_source.mm`) is the first annotated source. To add a module, annotate the members that its comments already name as guarded. Then add the source to the list and resolve each report. The list reaches the sources of targets that the top `CMakeLists.txt` creates. A source of a target in a subdirectory needs the same properties in that directory's `CMakeLists.txt`.

## Source Comments and Hygiene

Every header and implementation module opens with a concise contract comment. That header block states the module purpose, data ownership, error behavior, and thread-safety guarantee (for example, frame-thread-only, mutex-guarded, or lock-free).

Source files, comments, tests, commit messages, and documentation hold no sprint numbers, milestone tags, branch names, or ticket IDs. They hold no personal names, email addresses, or local paths. No clinical or patient data enters the repository. A request that code or a test sends to an outside service carries no personal name or email address. Describe the current implementation directly rather than historical diffs. Open proposals for unbuilt work belong only in `design/`.

## Generated Files and Manual Mirrors

Never edit generated artifacts by hand. Update the canonical source file, run its generator script, and commit both in the same pull request. CI checks every generated artifact for drift. Code holds no raw literal of a value that a registry defines, and it reads the generated constant.

| Canonical Source | Generator and Check Command | Generated Outputs |
|---|---|---|
| `scripts/shared_colors.json`, `cmake/SternbildTokens.cmake` | `python3 scripts/shared_colors.py --write` and `--check` (also run by `scripts/check_theme_colors.py`) | C++ (`src/host/gfx/colormap_coeffs.h`, `src/host/gfx/colormap_tables.h`, `src/builder/blueprint/colormaps.cpp`, `src/host/ui/sternbild_theme_colors.inc`, `src/host/scene/scene_palette.h`), TypeScript (`web/src/render/palette.gen.ts`, `web/src/render/colormaps.gen.ts`), HTML token blocks (`web/src/page/index.html`, `web/src/blueprint/index.html`), Python (`python/caliper/_colors_gen.py`) for all 16 colormaps, Sternbild v2 tokens, and the categorical palette |
| `src/host/gfx/shaders/`, `src/host/gfx/shaders/manifest.json` | `python3 tools/shaders/generate.py` and `--check` (uses `tools/shaders/naga-driver/`) | `src/host/gfx/shaders/generated/` (WGSL, MSL, SPIR-V headers, `uniforms.h`, `programs.h`, `programs_metal.h`, `programs_vulkan.h`, `programs_webgpu.h`, `programs.json`) |
| `src/builder/commands/command_table.cpp` -> `src/builder/commands/command_table.json` | `caliper-builder-command-table --write src/builder/commands/command_table.json`, then `python3 scripts/generate_mcp_reference.py --write` and `--check` | `src/builder/commands/command_table.json` and [Caliper MCP Commands](../reference/mcp-commands.md) (`docs/reference/mcp-commands.md`) |
| `src/builder/include/caliper_builder/blueprint/piece.h`, `src/builder/include/caliper_builder/programs/pieces.h`, `src/builder/programs/piece_checks.cpp`, `src/builder/blueprint/schema/caliper-blueprint-v4.schema.json` | `python3 scripts/generate_piece_reference.py --write` and `--check` | [Piece Format](../reference/piece-format.md) (`docs/reference/piece-format.md`) |
| `pyproject.toml`, `.gitmodules`, `cmake/Dependencies.cmake`, `web/package.json`, `web/wasm/emscripten-version.txt` | Built during `mkdocs build` through `mkdocs-gen-files` (`docs-theme/gen_packages_reference.py` and `scripts/generate_packages_reference.py`) | [Packages and Dependencies](../reference/packages-and-dependencies.md) (generated at build time, not committed) |
| `web/src/`, `web/wasm/` | `python3 scripts/build_web.py` (`--check`) and `python3 scripts/build_wasm.py` (or `scripts/fetch_wasm.py`) | `python/caliper/_web/` (five committed TypeScript bundles, plus git-ignored `caliper-views-loader.js`, `caliper-views.js`, `caliper-views.wasm`, with `python/caliper/_web/blueprint.html` embedded by CMake) |
| `tests/fixtures/wire_v3/generate.py` | `python3 tests/fixtures/wire_v3/generate.py` and `--check` | Golden Caliper Net wire-protocol frames (`.bin` and `.json`) under `tests/fixtures/wire_v3/` |
| `registry/versions.toml`, `registry/env.toml`, `registry/names.toml`, `registry/limits.toml`, `registry/codes.toml` | `python3 scripts/registry.py --write` and `--check` (also run as CTest `caliper_registry`) | `src/host/env_gen.h`, `python/caliper/_env_gen.py`, `web/src/env.gen.ts`, `src/host/names_gen.h`, `python/caliper/_names_gen.py`, `web/src/names.gen.ts`, `src/caliper_codes.gen.h`, `python/caliper/_codes_gen.py`, `web/src/codes.gen.ts`, [Naming](../reference/naming.md), [Product Limits](../reference/limits.md), [Refusal Codes](../reference/refusal-codes.md) (`docs/reference/refusal-codes.md`), [Registries](../reference/registries.md), and generated blocks in [Compatibility and Epochs](compatibility-and-epochs.md), [Folders and Environment](../reference/folders-and-environment.md), and [Glossary](../reference/glossary.md) |

Two cross-language subsystems remain manual mirrors and require synchronized edits plus parity tests whenever their contracts change:

- **Caliper Net wire-protocol codecs:** C++ (`src/host/net/wire.cpp`, `src/host/net/wire_controls.cpp`, `src/host/net/wire_scene.cpp`, `src/host/net/wire_timelines.cpp`, `src/host/net/wire_programs.cpp`), Python (`python/caliper/_wire.py` and the `_wire_*.py` modules), and TypeScript (`web/src/protocol/`). Regenerate and verify all three codecs against `tests/fixtures/wire_v3/` after any wire change.
- **Blueprint preparation, layout, and rendering:** C++ (`src/host/blueprint_runtime/`) and TypeScript (`web/src/blueprint/`). Keep primitive options, layout math, control behavior, and data preparation identical across both implementations and verify with parity suites.

## Documentation

All technical documentation under `docs/`, `README.md`, `CONTRIBUTING.md`, and `AGENTS.md` follows ASD-STE100 Simplified Technical English (Issue 9) and American English rules. Titles, headings, and table headers use declarative Title Case noun phrases without initial articles, `Your`, colons, questions, or mini-sentences. Connected prose makes up about 80 percent of each page, while tables hold only scannable lookup data.

Write in active voice and simple tenses (present, past, or future) with no perfect or progressive verb forms. Avoid `-ing` verb forms outside standard technical nouns. Keep descriptive sentences to at most 25 words, procedural sentences to at most 20 words, and noun clusters to at most three words. Limit paragraphs to at most six sentences with a topic sentence first.

Never use semicolons or contractions. Join clauses with approved connectors (`and`, `but`, `because`, `thus`, `then`, `when`, `if`, `after`, `before`, `while`, `as a result`). Never use `however`, `therefore`, `so that`, or causal `since`.

These rules keep the documentation correct and in one place:

- **Same pull request.** A change to behavior or structure changes its reference page in the same pull request. A pull request that changes no page states why in its description. A change to `command_table.json` or to piece definitions regenerates its reference page in the same pull request.
- **One home per kind of document.** The docs site lives under `docs/`, in one folder per area. A page covers one topic, has a lowercase hyphenated file name, and sits in the folder of its area. Only `instruments/services/` goes deeper. Each `index.md` introduces its section, and a `.nav.yml` file sets the order of a folder.
- **Repository root.** Among documents, the root holds only `README.md`, `CONTRIBUTING.md`, `AGENTS.md`, `CLAUDE.md`, `LICENSE` and `NOTICE`. Proposals go in `design/`, and every other document goes in `docs/`.
- **Living pages.** Tutorials, guides, references and explanations describe the current code. They hold no status tables, schedules or history. The pages under `docs/roadmap/` and the `roadmap/` registry are the only places for order and status.
- **Proposals.** A proposal for unbuilt work is a page in `design/`, which builds on its own and is not published. No page under `docs/` links into it. When a proposal is built, its content moves into the living pages, and the proposal page goes.
- **No archive.** When a document goes stale, move what is still true into the right page and delete the rest. Git history is the archive, and the commit that deletes says where the content went.
- **Technical content.** Business plans, personal paths and process notes do not belong in the repository.
- **Canonical demo.** The built-in MNIST demo is the canonical example of the docs. Language-model examples, such as Circuit Trace, live in their own repositories, and `registry/examples.toml` lists them.
- **Published result.** After a docs or site change merges, check the published page when the Deploy Pages workflow ends.

CI checks the documentation in `.github/workflows/docs.yml` through `sternbild-docs check-roadmap`, `sternbild-docs check-headings`, the two reference generator checks, `scripts/registry.py --check`, and `scripts/check_doc_references.py`. CI also runs `mkdocs build --strict` on both `mkdocs.yml` and `design/mkdocs.yml`, which generates [Packages and Dependencies](../reference/packages-and-dependencies.md) through `mkdocs-gen-files` (see [Setup and Build](setup-and-build.md#reference-generation-and-documentation-preview)).

## Commits and Pull Requests

A commit holds one logical change, and its code, tests and documentation go in the same commit. These rules apply to every commit and pull request:

- **Small commits.** Stage files by explicit path, read `git diff --cached`, and commit small and often. No build output, virtual environment or changed submodule pointer enters a commit, unless the pointer update is the purpose of the commit.
- **Messages.** The subject line says what changed, in plain words. Start it with the area when that helps, as in `Site: ...`, `CI: ...` or `Docs: ...`. The body says why, and what a reviewer cannot see in the diff.
- **Agent identity.** An AI agent commits under an agent identity with an `@agents.invalid` address, never under the identity of a person.
- **Diff scan.** Before a push, scan the diff for personal names, email addresses, local paths, clinical data and content of other products.
- **Pull request scope.** A pull request holds one coherent change with its tests and docs. It stays a draft until it is a candidate for merge.
- **Clean merge.** Before a pull request enters the queue, it merges cleanly with the current `main`, as `git merge-tree --write-tree origin/main HEAD` shows.
- **Other work.** Do not revert the work of another contributor. Before you edit a file, check the open pull requests that change it.
- **Blockers.** When the same blocker resists repeated attempts, stop and record it in the pull request or an issue. Do not build a workaround around it.
- **Merge.** Pull requests merge through the GitHub merge queue when the required checks pass, with `gh pr merge <n> -R sternbild-org/caliper --merge --auto`. Nobody merges past a required check or with `--admin`. [CI](ci.md) lists the required checks.
- **Releases.** A release is published only on the word of the project owner.
- **Cleanup.** When a task ends, remove its temporary build folders, environments and work trees. Never remove a work tree that holds uncommitted changes.
