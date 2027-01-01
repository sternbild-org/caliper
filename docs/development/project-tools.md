# Project Tools

[Standard Formats and Tools](../roadmap/plan.md#standard-formats-and-tools) defines three decisions. **Replace** assigns a job to an established tool after a trial proves that it catches each known fault and preserves the output. **Format** adopts a standard declaration and keeps the project generator. **Keep** identifies what the project would lose with the nearest alternative.

## Tool Folders

The first two tables use line counts from 29 December 2026 at commit `4b6a1d9a875d`. Each count uses `wc -l`, which counts line feeds in code, comments and blank lines. The counts exclude the test tree, files with `test` in the name and the sanitizer reproductions. A file without a line feed contributes zero.

The first table counts each source line in `tools/` once. A separate row identifies a job with a different decision or reason. The project keeps its C and C++ header readers. The rules in [Bound Tables](code-conventions.md#bound-tables) specify which declarations they can use.

<!-- by hand: Each decision requires judgment about which faults and outputs an established tool can reproduce. -->
| Job | Lines | Established Format or Tool | Decision | Reason |
|---|---:|---|---|---|
| 1. `bench` Load, training, memory, transport and viewer measurements | 4,542 | [PyTorch Profiler](https://docs.pytorch.org/docs/2.16/profiler.html), [Python timeit](https://docs.python.org/3/library/timeit.html) | Keep | A profiler cannot link each training step to a displayed frame or compare viewer costs across transports. |
| 2. `boundaries` Includes, imports, platform conditions, names, layout, test rules and lock file metadata | 1,649 | [Chromium checkdeps](https://chromium.googlesource.com/chromium/src/+/main/docs/dependencies.md), [Import Linter](https://import-linter.readthedocs.io/en/stable/contract_types/layers/), [ESLint](https://eslint.org/docs/latest/rules/no-restricted-imports) | Keep | Separate tools would duplicate the layer order for includes, imports and link lists. They also miss platform conditions in shared code. |
| 3. `ci` Builds, packages, public files, test coverage, merge results and caches | 906 | [CTest](https://cmake.org/cmake/help/latest/manual/ctest.1.html), [CMake file interface](https://cmake.org/cmake/help/latest/manual/cmake-file-api.7.html), [Git log](https://git-scm.com/docs/git-log) | Keep | One build cannot show which files, tests and artifacts the jobs on all platforms cover for the same commit. |
| 4. `ci` Unused Python and TypeScript code | 26 | [Vulture](https://pypi.org/project/vulture/), [Knip](https://knip.dev/guides/handling-issues#unrecognized-reference) | Keep | A Vulture confidence threshold also flags unused arguments that callbacks require. Knip needs explicit rules for bundles that the build copies without an import. |
| 5. `colors` Shared color tables and theme checks | 1,105 | [Design Tokens](https://www.designtokens.org/tr/2025.10/format/) | Keep | Color values alone omit the coefficients and sample rules that give each language the same colormap. |
| 6. `docs` Reference pages, tables, examples and links | 6,521 | [MkDocs](https://www.mkdocs.org/dev-guide/plugins/), [Python doctest](https://docs.python.org/3/library/doctest.html), [Python jsonschema](https://python-jsonschema.readthedocs.io/en/stable/validate/) | Keep | Site generation alone leaves tables out of the repository and the app. Test runners cannot classify fragments, recipes and output. |
| 7. `docs` C and C++ declarations in headers | 310 | [tree-sitter](https://tree-sitter.github.io/tree-sitter/), [libclang](https://clang.llvm.org/doxygen/group__CINDEX.html) | Keep | In a trial on 97 headers, tree-sitter matched all 2,520 facts from the readers. It had to recover from parse errors in 26 headers, and each page still needed project code for its rules. Thus a parser offers no clear reduction in code. If a fact has a declared source such as a schema, the registry or a message definition, use that source. Then remove the header reader for that fact. Check each remaining reader against an independent source when one exists. |
| 8. `interp` Document stream and feature index | 588 | [Arrow IPC](https://arrow.apache.org/docs/format/Columnar.html) | Keep | A batch offset cannot identify the document partition and token position for each example or restart. |
| 9. `latent_path` Capture and projection of model states | 65 | [PyTorch hooks](https://docs.pytorch.org/docs/2.16/generated/torch.nn.Module.html), [NumPy SVD](https://numpy.org/doc/stable/reference/generated/numpy.linalg.svd.html) | Keep | Neither tool aligns each image with its time step on common axes at the same scale. |
| 10. `navigation` Symbol lookup, file moves, includes and module maps | 1,305 | [clangd](https://clangd.llvm.org/features), [Git mv](https://git-scm.com/docs/git-mv) | Keep | Neither tool follows a source file across language boundaries, build targets and page links when the file moves. |
| 11. `package` Builds, downloads, archives and release checks | 1,881 | [CPack](https://cmake.org/cmake/help/latest/module/CPack.html), [cibuildwheel](https://cibuildwheel.pypa.io/en/stable/), [Emscripten](https://emscripten.org/docs/compiling/Building-Projects.html) | Keep | Separate builds cannot verify that the app, wheel and viewer contain the same assets or that examples use only the installed Caliper SDK. |
| 12. `package` Installation and removal | 1,213 | [CPack](https://cmake.org/cmake/help/latest/module/CPack.html), [pip](https://pip.pypa.io/en/stable/topics/local-project-installs/) | Keep | A package list cannot distinguish the components that Caliper installed from local additions that must survive removal. |
| 13. `registry` Bindings, catalogs, references and checks of source copies | 7,962 | [OpenAPI Generator](https://openapi-generator.tech/docs/generators/python/), [Python jsonschema](https://python-jsonschema.readthedocs.io/en/stable/validate/) | Keep | A schema or client generator cannot check each copy of a registered value across native code, language bindings and pages. |
| 14. `registry` Schema expansion and checks | 140 | [JSON Schema](https://json-schema.org/draft/2020-12/json-schema-core.html) | Format | Explicit variants can describe every field. The generator expands references and derives patches that omit the ID and accept null values. |
| 15. `registry` Product text | 34 | [gettext](https://docs.python.org/3/library/gettext.html) | Keep | A translation catalog separates messages from the code that displays them. The user workflow needs no translation. |
| 16. `registry` Retired terms in code | 271 | [Vale](https://docs.vale.sh/formats/code) | Keep | The default scan checks comments. It misses identifiers and product strings that the project compares with the base commit. |
| 17. `registry` Retired terms on pages | 111 | [Vale](https://docs.vale.sh/checks/existence) | Replace | Vale passed the trial. It found all 754 uses on the pages and flagged all 2,782 constructed cases. The project keeps the code scan. |
| 18. `sanitizer-suppressions` Reports, exceptions and driver examples | 0 | [ThreadSanitizer](https://clang.llvm.org/docs/ThreadSanitizer.html), [UBSan](https://clang.llvm.org/docs/UndefinedBehaviorSanitizer.html) | Keep | A suppression rule lacks the platform evidence and the steps that reproduce each fault outside Caliper. |
| 19. `sanitizers` Suite selection, GPU coverage and report analysis | 1,208 | [CTest](https://cmake.org/cmake/help/latest/manual/ctest.1.html), [llvm-symbolizer](https://llvm.org/docs/CommandGuide/llvm-symbolizer.html) | Keep | A test result alone cannot show which renderer ran or which project call produced each report. |
| 20. `shaders` Shader tables and SPIR-V checks | 593 | [Naga](https://docs.rs/naga/latest/naga/back/msl/index.html), [SPIR-V Tools](https://www.khronos.org/spir/) | Keep | A module validator cannot build the backend tables or extract the SPIR-V words from C headers. |
| 21. `shaders` WGSL translation to Metal and SPIR-V | 474 | [Naga](https://docs.rs/naga/latest/naga/back/msl/index.html) | Keep | The Naga command line lacks a Metal binding map. Caliper assigns slots across stages and reserves slots for vertex buffers. |
| 22. `site` Figures, code excerpts, assets and browser checks | 732 | [MkDocs](https://www.mkdocs.org/dev-guide/plugins/), [Graphviz dot](https://graphviz.org/docs/layouts/dot/), [Playwright](https://playwright.dev/python/docs/api/class-page) | Keep | A site build cannot select the source lines or tensor paths for each figure and check each section after a scroll. |

## Project Formats

These formats describe data that a person writes, a user saves or another program or component reads. The count covers the declaration or its reader if the format has no separate declaration. Each row counts shared lines once. Rows can overlap. For example, the registry also contains the command schemas.

<!-- by hand: Each decision requires judgment about which facts a standard can express without a change of meaning. -->
| Job | Lines | Established Format or Tool | Decision | Reason |
|---|---:|---|---|---|
| 23. [Registry files](../reference/registry.md) for shared facts and contracts | 20,273 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object), [OpenAPI](https://spec.openapis.org/oas/v3.1.2.html), [DLPack](https://dmlc.github.io/dlpack/latest/c_api.html) | Keep | These standards omit the links from a fact to its owners and copies, such as command callers, device adapters and derived limits. |
| 24. Command schemas for arguments and results | 2,296 | [JSON Schema](https://json-schema.org/draft/2020-12/json-schema-core.html) | Format | JSON Schema 2020-12 uses `$defs` and `$ref` for shared fields. A reference cannot override a field or derive a patch. The generator supplies explicit variants. |
| 25. Event envelopes and payloads | 108 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/combining) | Format | Variants cover the fields, choices, limits and descriptions. The registry supplies the event kinds, causes and end reasons. |
| 26. Caliper API operations | 86 | [OpenAPI](https://spec.openapis.org/oas/v3.1.2.html) | Format | OpenAPI 3.1 covers paths, methods, requests, examples and responses. The registry keeps the rules for callers and jobs. |
| 27. Blueprint v4 documents and patches | 1,510 | [Python jsonschema](https://python-jsonschema.readthedocs.io/en/stable/validate/), [TOML](https://toml.io/en/v1.1.0), [JSON Merge Patch](https://www.rfc-editor.org/rfc/rfc7396) | Keep | Field checks alone miss cycles and invalid panel layouts. Caliper rejects dates and nonfinite values in TOML and preserves IDs across patches. |
| 28. Instrument manifest and data stamp | 73 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object), [TOML](https://toml.io/en/v1.1.0) | Keep | A character count misses the byte limit on a blueprint file name. A value alone cannot prevent a decrease in the schema level. |
| 29. Piece manifest | 579 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object) | Keep | A field schema cannot match imports to files or verify resource layouts and pass order against shader code. |
| 30. Demo manifest, catalog, receipt and workspace file list | 132 | [Python project metadata](https://peps.python.org/pep-0621/), [Python RECORD](https://packaging.python.org/en/latest/specifications/recording-installed-packages/) | Keep | Package records omit launch choices, optional downloads and the distinction between a local deletion and a demo update. |
| 31. Loader recipe, Python manifest and source storage record | 131 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object) | Format | Variants cover input patterns, reader options, transforms, files, sizes, offsets, warnings and tensor shapes. The loader checks the files and columns. |
| 32. Typed CSV | 8 | [CSVW](https://www.w3.org/TR/tabular-metadata/) | Format | Column metadata preserves each name and type. The loader maps each type to `BIGINT`, `DOUBLE`, `BOOLEAN` or `VARCHAR`. |
| 33. Source catalog and stores for workspaces, metrics and artifacts | 629 | [SQLite](https://www.sqlite.org/lang_createtable.html), [Arrow IPC](https://arrow.apache.org/docs/format/Columnar.html), [Python RECORD](https://packaging.python.org/en/latest/specifications/recording-installed-packages/) | Keep | Tables, batches and file lists alone omit the links from recipes to sources and from run steps to measurements and artifacts. |
| 34. Workspace, run and inference checkpoints | 155 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object), [PyTorch save](https://docs.pytorch.org/docs/2.16/generated/torch.save.html) | Keep | Object storage alone cannot verify text blobs, connect a run to its parent or enforce limits on inference metadata. |
| 35. Command journal and undo records | 332 | [JSON Text Sequences](https://www.rfc-editor.org/rfc/rfc7464.html), [JSON Merge Patch](https://www.rfc-editor.org/rfc/rfc7396) | Keep | A sequence of changes cannot identify which commands form one undo step or which values a redo must restore. |
| 36. Feature index and document cursor | 31 | [NumPy NPY](https://numpy.org/doc/stable/reference/generated/numpy.lib.format.html), [Arrow IPC](https://arrow.apache.org/docs/format/Columnar.html) | Keep | An array offset cannot identify the source partition, document and token order for a feature or a restart. |
| 37. Desktop and chat settings, recent workspaces, command modes and provider capabilities | 214 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object), [Model Context Protocol](https://modelcontextprotocol.io/specification/2025-11-25/server/tools) | Keep | Defaults alone cannot identify the workspace to reopen or match saved choices and capabilities to the current client, model and runtime. |
| 38. Provider presets | 27 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object) | Format | Properties cover provider IDs, interfaces, model lists, defaults and context sizes. The generator associates each model with its provider. |
| 39. Command descriptors and inline chat context | 296 | [Model Context Protocol](https://modelcontextprotocol.io/specification/2025-11-25/server/tools) | Keep | Tool parameters omit command effects, caller rules and the target, selection and images that must pass from one request to the next. |
| 40. Page snapshot | 285 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object) | Keep | A field schema cannot verify that each panel and resource version belongs to the same frame. |
| 41. Local live protocol and socket records | 1,081 | [FlatBuffers](https://flatbuffers.dev/internals/), [Protocol Buffers](https://protobuf.dev/programming-guides/encoding/) | Keep | Two processes share tensor bytes without a copy. Either encoding changes the fixed C layout and requires a new protocol version. |
| 42. Session, stream and Caliper API discovery | 209 | [Python urllib.parse](https://docs.python.org/3/library/urllib.parse.html), [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object) | Keep | An address alone cannot distinguish the process that published a record from a later process with the same ID. |
| 43. Caliper Net frames and `.calrec` recordings | 710 | [Protocol Buffers](https://protobuf.dev/programming-guides/encoding/), [Arrow IPC](https://arrow.apache.org/docs/format/Columnar.html) | Keep | A new encoding changes the fixed header before the tensor bytes. Each client needs a new protocol version and a reader for earlier recordings. |
| 44. Caliper Net JSON fields | 956 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/combining) | Format | Variants cover keys, types, bounds and section references. The codec checks the binary sections and the capabilities that the client and server negotiate. |
| 45. Instrument process and service messages | 82 | [Protocol Buffers](https://protobuf.dev/programming-guides/encoding/) | Keep | Tags change the fixed layout of operation codes and payloads. The instrument process must also transfer the display surface. |
| 46. Instrument ABI and the embed and producer interfaces | 1,097 | [DLPack](https://dmlc.github.io/dlpack/latest/c_api.html) | Keep | Tensor exchange omits the instrument descriptor, service revisions, host callbacks and rules for buffer ownership. |
| 47. Service tables, feed samples and tensor bridge | 853 | [libclang](https://clang.llvm.org/doxygen/group__CINDEX.html), [DLPack](https://dmlc.github.io/dlpack/latest/c_api.html) | Keep | Signatures and tensor layouts omit slot compatibility across revisions, sample order and the lifetime of a shared texture. |
| 48. Interpretation and intervention requests | 49 | [Model Context Protocol](https://modelcontextprotocol.io/specification/2025-11-25/server/tools), [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object) | Keep | Field types cannot match positions and vector lengths to the active tensor or connect binary inputs to reply views. |
| 49. Piece interfaces for shaders and controls | 1,338 | [WGSL](https://www.w3.org/TR/WGSL/), [Luau](https://luau.org/types/) | Keep | Neither language defines how Caliper arranges resources and picks in memory or supplies data and audio to a piece. |
| 50. Shader manifest and reflection data | 746 | [WGSL](https://www.w3.org/TR/WGSL/), [Naga](https://docs.rs/naga/latest/naga/back/msl/index.html) | Keep | One shader module lacks the source order, stage pairs and table of bindings and offsets for each backend. |
| 51. Shared colors | 628 | [Design Tokens](https://www.designtokens.org/tr/2025.10/format/) | Keep | Standard color values omit the polynomial coefficients and sample rules for each colormap. |
| 52. Markers for tables, examples and site excerpts | 321 | [CommonMark](https://spec.commonmark.org/0.31.2/), [Python doctest](https://docs.python.org/3/library/doctest.html) | Keep | Comments alone cannot bind a table to its reader, preserve a manual reason, classify an example or select source lines. |
| 53. Example sources and Python test selections | 39 | [CTest](https://cmake.org/cmake/help/latest/manual/ctest.1.html), [pytest](https://docs.pytest.org/en/stable/example/markers.html) | Keep | A test name omits the example files that the test reads and the paths and options for each run. |
| 54. Include rules | 98 | [Chromium checkdeps](https://chromium.googlesource.com/chromium/src/+/main/docs/dependencies.md) | Keep | A `DEPS` file lists allowed includes. It cannot derive them from layer order, module pairs and public headers. |
| 55. Browser test report | 0 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/array) | Format | Schemas cover driver names, source files and result tuples. Each tuple identifies a file, rule and diagnostic. Python compares the counts. |
| 56. Cache archive list | 23 | [JSON Schema](https://json-schema.org/understanding-json-schema/reference/object) | Format | Properties cover the runner, attempt, owner, key, run and artifact IDs. The workflow uses the last attempt for each key. |
| 57. Sanitizer expectations and file move rules | 26 | [CSVW](https://www.w3.org/TR/tabular-metadata/) | Format | CSVW preserves the pipe or tab delimiter, columns and row order. The tools match diagnostics and select the first move that applies. |
| 58. Saved lists of sanitizer reports | 145 | [ThreadSanitizer](https://clang.llvm.org/docs/ThreadSanitizer.html) | Keep | A suppression pattern cannot identify the platform, call stack and example that justify an exception. |
| 59. Counts for test rules and retired terms | 9 | [Git diff](https://git-scm.com/docs/git-diff), [Vale](https://docs.vale.sh/checks/existence) | Keep | A diff cannot distinguish a new use from a move across files. Both checks compare totals for each rule or term. |
| 60. Interface script | 25 | [WebDriver](https://www.w3.org/TR/webdriver2/) | Keep | Browser actions cannot address native controls by name or wait for a model or page state. |
| 61. Provider conformance tasks | 104 | [Model Context Protocol](https://modelcontextprotocol.io/specification/2025-11-25/server/tools) | Keep | A request schema lacks the examples of answers that pass or fail each task. |
| 62. Load, snapshot and tensor transfer traces | 6,256 | [OpenTelemetry](https://opentelemetry.io/docs/specs/otel/trace/api/) | Keep | Time spans alone cannot relate local clocks, slot updates and byte counts to the frame that the viewer displays. |
| 63. Benchmark frames | 4 | [WebSocket](https://www.rfc-editor.org/rfc/rfc6455.html) | Keep | WebSocket carries bytes but does not define the comparison header, section lengths or alignment that the benchmark viewer reads. |
| 64. Demo scenes, latent paths, attribution and training data | 3,483 | [NumPy NPY](https://numpy.org/doc/stable/reference/generated/numpy.lib.format.html) | Keep | Arrays alone do not relate model steps to layer geometry, words, sample groups and images in the site views. |
| 65. Refusals and Python loader errors | 18 | [HTTP Problem Details](https://www.rfc-editor.org/rfc/rfc9457.html) | Keep | An HTTP status alone omits job and session IDs and cannot distinguish a script error from a process failure. |

## Tool Subfolders

Each row counts the line feeds in the files that Git tracks directly in that folder at `8776ce83a8`. The counts include lock files and fault reproductions. Do not add these counts to the totals above.

<!-- by hand: Each reason states which part of the job the standard tool does not cover. -->
| Job | Lines | Established Format or Tool | Decision | Reason |
|---|---:|---|---|---|
| 66. `tools/bench/bench_platform` Process priority | 19 | Python os | Keep | A generic priority call cannot select the available scheduler on each host. |
| 67. `tools/boundaries/includes` Include rules | 201 | Chromium checkdeps | Keep | The include check needs the public headers and the module order from the same build. |
| 68. `tools/boundaries/platform` Platform conditions | 108 | Clang | Keep | One compilation omits inactive conditions and Python imports. |
| 69. `tools/boundaries/python` Package boundaries | 66 | Import Linter | Keep | The import graph needs the package boundaries of Caliper Py. |
| 70. `tools/boundaries/web` JavaScript imports and reports | 3,655 | ESLint | Keep | The import rules need the boundary between Caliper JS and Caliper Web. |
| 71. `tools/docs/example_checks` Example checks | 509 | JSON Schema and doctest | Keep | The examples also include command recipes and partial declarations. |
| 72. `tools/docs/readers` Table sources | 2,864 | MkDocs | Keep | The readers use C and C++ declarations for signatures, field defaults, service tables, file-scope constants and binary layouts that the registry and schemas omit. C declarations distinguish the IDs of base kinds from those of extensions. The Module Map takes the purpose of each component from its source file. |
| 73. `tools/package/package_platform` Package host | 6 | Python platform | Keep | The platform name alone does not specify which host can build the disk image. |
| 74. `tools/sanitizer-suppressions/evidence` Fault reproductions | 367 | ThreadSanitizer | Keep | A report cannot reproduce the driver calls that cause it. |
| 75. `tools/shaders/naga-driver` Shader translator dependencies | 318 | Cargo | Keep | Cargo resolves the libraries but does not specify how to assign Metal resources. |
| 76. `tools/shaders/naga-driver/src` Shader translation | 478 | Naga | Keep | The command line does not supply the Metal resource map. |
| 77. `tools/shaders/shader_platform` Shader build | 54 | CMake | Keep | The shader tools and the target formats depend on the build platform. |
| 78. `tools/boundaries/links` Native target links | 179 | CMake file API and Graphviz | Keep | CMake reports target dependencies. The check applies the layer order to each path through the graph. |

## Pinned Versions

Read the version in the source file. Dependabot reads `.github/dependabot.yml` for action references, the root Python project and submodules. Change the tools and images that a job selects by hand. The runner image supplies the default compiler.

Add a row when a new pin file has no match below. The Docs check compares the file names and update rules with the tables. A package change in a listed file needs no new row.

<!-- BEGIN checked pins files -->
| Source File | Kind | Updater | Update Steps |
|---|---|---|---|
| `.github/actions/compiler-cache/action.yml` | Action | Dependabot | Change the sccache binary and its cache keys together. |
| `.github/actions/emscripten/action.yml` | Action | Dependabot | Check the Java requirement of the Closure Compiler before you change Java. |
| `.github/actions/main-cache/action.yml` | Action | Dependabot | Review cache restore and save together. |
| `.github/actions/package-macos/action.yml` | Action | Dependabot | Match Python and Node to the package build. |
| `.github/actions/pip-cache/action.yml` | Action | Dependabot | Match Python to the project minimum. |
| `.github/actions/save-cache/action.yml` | Action | Dependabot | Check the cache and artifact formats. |
| `.github/actions/source-cache/action.yml` | Action | Dependabot | Check the source archive cache. |
| `.github/actions/submodule-cache/action.yml` | Action | Dependabot | Check the submodule cache. |
| `.github/actions/test-python/action.yml` | Action | Dependabot | Match Python to the project minimum. |
| `.github/actions/upload-report/action.yml` | Action | Dependabot | Check the report upload. |
| `.github/workflows/*.yml` | Workflow | Dependabot | Edit the runner, container, compiler and tool selectors in the job. Check all matrix entries. |
| `package-lock.json` | Lock file | npm | Run `npm install` at the root for `package.json`, `sdk/js/package.json` and `web/package.json`. |
| `package.json` | npm | npm | Use `npm install --save-dev` for the workspace tools. |
| `pyproject.toml` | Python | Dependabot | Edit Python requirements and direct Git references by hand. Check the exclusions below. |
| `registry/demos.toml` | Example | Manual | Update the Python requirement and the example commit. Run the registry generator. |
| `registry/examples.toml` | Example | Manual | Match the demo commit and checkout command. Run the registry generator. |
| `registry/versions.toml` | Archive versions | Manual | Match Arrow, LibTorch and Luau to the archives below. Run the registry generator. |
| `sdk/js/package.json` | npm | npm | Use `npm install --workspace sdk/js` and commit the root lock file. |
| `src/agent/sidecar/pyproject.toml` | Python | Manual | Change the private runtime requirements. The root update rule excludes this separate project. |
| `src/agent/sidecar/requirements.lock` | Lock file | uv | From `uv.lock`, run `uv export --frozen --no-dev --no-emit-project --output-file requirements.lock` in the sidecar folder. |
| `src/agent/sidecar/uv.lock` | Lock file | uv | Run `uv lock --upgrade` beside the sidecar `pyproject.toml`. Then export the requirements. |
| `src/compute/wgsl/Cargo.lock` | Lock file | Cargo | Run `cargo update` beside the WGSL `Cargo.toml`. |
| `src/compute/wgsl/Cargo.toml` | Rust | Cargo | Match Naga to the shader driver and the prebuilt library. |
| `tests/support/headless/requirements.txt` | Python | Manual | Update and install the headless test requirements outside the root project. |
| `tools/boundaries/python/requirements.txt` | Python | Manual | Update the separate environment for import checks. |
| `tools/boundaries/web/package-lock.json` | Lock file | npm | Run `npm install` beside `package.json` in the same folder. |
| `tools/boundaries/web/package.json` | npm | npm | Use `npm install --save-dev` in this folder. |
| `tools/docs/package-lock.json` | Lock file | npm | Run `npm install` in `tools/docs` after a change to the diagram dependencies. |
| `tools/docs/package.json` | npm | npm | Update Mermaid and jsdom here. Then run the example check. |
| `tools/shaders/naga-driver/Cargo.lock` | Lock file | Cargo | Run `cargo update` beside `Cargo.toml` in the same folder. |
| `tools/shaders/naga-driver/Cargo.toml` | Rust | Cargo | Match Naga to the WGSL library. Regenerate the shaders. |
| `web/package.json` | npm | npm | Use `npm install --workspace web` and commit the root lock file. |
| `web/wasm/emscripten-version.txt` | Toolchain | Manual | Select an SDK release and rebuild the WebAssembly module and its JavaScript files. |
| `web/wasm/test/package-lock.json` | Lock file | npm | Run `npm install` beside the WebAssembly test `package.json`. |
| `web/wasm/test/package.json` | npm | npm | Match Playwright to the browser installation. |
<!-- END checked pins files -->

### Dependabot Exclusions

The root Python rule leaves these updates for a coordinated change. The submodule table gives the exclusions for the UI stack.

<!-- BEGIN checked pins exceptions -->
| Ecosystem | Dependency | Exclusion | Reason |
|---|---|---|---|
| `uv` | `torch` | All versions | A new minimum needs compatible wheels in the test workflows and Linux installers. |
| `uv` | `transformer-lens` | Selected versions | The circuit-tracer pin limits TransformerLens. Check its Transformers requirement before you raise the limit. |
<!-- END checked pins exceptions -->

### Submodules

The paths come from `.gitmodules`. Git stores each commit in the parent tree. Review the new commit and stage the submodule path.

<!-- BEGIN checked pins submodules -->
| Submodule | Updater | Review |
|---|---|---|
| `third_party/ImGuiColorTextEdit` | Dependabot | Check the editor with the current ImGui headers. |
| `third_party/ImGuiFileDialog` | Dependabot | Check the file dialog with the UI stack. |
| `third_party/ImTerm` | Dependabot | Check the terminal with the current ImGui headers. |
| `third_party/duckdb` | Dependabot | Check the branch in `.gitmodules` and its JSON extension. |
| `third_party/glfw` | Dependabot | Check window creation on each desktop platform. |
| `third_party/glm` | Dependabot | Check the matrix and vector types. |
| `third_party/imgui` | Manual | ImGui defines the instrument ABI. Review the epoch before you change the commit. |
| `third_party/implot` | Manual | ImPlot shares the instrument ABI. Check the epoch and the ImGui commit. |
| `third_party/implot3d` | Manual | ImPlot3D shares the instrument ABI. Check the epoch and the ImGui commit. |
<!-- END checked pins submodules -->

### Manual Updates

The files below contain pins in commands or platform conditions. Review these rows when you change the commands. Update each archive and its hash together. Dependabot cannot write these hashes. The bootstrap installer must also work without a checkout of the repository.

<!-- by hand: These pins occur in scripts, CMake commands or conditional branches without a separate declaration. -->
| Source File | Pin | Updater |
|---|---|---|
| `cmake/Dependencies.cmake` | curl | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | doctest | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | glslang | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | LibTorch for Linux CPU | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | LibTorch for macOS ARM64 | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | LibTorch for Windows Release CPU | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | LibTorch for Windows Debug | Manual |
| `cmake/Dependencies.cmake` | LibTorch for CUDA on Linux and Windows | Manual |
| `cmake/Dependencies.cmake` | Luau | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | nlohmann_json | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | Sternbild tokens | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | tomlplusplus | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | volk | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | Vulkan headers | Manual with SHA-256 |
| `cmake/Dependencies.cmake` | zlib | Manual with SHA-256 |
| `src/runtime/instrument_process/arrow.cmake` | Apache Arrow | Manual with SHA-512 |
| `tools/boundaries/includes/install.sh` | Chromium checkdeps | Manual with the content hash |
| `tools/boundaries/check_windows_includes.py` | MSVC compatibility level | Manual |
| `tools/package/install.sh` | uv bootstrap archive | Manual with SHA-256 |
| `tools/package/install.sh` | CUDA torch wheel | Manual with torchvision |
| `tools/package/install.sh` | CUDA torchvision wheel | Manual with torch |
| `tools/package/install.sh` | Private Python interpreter | Manual |
| `tools/package/linux-wheel.sh` | manylinux image | Manual |
| `tools/package/linux-wheel.sh` | Python image | Manual with the root Python requirement |
| `tools/package/package_linux.py` | CPython wheel ABI | Manual |
| `tools/package/package_macos.py` | Private Python interpreter | Manual |
| `tools/package/package_macos.py` | Minimum macOS release | Manual |
| `src/compute/wgsl/prebuilt.cmake` | WGSL prebuilt library | Manual with the SHA-256 of each published archive |
| `src/compute/wgsl/prebuilt.cmake` | Naga | Manual with both Cargo manifests |
| `third_party/imnodes/README.md` | imnodes | Manual |
| `third_party/miniaudio/README.md` | miniaudio | Manual with the Git blob hash |
| `third_party/stb/README.md` | stb headers | Manual |
| `site/vendor/` | GSAP folder and source | Manual |
| `site/vendor/` | Three.js folder and source | Manual |
