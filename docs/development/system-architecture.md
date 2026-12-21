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

Nine properties define a clean Caliper codebase. A change that breaks one of them is a defect, also when every test passes. The list is closed, and a new property needs a change to this page.

1. **One reference.** This page and the three standards pages describe the structure and the code rules. Other pages and files link to them and do not repeat them.
2. **Ordered layers.** Product code sits in eight layers in one fixed order. A layer uses only the layers before it.
3. **Enforced boundaries.** The build fails on an include, an import or a link that goes against the layer order. A rule that no tool checks does not count as a boundary.
4. **One command path.** Every state change is a command with an origin, in one queue that one thread drains. Thus Caliper App, Caliper Web, agents and Caliper API can do the same things, within the role of each client.
5. **One name per concept.** Code, commands, formats, docs and the interface use one term for each concept. `registry/names.toml` and the [Glossary](../reference/glossary.md) define the terms, and the check for retired terms passes.
6. **Generated surfaces.** The command table and `registry/` generate every surface that names a command, a code, a limit or a product name. Nobody edits a generated file or copies a registered value by hand.
7. **Tests as product code.** Each module has its tests beside it and its own test target, under the same layer rules, names and size limit as product code. A test proves one behavior and waits for events. It has no time limit, no sleep and no retry. Behavior is tested at the command level against a headless session, and interface tests remain only for focus, input and pixels.
8. **Platform code in platform folders.** OS code sits only in platform folders. GPU code for one vendor or one graphics interface sits only in a device adapter folder or in a graphics backend file named after its graphics interface. Shared code has no condition on an OS or a GPU. A new platform or a new GPU adds files and does not edit shared code.
9. **No unused or repeated code.** A build target, a test or a package reaches every file. Tools check for unused code and for repeated code, and no product file or test file exceeds the size limit in [Code Conventions](code-conventions.md#file-size-unused-code-and-repeated-code).

## Layers

Product code under `src/` divides into eight layers: `protocol`, `compute`, `core`, `gpu`, `runtime`, `agent`, `cli` and `app`. The order is the dependency order, and code in a layer can use only the layers before it. Each layer is one folder, `src/<layer>/`, with one or more CMake targets. The layer folders are flat siblings, because a nested folder suggests a dependency that the order can forbid.

| Layer | Holds | Can Use |
|---|---|---|
| `protocol` | Caliper Net wire codecs, the WebSocket hub, base utilities such as app paths and hashes, and the generated codes, versions and environment tables. It holds no GPU code. | Nothing in `src/` |
| `compute` | The graphics layer with its Metal, Vulkan, WebGPU and recording backends, the device adapters, the live client over shared memory, the producer runtime, the GPU program sandbox and the piece library | `protocol` |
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
| `tests/` | Tests that span modules, in one folder for each kind, and the shared fixtures | Every layer |
| `tools/` | Build, package, CI, check and generator scripts | Product code uses none of it |
| `registry/` | The TOML source of product names, codes, limits, versions, demos and environment variables | It is the only source of generated constants |

[Test Structure](testing.md#test-structure) gives the folders of module tests, of tests that span modules and of shared fixtures. [Test Suite Design](testing.md#test-suite-design) gives the kinds of tests and their rules.

Standard tools check the boundaries, and the project writes no checker of its own. The `checkdeps` tool of Chromium reads one `DEPS` file in each layer folder and checks every C and C++ include line. CMake target scope checks the links, because a layer target links only the targets that the table allows. Import Linter checks the layers of Caliper Py, and the ESLint rule `import/no-restricted-paths` checks the TypeScript of `web/`. [Code Conventions](code-conventions.md#file-placement-and-includes) gives the placement, include and import rules that follow from the layers.

## Device Adapters

GPU code differs along two axes, and each axis has one interface in `compute`. The draw axis is the graphics interface that draws a frame: Metal, Vulkan or WebGPU. The graphics layer covers it with one backend file for each graphics interface. The memory axis is the device that holds the tensors of the framework: Metal on Apple Silicon, or CUDA. A device adapter covers it. The two axes meet in one neutral description of external memory. A device adapter exports that description, and a graphics backend imports it in place when it can and copies when it cannot. This is the design of the execution providers of ONNX Runtime and of the backend folders of Dawn: one interface in shared code, one folder for each implementation, and a registry.

A device adapter is one folder, `src/compute/device/<name>/`. It implements one interface, `DeviceAdapter`, with these parts:

| Part | Purpose |
|---|---|
| Probe | Lists the devices of its kind with name, memory and the unified memory flag |
| Segment | Creates and opens the memory that a producer process and a viewer process share |
| Tensor memory | Wraps the memory of a framework tensor in place, from its DLPack description, with no copy |
| Synchronization | Reports when a write of the producer is complete. A reader thus never sees a partial snapshot |
| Kernels | Runs the compute kernels of the vendor on device memory, as an optional part |
| Capabilities | States which of these parts work in place and which need a copy |

Three adapters exist in the design: `metal`, `cuda` and `host`. The `host` adapter uses CPU memory and copies. It serves a machine with no supported GPU, a view that arrives over Caliper Net, and Caliper Web. Thus Caliper Web is the WebGPU backend with the `host` adapter, and it has no code path of its own.

The public seam of the instrument side stays as it is. An instrument fills a `CaliperTensor`, whose `device` field is a `CaliperDeviceKind`, and passes it to the tensor bridge service ([Zero-Copy Tensors](../python/zero-copy-tensors.md)). The tensor bridge in `runtime` selects the adapter by that kind, and the live client and the producer select it in the same way. Thus each path of that page is one adapter with one graphics backend, and no condition in shared code selects a path.

Shared code reaches an adapter only through the interface and the registry. A registry file, registry/devices.toml, lists the device kinds with the values of `CaliperDeviceKind`, which do not change, and it generates the kind tables of C++, Caliper Py and Caliper JS. CMake compiles an adapter folder only on a platform that has its device. Caliper Py finds the device of a tensor through the DLPack protocol in one module, and no other Python module names a device kind. One conformance suite runs against every registered adapter, and an adapter is complete when it passes that suite.

## Command Path

Every state change of a workspace or of the app is a command. A command has a name from the command table, an origin, a sequence number in the journal and, where it applies, an undo step. The origin names the client that sent the command: `ui`, `builder`, `agent`, `mcp`, `api` or `viewer`. The command table declares each command with its arguments, its effect, its thread, and whether agents can call it. [Command Addition](command-addition.md) gives the steps for a new command.

One queue, `CommandQueue`, holds the commands in order, and one thread drains it. The drain thread is the frame thread, because that thread owns the window, ImGui and the GPU resources. A headless session drains the same queue without a window. A slow command checks its arguments on the drain thread, starts a job and returns. When the job ends, its result goes into the queue as a reply item, and the drain thread applies it. Thus no job changes the session, and the frame never skips it.

One event stream reports every background result: job progress, run changes, approvals, picks and errors. An approval is a queue item, and its card stays open until a person decides it. After each drain, the frame thread builds one snapshot of the state. The draw of Caliper App and the page of Caliper Web read the same snapshot, which names the last journal sequence number that it includes.

Caliper App windows, Caliper Web pages, agents and programs that call Caliper API are all clients of the command path. A client submits commands, reads events and reads snapshots. No client changes state directly, and no client has a private path. The design follows named production references. A Redux store changes only through dispatched actions, and Visual Studio Code calls every action through one command registry. Chromium runs the tasks of a sequence in order.

## Threads and Data Flow

The frame thread owns the window, ImGui, the renderer, the GPU resources and the command drain. No other thread calls ImGui or the GPU resources. It does no file access, no network wait, no SQL query and no model wait. Each other thread owns a fixed set of objects and passes bounded messages, never shared mutable state. Examples are the hub thread, the capture encoder of Caliper API, the model runner, network sources, agent I/O threads and job workers. In a script process, the thread that publishes an offscreen frame holds its mutable UI contexts, and two threads cannot hold them simultaneously.

Data flows one way, from tensors to pixels. A Python run computes on its run thread, and a pump thread feeds the native sender. The sender writes Caliper Net frames without the Python GIL. The app copies each frame into its own buffers, and the frame thread draws from them. [Data Flow and Threads](data-flow-and-threads.md) gives the pipelines, the processes and the full thread table.

## Extension Rules

The layers tell a contributor where new work goes. A new module or file goes into the lowest layer whose allowed dependencies cover all of its includes. A new generated table goes to the root of the lowest layer that uses it, and `registry/` is its only source.

A file for one OS carries the OS in its name, such as `_mac`, `_win`, `_linux` or `_posix`. Each module keeps these files in its own `platform` folder. CMake selects the implementation for the target system. If modules need the same service, the lowest layer that needs it owns the implementation. A new graphics backend adds one file to the graphics layer in `compute`, named after its graphics interface, such as `metal_backend.mm`. A new GPU adds one device adapter folder, `src/compute/device/<name>/`, one row in the registry file, and a runner or a machine with that GPU for the conformance suite. It edits no shared file. When no graphics backend imports the external memory of the new adapter in place, the views still work through a copy, and the in-place import is one method in one backend file. No folder on the include path takes the name of a graphics interface, because a folder named `vulkan` hides the system header `<vulkan/vulkan.h>`.

A new interface for other code, such as a language binding, goes to `sdk/<language>/`. It uses only `protocol`, `compute` and the public headers. It reaches a running app through Caliper API and Caliper Net, never through app internals.

A new instrument kind adds its manifest `kind` value and its format checks to `core`, and its loader and host to `runtime`. Its term goes into `registry/names.toml` and the glossary before the code uses it. Its edits are commands, and the kind adds no state path of its own.

A new command adds one row to the command table and one handler in the `core` module that owns its state. [Generated Files and Manual Mirrors](code-conventions.md#generated-files-and-manual-mirrors) gives the rule for its generated references. A new client feature that changes state uses an existing command or adds one, and it adds no other path.

## Migration State

The `protocol` targets build with `-DCALIPER_TOP_LAYER=protocol`. The browser uses `caliper_wire`, the Python sender uses `caliper_sender`, and the hub uses both. The `caliper_net_tests` target checks all three.

The source files now use the layer folders above. The live client and its POSIX test are in `src/compute/live/`. The views are in `src/runtime/live/`. The four interfaces are in `sdk/instrument/`, `sdk/python/`, `sdk/cpp/` and `sdk/c/`.

Caliper Py reads [copy counters and frame statistics](../cpp/embedding-api.md#copy-counters-and-frame-statistics) through the embed C interface. It needs no renderer header.

The `cli` build compiles the subcommands and template once. The app and the command tests link `caliper_cli`.

The `agent` build adds ACP, MCP and the sidecar to the headless tools. The MCP tests use the subprocess library for child processes.

The `core` build has separate targets for jobs, stores, platform services and subprocesses. The Python loader and agent clients use `caliper_subprocess`.

The `compute` build includes the live client, producer, graphics backends, programs and sender libraries. The Linux sender job omits the upper layers from its checkout.

Native hosts register one `LuauChecks` provider from `runtime` for blueprint validation and session commands. The loader supplies the registration object to its hosts. Command hosts without a loader link the object directly. A session refuses to open without a provider.

The draw runtime uses the same provider on native hosts and in Caliper Web. Each caller passes the source check to the manifest validator in `compute`. The validator receives a verdict with the source location. Only the session requests lint findings and gesture data.

The tests in `compute/programs` use the manifest verdict. The engine tests check bytecode. The library layout test uses the blueprint parser in `tests/commands/`. The command server test there uses the Caliper MCP client. The memory pressure suite covers jobs and the hub. The wire suite checks live programs.

The runtime builds the instrument loader, renderer, UI and instrument process without app sources. It also supplies the Python embed extension. The app owns desktop preferences, background activation and demo publication.

The CPU conversions and lookup tables in `caliper_colormaps` serve both the shader tests and the tensor bridge. The GPU suites need no renderer.

The WGSL suite in `tests/commands/` compares compiler output with generated shaders. The Metal tests in `tests/interface/gfx/` use the renderer and the tensor bridge for colormap readbacks. The Vulkan tests there draw library pieces.

The move script, rules and index map are in `tools/`. The map gives the new path for each file in the original index. [Ordered Layers](../roadmap/plan.md#ordered-layers) gives the sequence of changes.

Most properties do not hold. The table states the state of each property.

| Property | State Today |
|---|---|
| One reference | Holds. The last scan gave one home to each rule copy and plan copy that it found, and the other pages link to that home. |
| Ordered layers | The native targets follow the layer order. `CALIPER_TOP_LAYER` selects the last layer in the build. |
| Enforced boundaries | Partly holds. The Linux sender job builds with only `protocol`, `compute` and the SDK. The headless builder needs no window, and `caliper_sdk_install` keeps instruments away from `caliper/embed.h`. No tool checks include direction. The session uses `LuauChecks` for piece analysis. The `blueprint.check` command applies the frame budget and shares its warning format with offscreen draws. No file in `core` includes a header from `runtime`. |
| One command path | Partly holds. Caliper API, Caliper MCP, Caliper AI and Caliper Web submit commands to `CommandQueue`. Deferred actions in `src/app/main.cpp`, the Luau run controls and the live run bar still change state outside the queue. Slow commands drain on a job thread while the frame skips the session, and approval cards close after a wait. |
| One name per concept | Partly holds. `tools/registry.py --check` checks product names and retired terms in listed copies. Older names, such as `ui_piece`, widget and project, remain in files and types. |
| Generated surfaces | Partly holds. `registry/` generates names, codes, limits, versions and environment tables, and the command table generates [Caliper MCP Commands](../reference/mcp-commands.md). The [Caliper API](../agents/http-api.md) page is written by hand, and Caliper Py and Caliper JS have no generated command bindings. |
| Tests as product code | Does not hold. The builder modules keep their tests beside them, and the builder suites drive the session headless. Tests across modules use the folders under `tests/`. Each module has a test target. The `module` label selects the suites from the former shared executable. App lifecycle changes, such as Home, Detach and a workspace open, need the hidden app and the scripted interface drivers. A first count on `main` found 189 sleep calls in 98 test files and 79 lines with a numeric wait or time limit in 43 files. |
| Platform code in platform folders | Does not hold. Some OS files still sit beside shared code. Files for one OS already carry the OS in their names. The graphics layer has its backends and an import of external memory, but no device adapter exists. The Metal and CUDA memory code sits in the live client, the producer, the renderer and the SDK sources. A count on 20 December 2026 found 854 conditions on an OS or a GPU in 178 files that carry no OS or graphics interface in their place. |
| No unused or repeated code | Does not hold. 28 product files and 23 test files have more than 2,000 lines. No tool checks for unused code or for repeated code. The MNIST demo keeps numbered copies of its pieces, such as seven versions of `mnist_class_axes`. |
