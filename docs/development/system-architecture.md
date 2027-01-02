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

Ten properties define a clean Caliper codebase. A change that breaks one of them is a defect, also when every test passes. The list is closed, and a new property needs a change to this page.

1. **One reference.** This page and the three standards pages describe the structure and the code rules. Other pages and files link to them and do not repeat them.
2. **Ordered layers.** Product code sits in eight layers in one fixed order. A layer uses only the layers before it.
3. **Enforced boundaries.** The build fails on an include, an import or a link that goes against the layer order. A rule that no tool checks does not count as a boundary.
4. **One command path.** Every state change is a command with an origin, in one queue that one thread drains. Each command passes one input check, one permission decision, one journal and one reply form. Thus Caliper App, Caliper Web, agents and Caliper API can do the same things, within the role of each client.
5. **One name per concept.** Code, commands, formats, docs and the interface use one term for each concept. `registry/names.toml` and the [Glossary](../reference/glossary.md) define the terms, and the check for retired terms passes.
6. **Generated surfaces.** The command table and `registry/` generate every surface that names a command, a code, a limit or a product name. Nobody edits a generated file or copies a registered value by hand.
7. **Tests for what must be correct.** A test exists for a subject that must be correct: the protocol and the file formats, memory and threads, the approval path, the numbers that an instrument shows against the tensor, and the real-model demos as the check of the whole. A person judges the rest at the demo. A test takes the cheapest form that proves its subject. It waits for events, and it has no time limit, no sleep and no retry. Each module has its tests beside it and its own test target, under the same layer rules, names and file shape rules as product code.
8. **Platform code in platform folders.** OS code sits only in platform folders. GPU code for one vendor or one graphics interface sits only in a device adapter folder or in a graphics backend file named after its graphics interface. Shared code has no condition on an OS or a GPU. Shared types describe memory and synchronization mechanisms. A new GPU adds one adapter folder and one registry row. Copy, in-place import and ordered reads require no shared code changes.
9. **No unused or repeated code.** A build target, a test or a package reaches every file. Tools check for unused code and report repeated code. Each product file and test file holds a cohesive area that a maintainer works on as a unit. [Code Conventions](code-conventions.md#file-shape-unused-code-and-repeated-code) gives the file shape rule.
10. **Standard formats and tools.** Where an established format, library or tool does a job, the project uses it. A format or a tool of the project exists only where no established one does the job, and its page states the reason.

## Layers

Product code under `src/` divides into eight layers: `protocol`, `compute`, `core`, `gpu`, `runtime`, `agent`, `cli` and `app`. The order is the dependency order, and code in a layer can use only the layers before it. Each layer is one folder, `src/<layer>/`, with one or more CMake targets. The layer folders are flat siblings, because a nested folder suggests a dependency that the order can forbid.

<!-- by hand: CMakeLists.txt sets the layer order in the _layers list. -->
| Layer | Holds | Can Use |
|---|---|---|
| `protocol` | Caliper Net wire codecs, the WebSocket hub, base utilities such as app paths and hashes, and the generated codes, versions and environment tables. It holds no GPU code. | Nothing in `src/` |
| `compute` | The graphics layer with its Metal, Vulkan, CUDA, WebGPU and recording backends, the device adapters, the live client over shared memory, the producer runtime, the GPU program sandbox and the piece library | `protocol` |
| `core` | The headless builder: the command queue and table, journal, history and permissions, the session of a workspace, the blueprint format, operators, catalog, loaders, stores, jobs, the model runner, and a platform folder for processes, devices and feeds | `protocol`, `compute` |
| `gpu` | Colormap tables and the shader programs of the renderer, generated for each backend | `protocol`, `compute`, `core` |
| `runtime` | The instrument runtime: renderer, scene, draw runtime, audio, theme and dock layout, loading stages, the Luau interface engine of UI pieces, blueprint runtime, live views, catalog providers, the embed core, the tensor bridge and the instrument host | `protocol`, `compute`, `core`, `gpu` |
| `agent` | The ACP client, Caliper MCP and the glue of Caliper AI | `protocol`, `compute`, `core`, and the public interface of `runtime` |
| `cli` | Caliper CLI, the command line of the `caliper` executable and its subcommands | `protocol`, `compute`, `core`, `runtime`, and the public interface of `agent` |
| `app` | Caliper App: the entry point, the app shell, pages, the builder interface, connection indicators, the Caliper API server and the OS services of the app | Every layer before it, and `agent` only through its public interface |

The `cli` layer sits before `app`, because the `caliper` executable parses its command line before it opens a window. The headless builder is split by purpose: its state and commands go to `core`, and its agent modules go to `agent`. The ImGui code that shows the builder is part of `app`.

The public C and C++ headers of Caliper SDK and Caliper C++ stand below every layer. Every layer can include them, and they include nothing from `src/`. The other top-level folders have fixed roles too:

<!-- by hand: This table states the policy for what each folder holds and can use. -->
| Folder | Holds | Can Use |
|---|---|---|
| `sdk/` | Caliper SDK for instruments, Caliper Py, Caliper JS, Caliper C++ and the C headers of the embed library | `protocol`, `compute` and the public headers |
| `web/` | Caliper Web pages, the browser build and the WebAssembly module | Caliper JS, `protocol`, `compute`, `core`, `gpu`, `runtime` |
| `examples/` | Built-in demos and example instruments | `sdk/` |
| `tests/` | Tests that span modules, in one folder for each kind, and the shared fixtures | Every layer |
| `tools/` | Build, package, CI, check, and generator scripts in purpose folders, with no loose root files | Product code uses none of it |
| `registry/` | The TOML source of product names, codes, limits, versions, demos and environment variables | It is the only source of generated constants |

Product code cannot include files from `tests/`, `tools/` or `examples/` at the repository root. This rule does not cover `tests/` folders inside modules. Module tests can use the shared fixtures in the root `tests/` folder. Tests of examples go in that folder or in the folder of the example.

[Test Structure](testing.md#test-structure) gives the folders of module tests, of tests that span modules and of shared fixtures. [Test Suite Design](testing.md#test-suite-design) gives the kinds of tests and their rules.

Standard tools check the boundaries. Chromium `checkdeps` reads the `DEPS` files of each layer and its modules and checks each C and C++ include. The `PUBLIC_HEADER` property of each CMake target defines the public interface of its module. The include check reads this property. The [link check](ci.md#source-boundaries) rejects a native target that links to a later layer. It applies the same rule to object files from another target and to explicit build order. It follows links through targets outside the layers. Import Linter checks the layers of Caliper Py. The ESLint rule `import/no-restricted-paths` checks the boundary between `sdk/js/` and `web/`.

The standard tools do not check platform conditions. The platform check in `tools/boundaries/platform/check.py` reads the preprocessor conditions of the native sources and rejects each condition on an OS or a GPU in shared code. It also rejects each read of the OS name in Python outside a platform package. [Code Conventions](code-conventions.md#file-placement-and-includes) gives the placement, include and import rules that follow from the layers.

### Module Dependencies

The module that owns a concept sits below its users. A mutual include makes each module require the headers of its user. The table gives the directions that `checkdeps` enforces within a layer. The rules cover module tests because these tests must compile with the dependencies of their module.

<!-- by hand: This table states which module can depend on another module and why. -->
| Layer | User | Owner | Reason |
|---|---|---|---|
| `protocol` | `net` | `base` | The hub uses the memory budget to limit the data it keeps. |
| `protocol` | `platform` | `base` | The OS files implement the path and process functions that app paths and load records require. |
| `compute` | `gfx` | `device` | Graphics backends import the external memory that device adapters describe. |
| `compute` | `producer` | `device` | The producer uses the tensor layout that device storage checks before import. |
| `core` | `blueprint` | `text` | The blueprint validator uses the bound text grammar and its field limit. |
| `core` | `jobs` | `platform` | Jobs use the crash guard and implement the cancellation interface for child processes. |
| `runtime` | `blueprint_runtime` | `loading` | A blueprint draw uses the progress and covers of the page. |
| `runtime` | `draw` | `interface_engine` | The draw runtime uses the piece validator and supplies the selection mask for a piece. |
| `runtime` | `embed` | `renderer` | The embed core asks the renderer factory for a backend. |
| `runtime` | `instrument_process` | `instrument_host` | The loader owns the session and its lifetime. |
| `runtime` | `live` | `embed` | The stream supplies the slot image that the embed core retains for display. |
| `runtime` | `live` | `interface_engine` | The scene provides the viewport for a piece. |
| `runtime` | `interface_engine` | `loading` | A panel reports its load stage to the page. |
| `runtime` | `tensor_bridge` | `renderer` | The bridge uses the renderer interface and the same byte range for each tensor import. |
| `runtime` | `live` | `scene` | The scene controller applies pointer motion to the camera. |
| `app` | `builder` | `alive` | The builder draws the activity indicators that `alive` maintains. |
| `app` | `alive` | `chat` | The indicators read the header and items of the conversation. |
| `app` | `builder` | `api` | The session uses the response format of the launch command. |
| `app` | `api` | `shell` | The server sends diagnostics through the shared output stream. |
| `app` | `builder` | `chat` | The side chat stores its conversation, and the diff cards draw its compact diff lines. |
| `app` | `builder` | `pages` | The builder binds document actions to the landing screen and workspace tabs. |
| `app` | `builder` | `shell` | The builder publishes the files that the shell selects for a demo. |
| `app` | `pages` | `shell` | The landing screen reads the demo catalog and workspace choice. |

## Device Adapters

GPU code differs along two axes, and each axis has one interface in `compute`. The draw axis is the graphics interface that draws a frame: Metal, Vulkan or WebGPU. The graphics layer covers it with one backend file for each graphics interface. The memory axis identifies the device that holds the framework tensors. It includes CPU memory, Metal and CUDA. A device adapter covers it. The two axes meet in one neutral description of external memory. A device adapter exports that description, and a graphics backend imports it in place when it can and copies when it cannot. This is the design of the execution providers of ONNX Runtime and of the backend folders of Dawn: one interface in shared code, one folder for each implementation, and a registry.

A device adapter is one folder, `src/compute/device/<name>/`. It implements one interface, `DeviceAdapter`, with these parts:

<!-- by hand: This table describes the design responsibilities of the parts of a device adapter. -->
| Part | Purpose |
|---|---|
| Probe | Lists the devices of its kind with name, memory and the unified memory flag |
| Segment | Creates and opens the memory that a producer process and a viewer process share |
| Tensor memory | Wraps the memory of a framework tensor in place, from its DLPack description, with no copy |
| Synchronization | Reports when a write of the producer is complete. A reader thus never sees a partial snapshot |
| Registered Storage | Allocates pages that the processor and the device address, and checks that the device maps each byte of a tensor |
| Kernels | Compiles and runs the compute kernels of the vendor on device memory, as an optional part |
| Graph Captures | Lets the calls of a Caliper thread leave a graph capture of the script whole, as an optional part |
| Capabilities | States which of these parts work in place and which need a copy |

The `host` adapter wraps CPU tensors in place. A view copies the data at upload. This adapter supports machines without a GPU and views from Caliper Net. Caliper Web uses the WebGPU backend with the `host` adapter.

The public seam of the instrument side stays as it is. An instrument fills a `CaliperTensor`, whose `device` field is a `CaliperDeviceKind`, and passes it to the tensor bridge service ([Zero-Copy Tensors](../python/zero-copy-tensors.md)). The tensor bridge in `runtime` selects the adapter by that kind, and the live client and the producer select it in the same way. Thus each path of that page is one adapter with one graphics backend, and no condition in shared code selects a path.

Shared code reaches an adapter only through the interface and the registry. A registry file, `registry/devices.toml`, lists the device kinds with the values of `CaliperDeviceKind`, which do not change, and it generates the kind tables of C++, Caliper Py and Caliper JS. CMake compiles an adapter folder only on a platform that has its device. Caliper Py finds the device of a tensor through the DLPack protocol in one module, and no other Python module names a device kind. One conformance suite runs against every registered adapter, and an adapter is complete when it passes that suite.

## Command Path

Every state change of a workspace or of the app is a command. Each command has a name and an origin. The origin is `ui`, `builder`, `agent`, `mcp`, `api` or `viewer`. The command table declares each command with its arguments, its effect, its thread, and whether agents can call it. [Command Addition](command-addition.md) gives the steps for a new command.

Each journal entry has a sequence number, a time and an origin. Today the default journal records each completed [session change](../agents/scene-and-state-tools.md#tool-kinds) and [model evaluation](../agents/run-control-and-events.md#read-only-model-evaluation) from chat, inline chat, Caliper MCP or Caliper API. Chat, inline chat and pieces share the `agent` origin, and the client name distinguishes them. These commands from a piece or a person at a window add no entry. The commands leave undo and redo intact for all senders.

One queue, `CommandQueue`, holds the commands in order, and one thread drains it. The drain thread is the frame thread, because that thread owns the window, ImGui and the GPU resources. A headless session drains the same queue without a window. A slow command checks its arguments on the drain thread, starts a job and returns. When the job ends, its result goes into the queue as a reply item, and the drain thread applies it. Thus no job changes the session, and the frame never skips it.

The Builder canvas reads the open blueprint, history and panel data from the frame. A staged draft has its own page. Each window and `page.snapshot` keep the displayed instrument until the draft passes its checks. When the draft and the displayed instrument match, the Builder uses the same page.

Inline chat requests a private preview page with the diff. The publication resolves its panels with the same rules as the displayed page. A read of this frame does not extend the idle period of the preview.

The status bar, settings and chat share the active modes, saved modes, rules and notices of one permission revision. If a save fails, the frame keeps both the active and the saved mode.

The job record and the local caller share one immutable result. The command queue passes a reference to the caller when the job ends. For `events.wait`, the drain selects the fields that the client can read. The transport encodes each job result once. Other authorized reads use that text.

One event stream reports every background result: job progress, run changes, approvals, picks and errors. The registry holds each approval until a decision, command cancellation or session closure. After each drain and before the draw, the frame thread builds one snapshot of the state. The draw of Caliper App and the page of Caliper Web read the same snapshot, which names the last journal sequence number that it includes.

Caliper App windows, Caliper Web pages, agents and programs that call Caliper API are all clients of the command path. A client submits commands, reads events and reads snapshots. No client changes state directly, and no client has a private path. The design follows named production references. A Redux store changes only through dispatched actions, and Visual Studio Code calls every action through one command registry. Chromium runs the tasks of a sequence in order.

### Command Path Design

This section gives the decided design of the path with the reason of each point. [One Command Path](../roadmap/plan.md#one-command-path) brings it into the code, and [Migration State](#migration-state) gives the state today. A command takes these steps in this order:

1. **Caller.** The transport authenticates a connection one time and builds one caller value with the origin, role, client and connection.
2. **Input check.** One validator checks the arguments against the schema of the row and applies the defaults. The handler reads one immutable checked value. It checks only what the schema cannot state, such as the existence of a target.
3. **Permission decision.** One function reads the row, the caller, the checked arguments and the session policy. It answers allow, ask or refuse.
4. **First journal record.** The door writes the decision before the execution. If this write fails, the door refuses the command and no state changes.
5. **Execution.** The drain thread runs the command and gives each state change the next revision number.
6. **End.** The second journal record holds the outcome. The caller gets a result, an error with a registered code or a job.

These decisions give the steps their form:

- **Order.** The order is that of the Kubernetes API server, but the input check comes before the permission decision. The reason is that the decision and the approval card read only checked arguments.
- **Scope.** Each change of lasting state is a command, also in the settings, the project management and the chat. A private action of the app window has a row too, because an action with no row gets no input check. The published surfaces omit that row.
- **Declaration.** The row holds each fact that the path reads, with the effect of each form of the command. Thus the code holds no list of command names, and no command is divided.
- **Validator.** The schemas are documents of JSON Schema 2020-12 with `$ref` and `$defs`. An established library that passes the official test suite checks them, as property 10 requires.
- **One check.** Caliper CLI, Caliper MCP and the built-in agent do no check of their own. The reason is that a second check is a second statement of one fact.
- **Permission rules.** The present rules first move into one function with no change. A later change of a rule is then a change of one table row.
- **Agent modes.** The modes Ask and Read only get new names. The link levels for an audience keep these words, because an audience sees them.
- **Queue lifetime.** The door and the queue belong to the app process. Thus an action that replaces a session is a command too, and a host with no window can run it. A queued session command carries the generation of its session. A command for an ended session gets a refusal with a registered code.
- **Journal.** The journal records each command of each caller, except reads and drag samples. A refusal of the permission decision has a record. A failed input check has none, because the door took no decision. A command with no effect has both records, because the first record cannot know the effect. If the second write fails, the reply stays true and an app event reports the failure.
- **Revision.** The reply, the events and the snapshots carry the revision that they show. Thus a client knows when another window shows the effect of its command. The reference is `resourceVersion` of Kubernetes and the document version of the Language Server Protocol.
- **Errors of Caliper API.** An HTTP error is a problem document of RFC 9457 with the registered code as a member. A client then reads errors with a standard parser.
- **OpenAPI document.** The app serves the document of its own version, read only, as FastAPI and the Kubernetes API server do. A client then reads the commands of the app that it talks to.
- **Session close.** The close stops the admission of new commands. Each accepted command, job and run then ends with its own reply, and no owner is released. The last save runs next, and its result goes to the close command. If the save fails, the close replies with the error, the admission opens again and the session stays open with each owner. If the save passes, each owner stops and is released, and the session end follows. Visual Studio Code also keeps a window open when its save fails.
- **Forced end.** A close waits for the running work with no time limit, and the window shows the close. A second explicit request forces the end of that work, as Stop and then Kill do in IntelliJ IDEA. The reason is that a request needs no duration.
- **Proof by structure.** Only the door can submit to the queue. Thus a second path does not compile, and no scan looks for one.
- **Argument tests.** One standard tool reads the OpenAPI document and tests the arguments of each command. Thus no test by hand exists for each field.
- **Internal client.** The generated command bindings of Caliper Py and Caliper JS stay internal until [One Name per Concept](../roadmap/plan.md#one-name-per-concept) settles the command names.

## Threads and Data Flow

The frame thread owns the window, ImGui, the renderer, the GPU resources and the command drain. No other thread calls ImGui or the GPU resources, with one exception. A compile worker for each device creates the programs and pipelines of a scene as private objects, and the frame thread takes them when they are complete. The frame thread does no file access, no network wait, no SQL query and no model wait. Each other thread owns a fixed set of objects and passes bounded messages, never shared mutable state. Examples are the hub thread, the capture encoder of Caliper API, the model runner, network sources, agent I/O threads and job workers. In a script process, the thread that publishes an offscreen frame holds its mutable UI contexts, and two threads cannot hold them simultaneously.

Data flows one way, from tensors to pixels. A Python run computes on its run thread, and a pump thread feeds the native sender. The sender writes Caliper Net frames without the Python GIL. The app copies each frame into its own buffers, and the frame thread draws from them. [Data Flow and Threads](data-flow-and-threads.md) gives the pipelines, the processes and the full thread table.

## Extension Rules

The layers tell a contributor where new work goes. A new module or file goes into the lowest layer whose allowed dependencies cover all of its includes. A new generated table goes to the root of the lowest layer that uses it, and `registry/` is its only source.

A file for one OS carries the OS in its name, such as `_mac`, `_win`, `_linux` or `_posix`. A new platform adds such files to the platform folder of `core` or `app`. A new graphics backend adds one file to the graphics layer in `compute`, named after its graphics interface, such as `metal_backend.mm`. A new GPU adds one device adapter folder, `src/compute/device/<name>/`, one row in the registry file, and a runner or a machine with that GPU for the conformance suite. It edits no shared file. The adapter declares its exports in the registry. A backend declares which mechanisms it accepts. A match permits direct import on the same device. Otherwise the adapter supplies host bytes for upload. An event orders a queue read after a producer write. A synchronous publisher needs no event. No folder on the include path takes the name of a graphics interface, because a folder named `vulkan` hides the system header `<vulkan/vulkan.h>`.

A new interface for other code, such as a language binding, goes to `sdk/<language>/`. It uses only `protocol`, `compute` and the public headers. It reaches a running app through Caliper API and Caliper Net, never through app internals.

A new instrument kind adds its manifest `kind` value and its format checks to `core`, and its loader and host to `runtime`. Its term goes into `registry/names.toml` and the glossary before the code uses it. Its edits are commands, and the kind adds no state path of its own.

A new command adds one row to the command table and one handler in the `core` module that owns its state. [Generated Files and Manual Mirrors](code-conventions.md#generated-files-and-manual-mirrors) gives the rule for its generated references. A new client feature that changes state uses an existing command or adds one, and it adds no other path.

## Migration State

Caliper C++ and Caliper SDK use the same device values from `registry/devices.toml`. DLPack assigns its own values for framework tensors, and the registry maps these values and the PyTorch names to device kinds. The registry also states whether a tensor stores a buffer object or a pointer. The C++ sender reads this property before it loads the producer library.

Caliper Py resolves a tensor in `caliper/_device.py`. The module reads the DLPack type and index, then asks the native adapter for the capabilities at that index. It also resolves the PyTorch names of requests that precede an allocation. The [device name check](testing.md#package-and-boundary-tests) keeps device names out of the other sources of Caliper Py and Caliper C++.

[Module Map](module-map.md) lists the eight source folders and their targets. The live client and its POSIX test are in `src/compute/live/`. The views are in `src/runtime/live/`. The interfaces are in `sdk/instrument/`, `sdk/python/`, `sdk/js/`, `sdk/cpp/` and `sdk/c/`. Caliper Web and the WebAssembly project use `web/`. Each file in `tools/` sits in a purpose folder, with no loose file at its root.

Caliper Py ships [metadata schemas](code-conventions.md#generated-files-and-manual-mirrors) for Caliper Net. The [wire tests](testing.md#wire-golden-frames) compare the encoder output with these schemas. Each codec still checks its own inputs.

Caliper Py reads [copy counters and frame statistics](../cpp/embedding-api.md#copy-counters-and-frame-statistics) through the embed C interface. It needs no renderer header.

The `cli` build compiles the subcommands and template once. The app and the command tests link `caliper_cli`.

The `agent` build adds ACP, MCP and the sidecar to the headless tools. The MCP tests use the subprocess library for child processes.

The `core` build has separate targets for jobs, stores, platform services and subprocesses. The Python loader and agent clients use `caliper_subprocess`.

The `compute` build includes the live client, producer, graphics backends, programs and sender libraries. The Linux sender job omits the upper layers from its checkout.

Native hosts register one `LuauChecks` provider from `runtime` for blueprint validation and session commands. The loader supplies the registration object to its hosts. Command hosts without a loader link the object directly. A session refuses to open without a provider.

The draw runtime uses the same provider on native hosts and in Caliper Web. Each caller passes the source check to the manifest validator in `compute`. The validator receives a verdict with the source location. Only the session requests lint findings and gesture data.

The tests in `compute/programs` use the manifest verdict. The engine tests check bytecode. The library layout test uses the blueprint parser in `tests/commands/`. The command server test there uses the Caliper MCP client. The wire suite checks live programs.

The runtime builds the instrument loader, renderer, UI and instrument process without app sources. It also supplies the Python embed extension. The app owns desktop preferences, background activation and demo publication.

The `src/runtime/live/` module handles a press on a scene. Its headless target `caliper_live_camera_tests` links the scene model. The scene tests need no code from `src/runtime/live/`.

The UI module groups fonts, window bars and dock layout in `caliper_layout_tests`. The interface engine keeps the Luau and panel host cases in `caliper_ui_tests`.

The CPU conversions and lookup tables in `caliper_colormaps` serve both the shader tests and the tensor bridge. The GPU suites need no renderer.

The WGSL suite in `tests/commands/` compares compiler output with generated shaders. The Metal tests in `tests/interface/gfx/` use the renderer and the tensor bridge for colormap readbacks. The Vulkan tests there draw library pieces.

The tracked source folders match the [Layers](#layers) table. [Layout Checks](ci.md#layout-checks) covers this comparison and the test locations in [Test Structure](testing.md#test-structure).

Caliper App copies the help pages from `docs/` with their relative paths and links intact.

The entry point in `src/app/main.cpp` starts `CaliperApp`. The [source files](module-map.md#caliper-app-and-public-interfaces) in `src/app/application/` group methods by area. CMake compiles each file separately, but the methods still share the fields of `CaliperApp`. The frame thread still applies deferred actions and releases page resources after the draw.

The start screen fixture supplies the same clock and page code to two executables. `caliper_pages_tests` owns the page cases. `caliper_demo_workspace_tests` exercises the demo commands and the shell.

Most properties do not hold. The table states the state of each property.

<!-- by hand: This table assesses the current state of each architecture property. -->
| Property | State Today |
|---|---|
| One reference | Holds. The last scan gave one home to each rule copy and plan copy that it found, and the other pages link to that home. |
| Ordered layers | Holds. CI checks the layer folders, and `CALIPER_TOP_LAYER` selects the last layer in a native build. No two modules in the same layer include each other. |
| Enforced boundaries | Holds. [CI](ci.md#source-boundaries) checks includes, imports and native target links. The include check applies the rules to the file that each include names. Native includes, Caliper Py imports, Caliper JS imports and platform conditions pass without exceptions. Each host supplies `LuauChecks` to the session for piece analysis. The `blueprint.check` command applies the frame budget and shares its warning format with offscreen draws. No file in `core` includes a header from `runtime`. The link check reads the targets of the native builds on Linux, macOS and Windows. The separate CMake project in `web/wasm/` builds `caliper_view_layer` and `caliper_page_runtime` from the sources of several layers. These targets have no layer, thus the link check does not read that project. The include check reads the files in `web/wasm/src/` and `src/` that the project compiles. |
| One command path | Partly holds. Caliper API, Caliper MCP, Caliper AI and Caliper Web submit commands to `CommandQueue`. The surfaces do not share one input check, one permission decision and one reply form yet, and the journal does not record each command. The Jobs tray reads a list of jobs in the frame. The list changes with the job events and excludes command results. Command clients read [job, approval and app events](../reference/wire-protocol.md#command-events) from the workspace ring. [App Actions](app-actions.md) lists the window actions, their commands and the direct changes that remain. The Luau run controls, the run bar and the stream viewers at the app hub submit the registered run commands. Each completed edit has one journal entry. Approval requests return their ID at once. The registry publishes consent before execution. The approval cards, chat and activity indicator read one list of pending requests and decisions from the frame. This list stays in the app. Only `approval.result` returns command output. The caller can withdraw a request with `approval.cancel`. The worker commands return job IDs. A workspace worker sends replies to the queue. Only the drain applies them and publishes the job ends. The frame can read the session during a job. At quit and at workspace changes, Caliper App submits `session.close` and drains job replies until the final session event. One queue orders commands, approval decisions and job replies. A Builder gesture occupies one position in that queue. The registry runs each edit in order. If a later edit fails, the drain reverses the group before the next command. The frame thread drains that queue, and a headless session uses one drain thread. The command table marks `capture.frame` as a barrier. A later command waits until the frame readback succeeds or fails. The session publishes the catalog once per revision. The Builder pane uses the same entries for the source list, edit checks and node editor. The graph reads program status, values and retained steps from that frame. The activity indicator uses the same steps and the accepted evaluation for each panel. Stroke Evidence reads the retained frames and the accepted pair from the snapshot. The queue records the pair after all panels accept the replay. The app draws heatmaps, images, tables, histograms, series, point plots, text, scenes and pieces from the frame snapshot that `page.snapshot` reads at the app cursor. The page reads its title and unsaved changes from the displayed document in that frame. The landing screen reads the retained run and the save dialogs read the editor document from the frame. Ask in Chat keeps that document until the context arrives. A file outside the workspace has a separate page in the local frame. It leaves the open instrument and its command notices intact. The offscreen tools wait for data from the workspace before each capture. Controls read their values and the run attachment from the same frame. The draw reads the selected resource at that cursor. The native renderer also receives the retained versions for prefetch. The transport reads the published cursor and submits cursor commands. A piece submits its state, selection and cursor changes to the same queue. |
| One name per concept | Partly holds. `registry/names.toml` defines the terms for the [Glossary](../reference/glossary.md#terms). CI rejects an increase in the count of a retired word. Use `tools/registry/registry.py --retired-uses` to list the remaining uses. |
| Generated surfaces | Partly holds. `registry/` generates device kinds, names, codes, limits, versions and environment tables. `registry/commands.toml` supplies the command descriptors, the limited callers of Caliper API, the Caliper Py bindings, the Caliper JS types and [Caliper MCP Commands](../reference/mcp-commands.md). Caliper MCP and Caliper CLI use the descriptors for their tools and verbs. `registry/events.toml` generates the event schema, the event tables and the C++ records for jobs and the app. The [Caliper API](../agents/http-api.md) page, sidecar provider schemas and the other C++ command name lists still use manual definitions. |
| Tests for what must be correct | Does not hold. Some cases still check details of the interface that a person judges at the demo. The builder suites can submit commands to a session with no window. App cases still cover approvals and commands that run during a draw. Each module has a test target except `app/application`, because its sources compile only into Caliper App. On macOS, `caliper_gfx_tests` also covers `runtime/renderer` together with the tensor bridge. CI checks the locations of tests across modules under `tests/`. [Testing](testing.md#subjects-of-tests) gives the subjects and the order of review. [Old Tests](testing.md#old-tests) lists the remaining waits. |
| Platform code in platform folders | Partly holds. The public header `exportable_pool.hpp` and the `cuda` adapter both declare functions of the CUDA driver, as [Enforced Boundaries](../roadmap/plan.md#enforced-boundaries) states. [CI](ci.md#source-boundaries) rejects each preprocessor condition on an OS or a GPU outside platform folders, device adapters and graphics backends. CMake selects the platform files for paths, sockets, shared memory, workspace files and session services. CMake also selects platform services for runtime, agent, CLI, app and the SDKs. Python selects host services in the platform package. No such condition remains in shared code or in a test. The `host` adapter maps files for local sessions. Each session retains its own locks and publishes the name after it initializes the pages. The graphics layer imports `ExternalMemory` from `src/compute/device/external_memory.h`. The tensor bridge selects an adapter by device kind. The Metal adapter owns buffer imports for live views, the producer and native bindings. The CUDA adapter retains the stream context, shared pages and completion event. It owns the registered pages and retires them after the last consumer releases them. Its kernels part runs the GPU programs of a script. The producer shares one pass loop across graphics backends. A renderer can supply a slot image for direct display and hover. The `metal`, `cuda`, `host` and test adapters share a [conformance suite](testing.md#device-adapter-conformance). The protocol memory budget accepts device capacity from its caller. |
| No unused or repeated code | Partly holds. [CI](ci.md#unused-code) checks Python, Caliper JS and CMake target membership. These checks cannot prove that each function runs. Caliper App keeps workspace selection, run attachment and scripted input in separate files. The producer checks declarations separately from device execution. The session and browser mirror share cursor controls. The builder pane separates graph edits from draw code. Each component of the [file split list](../roadmap/plan.md#file-split-list) has its own files. Eleven files get their read after a later item of the plan changes them. No tool reports repeated code. Each MNIST piece folder holds the version that the demo blueprints pin. The Stroke Evidence coordinator also recognizes five earlier versions for saved workspaces. |
