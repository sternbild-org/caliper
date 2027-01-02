# Development

This section serves contributors who build, change, and test Caliper from source. Users who want to install and run Caliper start at [Installation](../introduction/installation.md). External C++ instrument authors build shared libraries against the installed `caliper-sdk` package instead of this source tree, and they start at [Instruments](../instruments/index.md). The root `AGENTS.md` gives the initial read order for contributors.

```mermaid
flowchart LR
    src["Source Tree"] --> build["Local Build"]
    build --> tests["Test Suites"]
    tests --> ci["CI Workflows"]
    ci --> main["Main Branch"]
```

## Read Order

Before a first change, read the first four pages below, then the Plan and the Glossary. For interface work, also read UI Principles.

1. [System Architecture](system-architecture.md) states the properties of a clean codebase, the layers, the command path, the rules for new work and the migration state.
2. [Code Conventions](code-conventions.md) states naming, file placement, threads, errors, limits, generated files, documentation, commits and pull requests.
3. [Testing](testing.md) states the test suite design, the test rules, the suites, the merge run and the local real-model gate.
4. [Development Practices](development-practices.md) states the practices of the work, the scope of a change, the method for parallel work and the response to a returned fault.
5. [UI Principles](ui-principles.md) states the structure rules for the text, layout and behavior of the interface.

[Source File Structure](source-file-structure.md) states what one file holds and how its content is ordered. Read it before you add or split a file. [Project Tools](project-tools.md) lists the tools and formats of the project and their decisions. The [Glossary](../reference/glossary.md) gives the one name of each concept. The [Plan](../roadmap/plan.md) gives the order of the work.

## Setup

[Setup and Build](setup-and-build.md) covers submodules, toolchains, CMake presets, Caliper Py extensions, Caliper JS bundles, WebAssembly views, shader generation, and documentation checks. [Caliper JS Package](caliper-js-package.md) describes the private archive. [Testing](testing.md) gives the commands for individual suites.

## Subsystems

Six pages describe the current subsystems in detail. [Module Map](module-map.md) inventories every source directory, native target, Python module, Caliper JS bundle, and Rust crate. [Data Flow and Threads](data-flow-and-threads.md) traces the processes, live view streams, command queues, and interpretability RPC across threads and locks. [Owners and Ends](owners-and-ends.md) lists each owner and end statement, and [App Actions](app-actions.md) maps window and Caliper API actions to commands and direct operations. [Graphics and Pieces](graphics-and-pieces.md) documents `caliper_gfx`, integer-key colormaps, shader translation, `ScenePieces`, `DrawRuntime`, and the WGSL piece sandbox. [UI Pieces](piece-interfaces.md) specifies the `ui.luau` piece format, its immediate-mode interface, sandbox limits, the Luau type-check step, and native and WebAssembly builds.

## Extensions

Six guides document the main extension points in the codebase. [Library Piece Addition](library-piece-addition.md) explains standalone library pieces, entity overrides, scene routes, and WGSL sandbox caps. [Command Addition](command-addition.md) describes command table rows, schema limits, approvals, and reference generation. [Control Kind Addition](control-kind-addition.md) documents the frozen blueprint controls and Caliper Net wire-protocol controls.

The remaining three guides cover panel primitives, data ingestion, and interpretability backends. [Panel Primitive Addition](panel-kind-addition.md) documents the frozen `blueprint::Primitive` set, stock UI piece lowering, and visual taxonomies. [Data Source Addition](data-source-addition.md) covers workspace Python loaders, native C++ readers, catalog providers, live transports, telemetry feeds, and named tensor publication. [Model Family Addition](model-family-addition.md) explains how model families, sparse dictionary adapters, memory guards, probes, feature indexes, attribution graphs, and wire RPC plug into `sdk/python/caliper/interp/`.

## CI and Platforms

[CI](ci.md) details every GitHub Actions workflow, its triggers, the required checks, the merge queue, caches, and failure artifacts. [Platform and Memory](platform-and-memory.md) covers telemetry interfaces, Metal unified memory, Vulkan and CUDA interoperability on Windows and Linux, shared-memory sessions, DuckDB sizing, and interpretability memory budgets. [Compatibility and Epochs](compatibility-and-epochs.md) explains independent version rules for Instrument ABI, host services, Caliper SDK, instruments, and stored data.
