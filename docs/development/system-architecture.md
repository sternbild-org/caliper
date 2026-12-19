# System Architecture

This page is the reference for the structure of Caliper. It states the properties of a clean codebase, the layers of the source tree, the command path and the place of new work. [Code Conventions](code-conventions.md), [Testing](testing.md) and [UI Principles](ui-principles.md) state how production code is written. The structure on this page is the target. [Migration State](#migration-state) states which parts of it hold today.

```mermaid
flowchart BT
    protocol["protocol"]
    compute["compute"]
    core["core"]
    gpu["gpu"]
    runtime["runtime"]
    agent["agent"]
    cli["cli"]
    app["app"]
    compute --> protocol
    core --> compute
    gpu --> core
    runtime --> gpu
    agent --> runtime
    cli --> agent
    app --> cli
```

Each arrow points from a layer to the layer before it in the order. A layer can use every layer below it, with the limits that [Layers](#layers) gives.

## Architecture Properties

Eight properties define a clean Caliper codebase. A change that breaks one of them is a defect, also when every test passes. The list is closed, and a new property needs a change to this page.

1. **One reference.** This page and the three standards pages describe the structure and the code rules. Other pages and files link to them and do not repeat them.
2. **Ordered layers.** Product code sits in eight layers in one fixed order. A layer uses only the layers before it.
3. **Enforced boundaries.** The build fails on an include, an import or a link that goes against the layer order. A rule that no tool checks does not count as a boundary.
4. **One command path.** Every state change is a command with an origin, in one queue that one thread drains. Thus Caliper App, Caliper Web, agents and Caliper API can do the same things, within the role of each client.
5. **One name per concept.** Code, commands, formats, docs and the interface use one term for each concept. `registry/names.toml` and the [Glossary](../reference/glossary.md) define the terms, and the check for retired terms passes.
6. **Generated surfaces.** The command table and `registry/` generate every surface that names a command, a code, a limit or a product name. Nobody edits a generated file or copies a registered value by hand.
7. **Command-level tests.** Tests submit commands to a headless session without a GPU window and wait for the event that proves the result. Interface tests remain only for focus, input and pixels.
8. **Platform code in platform folders.** OS code sits only in platform folders and in GPU backend files named after their graphics interface. A new platform adds files and does not edit shared code.

## Layers

Product code under `src/` divides into eight layers: `protocol`, `compute`, `core`, `gpu`, `runtime`, `agent`, `cli` and `app`. The order is the dependency order, and code in a layer can use only the layers before it. Each layer is one folder, `src/<layer>/`, with one or more CMake targets. The layer folders are flat siblings, because a nested folder suggests a dependency that the order can forbid.

| Layer | Holds | Can Use |
|---|---|---|
| `protocol` | Caliper Net wire codecs, the WebSocket hub, the live client over shared memory, base utilities such as app paths and hashes, and the generated codes, versions and environment tables | Nothing in `src/` |
| `compute` | The graphics layer with its Metal, Vulkan, WebGPU and recording backends, the producer runtime, the GPU program sandbox and the piece library | `protocol` |
| `core` | The headless builder: the command queue and table, journal, history and permissions, the session of a workspace, the blueprint format, operators, catalog, loaders, stores, jobs, the model runner, and a platform folder for processes, devices and feeds | `protocol`, `compute` |
| `gpu` | Colormap tables and the shader programs of the renderer, generated for each backend | `protocol`, `compute`, `core` |
| `runtime` | The instrument runtime: renderer, scene, draw runtime, audio, theme and dock layout, loading stages, the Luau interface engine of UI pieces, blueprint runtime, live views, catalog providers, the embed core, the tensor bridge and the instrument host | `protocol`, `compute`, `core`, `gpu` |
| `agent` | The ACP client, Caliper MCP and the glue of Caliper AI | `protocol`, `compute`, `core`, and the public interface of `runtime` |
| `cli` | Caliper CLI, the command line of the `caliper` executable and its subcommands | `protocol`, `compute`, `core`, `runtime`, and the public interface of `agent` |
| `app` | Caliper App: the entry point, the app shell, pages, the builder interface, connection indicators, the Caliper API server and the OS services of the app | Every layer before it, and `agent` only through its public interface |

The `cli` layer sits before `app`, because the `caliper` executable parses its command line before it opens a window. The headless builder is split by purpose: its state and commands go to `core`, and its agent modules go to `agent`. The ImGui code that shows the builder is part of `app`.

The public C and C++ headers of Caliper SDK and Caliper C++ stand below every layer. Every layer can include them, and they include nothing from `src/`. The other top-level folders have fixed roles too:

| Folder | Holds | Can Use |
|---|---|---|
| `sdk/` | One folder for each interface for other code: Caliper SDK for instruments, Caliper Py, Caliper C++ and the C headers of the embed library | `protocol`, `compute` and the public headers |
| `web/` | Caliper JS and the WebAssembly build that Caliper Web runs | `protocol`, `compute`, `core`, `gpu`, `runtime` |
| `examples/` | Built-in demos and example instruments | `sdk/` |
| `tests/` | End-to-end, install, parity and multi-module tests, with their helpers and fixtures | Every layer |
| `tools/` | Build, package, CI, check and generator scripts | Product code uses none of it |
| `registry/` | The TOML source of product names, codes, limits, versions, demos and environment variables | It is the only source of generated constants |

Standard tools check the boundaries, and the project writes no checker of its own. The `checkdeps` tool of Chromium reads one `DEPS` file in each layer folder and checks every C and C++ include line. CMake target scope checks the links, because a layer target links only the targets that the table allows. Import Linter checks the layers of Caliper Py, and the ESLint rule `import/no-restricted-paths` checks the TypeScript of `web/`. [Code Conventions](code-conventions.md#file-placement-and-includes) gives the placement, include and import rules that follow from the layers.

## Command Path

Every state change of a workspace or of the app is a command. A command has a name from the command table, an origin, a sequence number in the journal and, where it applies, an undo step. The origin names the client that sent the command: `ui`, `builder`, `agent`, `mcp`, `api` or `viewer`. The command table declares each command with its arguments, its effect, its thread, and whether agents can call it. [Command Addition](command-addition.md) gives the steps for a new command.

One queue, `CommandQueue`, holds the commands in order, and one thread drains it. The drain thread is the frame thread, because that thread owns the window, ImGui and the GPU resources. A headless session drains the same queue without a window. A slow command checks its arguments on the drain thread, starts a job and returns. When the job ends, its result goes into the queue as a reply item, and the drain thread applies it. Thus no job changes the session, and the frame never skips it.

One event stream reports every background result: job progress, run changes, approvals, picks and errors. An approval is a queue item, and its card stays open until a person decides it. After each drain, the frame thread builds one snapshot of the state. The draw of Caliper App and the page of Caliper Web read the same snapshot, which names the last journal sequence number that it includes.

Caliper App windows, Caliper Web pages, agents and programs that call Caliper API are all clients of the command path. A client submits commands, reads events and reads snapshots. No client changes state directly, and no client has a private path. The design follows named production references. A Redux store changes only through dispatched actions, and Visual Studio Code calls every action through one command registry. Chromium runs the tasks of a sequence in order.

## Threads and Data Flow

The frame thread owns the window, ImGui, the renderer and the command drain. It does no file access, no network wait, no SQL query and no model wait. Each other thread owns a fixed set of objects and passes bounded messages, never shared mutable state. Examples are the hub thread, the capture encoder of Caliper API, the model runner, network sources, agent I/O threads and job workers.

Data flows one way, from tensors to pixels. A Python run computes on its run thread, and a pump thread feeds the native sender. The sender writes Caliper Net frames without the Python GIL. The app copies each frame into its own buffers, and the frame thread draws from them. [Data Flow and Threads](data-flow-and-threads.md) gives the pipelines, the processes and the full thread table.

## Extension Rules

The layers tell a contributor where new work goes. A new module goes into the lowest layer whose allowed dependencies cover all of its includes. A new generated table goes to the root of the lowest layer that uses it, and `registry/` is its source.

A new platform adds files with the OS in their names, such as `_mac`, `_win` or `_linux`, to the platform folder of `core` or `app`. A new graphics backend adds one file to the graphics layer in `compute`, named after its graphics interface, such as `metal_backend.mm`. No folder on the include path takes the name of a graphics interface, because a folder named `vulkan` hides the system header `<vulkan/vulkan.h>`.

A new interface for other code, such as a language binding, goes to `sdk/<language>/`. It uses only `protocol`, `compute` and the public headers. It reaches a running app through Caliper API and Caliper Net, never through app internals.

A new instrument kind adds its manifest `kind` value and its format checks to `core`, and its loader and host to `runtime`. Its term goes into `registry/names.toml` and the glossary before the code uses it. Its edits are commands, and the kind adds no state path of its own.

A new command adds one row to the command table and one handler in the `core` module that owns its state. The generated references change in the same pull request. A new client feature that changes state uses an existing command or adds one, and it adds no other path.

## Migration State

The source tree today predates the layers, and this section states the distance to the target. Code sits in `src/host/` (Caliper App and its runtime), `src/builder/` (the headless builder) and `src/main.cpp`. The interfaces for other code sit in `python/`, `cpp/`, `include/` and `sdk/`. This section shrinks as the work lands, and each pull request that changes the state changes this section.

Until a layer folder exists, new code goes into the current folder that maps to its target layer. It follows the dependency direction of the target, and it adds no include against that direction. For example, new code under `src/builder/` adds no include from `src/host/`.

| Folder Today | Target |
|---|---|
| `src/host/net/`, `src/app_paths.cpp`, `src/caliper_codes.gen.h`, `src/caliper_versions.gen.h` | `protocol` |
| `src/host/gfx/`, `src/host/producer/`, `src/builder/programs/` | `compute`, with the colormaps and shaders of `src/host/gfx/` in `gpu` |
| `src/builder/commands/`, `session/`, `blueprint/`, `operators/`, `catalog/`, `loaders/`, `text/` | `core` |
| `src/host/runner/`, and the stores and jobs at the top of `src/host/` | `core` |
| `src/host/renderer/`, `scene/`, `draw/`, `ui_piece/`, `ui/`, `blueprint_runtime/`, `live/`, `audio/`, `catalog_providers/`, `embed/`, `instrument_process/` | `runtime`, with the live client of `src/host/live/` in `protocol` |
| `src/builder/acp/`, `src/builder/mcp/`, `src/builder/agent/` | `agent` |
| `src/host/host_cli.cpp` and the `cli_*` files at the top of `src/host/` | `cli` |
| `src/main.cpp`, `src/host/pages/`, `src/host/builder/`, `src/host/alive/`, `src/host/api/`, `src/host/app/` | `app` |
| OS files at the top of `src/host/` | The platform folders of `core` and `app` |
| `python/`, `cpp/`, `include/`, `sdk/` | One folder each under `sdk/` |
| `scripts/` | `tools/` |
| `web/`, `examples/`, `tests/`, `registry/` | No change |

Most properties do not hold yet. The table states the state of each property today.

| Property | State Today |
|---|---|
| One reference | Holds for structure and code rules. Some older pages still repeat a rule, and a change to such a page removes the copy. |
| Ordered layers | Does not hold. The layer folders do not exist, and [Module Map](module-map.md) lists the current folders. |
| Enforced boundaries | Does not hold. CMake targets keep the headless builder free of windows and graphics backends, and `caliper_sdk_install` keeps instruments away from `caliper/embed.h`. No tool checks include direction. The headless builder includes generated tables, base utilities and the Luau interface engine from `src/host/`. |
| One command path | Partly holds. Caliper API, Caliper MCP, Caliper AI and Caliper Web submit commands to `CommandQueue`. Deferred actions in `src/main.cpp`, the Luau run controls and the live run bar still change state outside the queue. Slow commands drain on a job thread while the frame skips the session, and approval cards close after a wait. |
| One name per concept | Partly holds. `scripts/registry.py --check` checks product names and retired terms in listed copies. Older names, such as `ui_piece`, widget and project, remain in files and types. |
| Generated surfaces | Partly holds. `registry/` generates names, codes, limits, versions and environment tables, and the command table generates [Caliper MCP Commands](../reference/mcp-commands.md). The [Caliper API](../agents/http-api.md) page is written by hand, and Caliper Py and Caliper JS have no generated command bindings. |
| Command-level tests | Partly holds. The builder suites drive the session headless. App lifecycle changes, such as Home, Detach and a workspace open, need the hidden app and the scripted UI drivers. |
| Platform code in platform folders | Does not hold. OS files sit at the top of `src/host/` beside shared code, and no platform folder exists. Files for one OS already carry the OS in their names. |
