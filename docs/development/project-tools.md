# Project Tools

[Standard Formats and Tools](../roadmap/plan.md#standard-formats-and-tools) defines three decisions. **Replace** assigns a job to an established tool after a trial proves that it catches each known fault and preserves the output. **Format** adopts a standard declaration and keeps the project generator. **Keep** identifies what the project would lose with the nearest alternative.

## Tool Folders

Both tables use line counts from 29 December 2026 at commit `4b6a1d9a875d`. Each count uses `wc -l`, which counts line feeds in code, comments and blank lines. The counts exclude the test tree, files with `test` in the name and the sanitizer reproductions. A file without a line feed contributes zero.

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
| 14. `registry` Schema expansion and checks | 140 | [JSON Schema](https://json-schema.org/draft/2020-12/json-schema-core.html) | Format | Explicit variants can describe every field. The generator still applies overrides and derives patches that omit the ID and accept null values. |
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

## Pinned Versions

The source file gives the version. The updater column identifies the tool that changes it. A step number starts at one and includes local actions. A lock file can contain more than one release of a package. A number in parentheses distinguishes these entries.

Dependabot reads `.github/dependabot.yml` for actions, submodules and the root Python project. The ignore rules protect the instrument ABI and the Python dependencies that need a coordinated change. The hosted image selects the default compiler. The Linux sanitizer jobs also select Clang. Neither selection fixes an exact compiler release.

After a dependency change, use `python tools/docs/bound_tables.py --write` to update the table. The Docs check compares the rows with the source files. It includes new files that Git does not ignore. It does not read commands from a workflow or script.

<!-- BEGIN generated pins versions -->
| Source File | Pin | Updater |
|---|---|---|
| `.github/actions/compiler-cache/action.yml` | `runs step 1 mozilla-actions/sccache-action` | Dependabot |
| `.github/actions/compiler-cache/action.yml` | `runs step 1 version` | Manual |
| `.github/actions/compiler-cache/action.yml` | `runs step 3 actions/cache/restore` | Dependabot |
| `.github/actions/emscripten/action.yml` | `runs step 1 actions/setup-java` | Dependabot |
| `.github/actions/emscripten/action.yml` | `runs step 1 java-version` | Manual |
| `.github/actions/main-cache/action.yml` | `runs step 1 actions/cache` | Dependabot |
| `.github/actions/main-cache/action.yml` | `runs step 2 actions/cache/restore` | Dependabot |
| `.github/actions/package-macos/action.yml` | `runs step 5 actions/setup-python` | Dependabot |
| `.github/actions/package-macos/action.yml` | `runs step 5 python-version` | Manual |
| `.github/actions/package-macos/action.yml` | `runs step 6 actions/setup-node` | Dependabot |
| `.github/actions/package-macos/action.yml` | `runs step 6 node-version` | Manual |
| `.github/actions/pip-cache/action.yml` | `runs step 1 actions/setup-python` | Dependabot |
| `.github/actions/pip-cache/action.yml` | `runs step 1 python-version` | Manual |
| `.github/actions/pip-cache/action.yml` | `runs step 3 actions/cache/restore` | Dependabot |
| `.github/actions/save-cache/action.yml` | `runs step 1 actions/cache/save` | Dependabot |
| `.github/actions/save-cache/action.yml` | `runs step 3 actions/upload-artifact` | Dependabot |
| `.github/actions/source-cache/action.yml` | `runs step 2 actions/cache/restore` | Dependabot |
| `.github/actions/submodule-cache/action.yml` | `runs step 3 actions/cache/restore` | Dependabot |
| `.github/actions/test-python/action.yml` | `runs step 1 actions/setup-python` | Dependabot |
| `.github/actions/test-python/action.yml` | `runs step 1 python-version` | Manual |
| `.github/actions/test-python/action.yml` | `runs step 2 actions/cache/restore` | Dependabot |
| `.github/actions/upload-report/action.yml` | `runs step 1 actions/upload-artifact` | Dependabot |
| `.github/workflows/boundaries.yml` | `boundaries runs-on` | Manual |
| `.github/workflows/boundaries.yml` | `boundaries step 1 actions/checkout` | Dependabot |
| `.github/workflows/boundaries.yml` | `boundaries step 2 actions/setup-python` | Dependabot |
| `.github/workflows/boundaries.yml` | `boundaries step 2 python-version` | Manual |
| `.github/workflows/boundaries.yml` | `boundaries step 8 actions/setup-node` | Dependabot |
| `.github/workflows/boundaries.yml` | `boundaries step 8 node-version` | Manual |
| `.github/workflows/build.yml` | `linux runs-on` | Manual |
| `.github/workflows/build.yml` | `linux step 13 actions/setup-node` | Dependabot |
| `.github/workflows/build.yml` | `linux step 13 node-version` | Manual |
| `.github/workflows/build.yml` | `linux step 2 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `macos runs-on` | Manual |
| `.github/workflows/build.yml` | `macos-debug runs-on` | Manual |
| `.github/workflows/build.yml` | `macos-debug step 2 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `macos-debug step 3 actions/setup-python` | Dependabot |
| `.github/workflows/build.yml` | `macos-debug step 3 python-version` | Manual |
| `.github/workflows/build.yml` | `macos-image runs-on` | Manual |
| `.github/workflows/build.yml` | `macos-image step 1 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `macos-long runs-on` | Manual |
| `.github/workflows/build.yml` | `macos-long step 14 actions/setup-node` | Dependabot |
| `.github/workflows/build.yml` | `macos-long step 14 node-version` | Manual |
| `.github/workflows/build.yml` | `macos-long step 2 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `macos-package runs-on` | Manual |
| `.github/workflows/build.yml` | `macos-package step 2 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `macos-release runs-on` | Manual |
| `.github/workflows/build.yml` | `macos-release step 2 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `macos-release step 25 actions/setup-node` | Dependabot |
| `.github/workflows/build.yml` | `macos-release step 25 node-version` | Manual |
| `.github/workflows/build.yml` | `reach runs-on` | Manual |
| `.github/workflows/build.yml` | `reach step 1 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `reach step 3 actions/download-artifact` | Dependabot |
| `.github/workflows/build.yml` | `sender runs-on` | Manual |
| `.github/workflows/build.yml` | `sender step 1 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `windows runs-on` | Manual |
| `.github/workflows/build.yml` | `windows step 2 actions/checkout` | Dependabot |
| `.github/workflows/build.yml` | `windows step 3 ilammy/msvc-dev-cmd` | Dependabot |
| `.github/workflows/build.yml` | `workflow ACCEPTANCE_TORCH_VERSION` | Manual |
| `.github/workflows/build.yml` | `workflow LIBTORCH_VERSION` | Manual |
| `.github/workflows/docs.yml` | `check runs-on` | Manual |
| `.github/workflows/docs.yml` | `check step 1 actions/checkout` | Dependabot |
| `.github/workflows/docs.yml` | `docs runs-on` | Manual |
| `.github/workflows/identity.yml` | `identity runs-on` | Manual |
| `.github/workflows/identity.yml` | `identity step 1 actions/checkout` | Dependabot |
| `.github/workflows/identity.yml` | `identity step 3 actions/setup-python` | Dependabot |
| `.github/workflows/identity.yml` | `identity step 3 python-version` | Manual |
| `.github/workflows/interp.yml` | `fixture matrix os 1` | Manual |
| `.github/workflows/interp.yml` | `fixture matrix os 2` | Manual |
| `.github/workflows/interp.yml` | `fixture step 2 actions/checkout` | Dependabot |
| `.github/workflows/layout.yml` | `layout runs-on` | Manual |
| `.github/workflows/layout.yml` | `layout step 1 actions/checkout` | Dependabot |
| `.github/workflows/linux-wheel.yml` | `linux-wheel runs-on` | Manual |
| `.github/workflows/linux-wheel.yml` | `linux-wheel step 1 actions/checkout` | Dependabot |
| `.github/workflows/linux-wheel.yml` | `linux-wheel step 5 actions/upload-artifact` | Dependabot |
| `.github/workflows/pages.yml` | `deploy runs-on` | Manual |
| `.github/workflows/pages.yml` | `deploy step 1 actions/checkout` | Dependabot |
| `.github/workflows/pages.yml` | `deploy step 7 actions/configure-pages` | Dependabot |
| `.github/workflows/pages.yml` | `deploy step 8 actions/upload-pages-artifact` | Dependabot |
| `.github/workflows/pages.yml` | `deploy step 9 actions/deploy-pages` | Dependabot |
| `.github/workflows/queue.yml` | `save step 1 actions/checkout` | Dependabot |
| `.github/workflows/queue.yml` | `save step 2 actions/download-artifact` | Dependabot |
| `.github/workflows/queue.yml` | `save step 3 actions/setup-python` | Dependabot |
| `.github/workflows/queue.yml` | `save step 3 python-version` | Manual |
| `.github/workflows/queue.yml` | `save step 5 actions/cache/save` | Dependabot |
| `.github/workflows/queue.yml` | `scope runs-on` | Manual |
| `.github/workflows/queue.yml` | `scope step 1 actions/checkout` | Dependabot |
| `.github/workflows/release.yml` | `macos-arm64 runs-on` | Manual |
| `.github/workflows/release.yml` | `macos-arm64 step 1 actions/checkout` | Dependabot |
| `.github/workflows/release.yml` | `macos-arm64 step 6 actions/upload-artifact` | Dependabot |
| `.github/workflows/release.yml` | `upload runs-on` | Manual |
| `.github/workflows/release.yml` | `upload step 1 actions/download-artifact` | Dependabot |
| `.github/workflows/release.yml` | `workflow LIBTORCH_VERSION` | Manual |
| `.github/workflows/sanitizers.yml` | `asan runs-on` | Manual |
| `.github/workflows/sanitizers.yml` | `asan-all runs-on` | Manual |
| `.github/workflows/sanitizers.yml` | `asan-all step 2 actions/checkout` | Dependabot |
| `.github/workflows/sanitizers.yml` | `linux-asan runs-on` | Manual |
| `.github/workflows/sanitizers.yml` | `linux-asan step 11 CC` | Manual |
| `.github/workflows/sanitizers.yml` | `linux-asan step 11 CXX` | Manual |
| `.github/workflows/sanitizers.yml` | `linux-asan step 2 actions/checkout` | Dependabot |
| `.github/workflows/sanitizers.yml` | `linux-asan step 6 actions/setup-python` | Dependabot |
| `.github/workflows/sanitizers.yml` | `linux-asan step 6 python-version` | Manual |
| `.github/workflows/sanitizers.yml` | `linux-tsan runs-on` | Manual |
| `.github/workflows/sanitizers.yml` | `linux-tsan step 11 CC` | Manual |
| `.github/workflows/sanitizers.yml` | `linux-tsan step 11 CXX` | Manual |
| `.github/workflows/sanitizers.yml` | `linux-tsan step 2 actions/checkout` | Dependabot |
| `.github/workflows/sanitizers.yml` | `linux-tsan step 6 actions/setup-python` | Dependabot |
| `.github/workflows/sanitizers.yml` | `linux-tsan step 6 python-version` | Manual |
| `.github/workflows/sanitizers.yml` | `tsan runs-on` | Manual |
| `.github/workflows/sanitizers.yml` | `tsan-all runs-on` | Manual |
| `.github/workflows/sanitizers.yml` | `tsan-all step 2 actions/checkout` | Dependabot |
| `.github/workflows/sanitizers.yml` | `workflow ACCEPTANCE_TORCH_VERSION` | Manual |
| `.github/workflows/sanitizers.yml` | `workflow LIBTORCH_VERSION` | Manual |
| `.github/workflows/shaders.yml` | `regenerate runs-on` | Manual |
| `.github/workflows/shaders.yml` | `regenerate step 1 actions/checkout` | Dependabot |
| `.github/workflows/site.yml` | `check runs-on` | Manual |
| `.github/workflows/site.yml` | `check step 1 actions/checkout` | Dependabot |
| `.github/workflows/unused.yml` | `membership runs-on` | Manual |
| `.github/workflows/unused.yml` | `membership step 1 actions/checkout` | Dependabot |
| `.github/workflows/unused.yml` | `membership step 2 actions/setup-python` | Dependabot |
| `.github/workflows/unused.yml` | `membership step 2 python-version` | Manual |
| `.github/workflows/unused.yml` | `membership step 3 actions/download-artifact` | Dependabot |
| `.github/workflows/unused.yml` | `scope runs-on` | Manual |
| `.github/workflows/unused.yml` | `scope step 1 actions/checkout` | Dependabot |
| `.github/workflows/unused.yml` | `sources matrix os 1` | Manual |
| `.github/workflows/unused.yml` | `sources matrix os 2` | Manual |
| `.github/workflows/unused.yml` | `sources matrix os 3` | Manual |
| `.github/workflows/unused.yml` | `sources step 1 actions/checkout` | Dependabot |
| `.github/workflows/unused.yml` | `sources step 12 actions/upload-artifact` | Dependabot |
| `.github/workflows/unused.yml` | `sources step 2 actions/setup-python` | Dependabot |
| `.github/workflows/unused.yml` | `sources step 2 python-version` | Manual |
| `.github/workflows/unused.yml` | `sources step 4 ilammy/msvc-dev-cmd` | Dependabot |
| `.github/workflows/unused.yml` | `unused runs-on` | Manual |
| `.github/workflows/unused.yml` | `unused step 1 actions/checkout` | Dependabot |
| `.github/workflows/unused.yml` | `unused step 2 actions/setup-python` | Dependabot |
| `.github/workflows/unused.yml` | `unused step 2 python-version` | Manual |
| `.github/workflows/unused.yml` | `unused step 4 actions/setup-node` | Dependabot |
| `.github/workflows/unused.yml` | `unused step 4 node-version` | Manual |
| `.github/workflows/web.yml` | `views runs-on` | Manual |
| `.github/workflows/web.yml` | `views step 10 actions/setup-node` | Dependabot |
| `.github/workflows/web.yml` | `views step 10 node-version` | Manual |
| `.github/workflows/web.yml` | `views step 15 actions/upload-artifact` | Dependabot |
| `.github/workflows/web.yml` | `views step 2 actions/checkout` | Dependabot |
| `.github/workflows/web.yml` | `views step 25 actions/upload-artifact` | Dependabot |
| `.github/workflows/web.yml` | `views step 9 actions/setup-python` | Dependabot |
| `.github/workflows/web.yml` | `views step 9 python-version` | Manual |
| `.github/workflows/web.yml` | `wheel runs-on` | Manual |
| `.github/workflows/web.yml` | `wheel step 1 actions/checkout` | Dependabot |
| `.github/workflows/web.yml` | `wheel step 10 actions/upload-artifact` | Dependabot |
| `.github/workflows/web.yml` | `wheel step 5 actions/setup-python` | Dependabot |
| `.github/workflows/web.yml` | `wheel step 5 python-version` | Manual |
| `.github/workflows/web.yml` | `wheel step 6 actions/download-artifact` | Dependabot |
| `.github/workflows/wgsl.yml` | `build matrix include 1 os` | Manual |
| `.github/workflows/wgsl.yml` | `build matrix include 2 os` | Manual |
| `.github/workflows/wgsl.yml` | `build step 1 actions/checkout` | Dependabot |
| `.github/workflows/wgsl.yml` | `build step 13 actions/upload-artifact` | Dependabot |
| `.github/workflows/wgsl.yml` | `build step 3 actions/setup-python` | Dependabot |
| `.github/workflows/wgsl.yml` | `build step 3 python-version` | Manual |
| `.github/workflows/wgsl.yml` | `build step 7 ilammy/msvc-dev-cmd` | Dependabot |
| `.github/workflows/wgsl.yml` | `publish runs-on` | Manual |
| `.github/workflows/wgsl.yml` | `publish step 1 actions/checkout` | Dependabot |
| `.github/workflows/wgsl.yml` | `publish step 2 actions/download-artifact` | Dependabot |
| `.gitmodules` | `third_party/ImGuiColorTextEdit` | Dependabot |
| `.gitmodules` | `third_party/ImGuiFileDialog` | Dependabot |
| `.gitmodules` | `third_party/ImTerm` | Dependabot |
| `.gitmodules` | `third_party/duckdb` | Dependabot |
| `.gitmodules` | `third_party/glfw` | Dependabot |
| `.gitmodules` | `third_party/glm` | Dependabot |
| `.gitmodules` | `third_party/imgui` | Manual |
| `.gitmodules` | `third_party/implot` | Manual |
| `.gitmodules` | `third_party/implot3d` | Manual |
| `package-lock.json` | `@emnapi/core` | npm update |
| `package-lock.json` | `@emnapi/runtime` | npm update |
| `package-lock.json` | `@emnapi/wasi-threads` | npm update |
| `package-lock.json` | `@esbuild/aix-ppc64` | npm update |
| `package-lock.json` | `@esbuild/android-arm` | npm update |
| `package-lock.json` | `@esbuild/android-arm64` | npm update |
| `package-lock.json` | `@esbuild/android-x64` | npm update |
| `package-lock.json` | `@esbuild/darwin-arm64` | npm update |
| `package-lock.json` | `@esbuild/darwin-x64` | npm update |
| `package-lock.json` | `@esbuild/freebsd-arm64` | npm update |
| `package-lock.json` | `@esbuild/freebsd-x64` | npm update |
| `package-lock.json` | `@esbuild/linux-arm` | npm update |
| `package-lock.json` | `@esbuild/linux-arm64` | npm update |
| `package-lock.json` | `@esbuild/linux-ia32` | npm update |
| `package-lock.json` | `@esbuild/linux-loong64` | npm update |
| `package-lock.json` | `@esbuild/linux-mips64el` | npm update |
| `package-lock.json` | `@esbuild/linux-ppc64` | npm update |
| `package-lock.json` | `@esbuild/linux-riscv64` | npm update |
| `package-lock.json` | `@esbuild/linux-s390x` | npm update |
| `package-lock.json` | `@esbuild/linux-x64` | npm update |
| `package-lock.json` | `@esbuild/netbsd-arm64` | npm update |
| `package-lock.json` | `@esbuild/netbsd-x64` | npm update |
| `package-lock.json` | `@esbuild/openbsd-arm64` | npm update |
| `package-lock.json` | `@esbuild/openbsd-x64` | npm update |
| `package-lock.json` | `@esbuild/openharmony-arm64` | npm update |
| `package-lock.json` | `@esbuild/sunos-x64` | npm update |
| `package-lock.json` | `@esbuild/win32-arm64` | npm update |
| `package-lock.json` | `@esbuild/win32-ia32` | npm update |
| `package-lock.json` | `@esbuild/win32-x64` | npm update |
| `package-lock.json` | `@napi-rs/wasm-runtime` | npm update |
| `package-lock.json` | `@nodelib/fs.scandir` | npm update |
| `package-lock.json` | `@nodelib/fs.stat` | npm update |
| `package-lock.json` | `@nodelib/fs.walk` | npm update |
| `package-lock.json` | `@oxc-parser/binding-android-arm-eabi` | npm update |
| `package-lock.json` | `@oxc-parser/binding-android-arm64` | npm update |
| `package-lock.json` | `@oxc-parser/binding-darwin-arm64` | npm update |
| `package-lock.json` | `@oxc-parser/binding-darwin-x64` | npm update |
| `package-lock.json` | `@oxc-parser/binding-freebsd-x64` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-arm-gnueabihf` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-arm-musleabihf` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-arm64-gnu` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-arm64-musl` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-ppc64-gnu` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-riscv64-gnu` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-riscv64-musl` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-s390x-gnu` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-x64-gnu` | npm update |
| `package-lock.json` | `@oxc-parser/binding-linux-x64-musl` | npm update |
| `package-lock.json` | `@oxc-parser/binding-openharmony-arm64` | npm update |
| `package-lock.json` | `@oxc-parser/binding-wasm32-wasi` | npm update |
| `package-lock.json` | `@oxc-parser/binding-win32-arm64-msvc` | npm update |
| `package-lock.json` | `@oxc-parser/binding-win32-ia32-msvc` | npm update |
| `package-lock.json` | `@oxc-parser/binding-win32-x64-msvc` | npm update |
| `package-lock.json` | `@oxc-project/types` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-android-arm-eabi` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-android-arm64` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-darwin-arm64` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-darwin-x64` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-freebsd-x64` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-arm-gnueabihf` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-arm-musleabihf` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-arm64-gnu` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-arm64-musl` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-ppc64-gnu` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-riscv64-gnu` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-riscv64-musl` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-s390x-gnu` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-x64-gnu` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-linux-x64-musl` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-openharmony-arm64` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-wasm32-wasi` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-wasm32-wasi/node_modules/@napi-rs/wasm-runtime` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-win32-arm64-msvc` | npm update |
| `package-lock.json` | `@oxc-resolver/binding-win32-x64-msvc` | npm update |
| `package-lock.json` | `@playwright/test` | npm update |
| `package-lock.json` | `@tybys/wasm-util` | npm update |
| `package-lock.json` | `@types/node` | npm update |
| `package-lock.json` | `@typescript/typescript-aix-ppc64` | npm update |
| `package-lock.json` | `@typescript/typescript-darwin-arm64` | npm update |
| `package-lock.json` | `@typescript/typescript-darwin-x64` | npm update |
| `package-lock.json` | `@typescript/typescript-freebsd-arm64` | npm update |
| `package-lock.json` | `@typescript/typescript-freebsd-x64` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-arm` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-arm64` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-loong64` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-mips64el` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-ppc64` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-riscv64` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-s390x` | npm update |
| `package-lock.json` | `@typescript/typescript-linux-x64` | npm update |
| `package-lock.json` | `@typescript/typescript-netbsd-arm64` | npm update |
| `package-lock.json` | `@typescript/typescript-netbsd-x64` | npm update |
| `package-lock.json` | `@typescript/typescript-openbsd-arm64` | npm update |
| `package-lock.json` | `@typescript/typescript-openbsd-x64` | npm update |
| `package-lock.json` | `@typescript/typescript-sunos-x64` | npm update |
| `package-lock.json` | `@typescript/typescript-win32-arm64` | npm update |
| `package-lock.json` | `@typescript/typescript-win32-x64` | npm update |
| `package-lock.json` | `@webgpu/types` | npm update |
| `package-lock.json` | `braces` | npm update |
| `package-lock.json` | `esbuild` | npm update |
| `package-lock.json` | `fast-glob` | npm update |
| `package-lock.json` | `fastq` | npm update |
| `package-lock.json` | `fd-package-json` | npm update |
| `package-lock.json` | `fill-range` | npm update |
| `package-lock.json` | `formatly` | npm update |
| `package-lock.json` | `get-tsconfig` | npm update |
| `package-lock.json` | `glob-parent` | npm update |
| `package-lock.json` | `is-extglob` | npm update |
| `package-lock.json` | `is-glob` | npm update |
| `package-lock.json` | `is-number` | npm update |
| `package-lock.json` | `jiti` | npm update |
| `package-lock.json` | `knip` | npm update |
| `package-lock.json` | `merge2` | npm update |
| `package-lock.json` | `micromatch` | npm update |
| `package-lock.json` | `micromatch/node_modules/picomatch` | npm update |
| `package-lock.json` | `minimist` | npm update |
| `package-lock.json` | `oxc-parser` | npm update |
| `package-lock.json` | `oxc-resolver` | npm update |
| `package-lock.json` | `picocolors` | npm update |
| `package-lock.json` | `picomatch` | npm update |
| `package-lock.json` | `playwright` | npm update |
| `package-lock.json` | `playwright-core` | npm update |
| `package-lock.json` | `queue-microtask` | npm update |
| `package-lock.json` | `resolve-pkg-maps` | npm update |
| `package-lock.json` | `reusify` | npm update |
| `package-lock.json` | `run-parallel` | npm update |
| `package-lock.json` | `sdk/js` | Local project manifest |
| `package-lock.json` | `smol-toml` | npm update |
| `package-lock.json` | `strip-json-comments` | npm update |
| `package-lock.json` | `to-regex-range` | npm update |
| `package-lock.json` | `tslib` | npm update |
| `package-lock.json` | `typescript` | npm update |
| `package-lock.json` | `unbash` | npm update |
| `package-lock.json` | `undici-types` | npm update |
| `package-lock.json` | `walk-up-path` | npm update |
| `package-lock.json` | `yaml` | npm update |
| `package-lock.json` | `zod` | npm update |
| `package.json` | `devDependencies @playwright/test` | npm install |
| `package.json` | `devDependencies @webgpu/types` | npm install |
| `package.json` | `devDependencies knip` | npm install |
| `package.json` | `devDependencies playwright-core` | npm install |
| `pyproject.toml` | `build nanobind` | Dependabot |
| `pyproject.toml` | `build scikit-build-core` | Dependabot |
| `pyproject.toml` | `extra agent anthropic` | Dependabot |
| `pyproject.toml` | `extra agent openai` | Dependabot |
| `pyproject.toml` | `extra agent pydantic-ai-slim` | Dependabot |
| `pyproject.toml` | `extra docs griffelib` | Dependabot |
| `pyproject.toml` | `extra docs mkdocs` | Dependabot |
| `pyproject.toml` | `extra docs mkdocs-autorefs` | Dependabot |
| `pyproject.toml` | `extra docs mkdocs-awesome-nav` | Dependabot |
| `pyproject.toml` | `extra docs mkdocs-gen-files` | Dependabot |
| `pyproject.toml` | `extra docs mkdocs-material` | Dependabot |
| `pyproject.toml` | `extra docs mkdocstrings` | Dependabot |
| `pyproject.toml` | `extra docs mkdocstrings-python` | Dependabot |
| `pyproject.toml` | `extra docs mpmath` | Dependabot |
| `pyproject.toml` | `extra docs pymdown-extensions` | Dependabot |
| `pyproject.toml` | `extra docs ruff` | Dependabot |
| `pyproject.toml` | `extra docs sternbild-docs` | Manual |
| `pyproject.toml` | `extra examples torch` | Manual |
| `pyproject.toml` | `extra interp circuit-tracer` | Manual |
| `pyproject.toml` | `extra interp nnsight` | Dependabot |
| `pyproject.toml` | `extra interp sae-lens` | Dependabot |
| `pyproject.toml` | `extra interp torch` | Manual |
| `pyproject.toml` | `extra interp transformer-lens` | Dependabot outside the excluded versions |
| `pyproject.toml` | `extra interp transformers` | Dependabot |
| `pyproject.toml` | `extra site playwright` | Dependabot |
| `pyproject.toml` | `extra test agent-client-protocol` | Dependabot |
| `pyproject.toml` | `extra test anthropic` | Dependabot |
| `pyproject.toml` | `extra test circuit-tracer` | Manual |
| `pyproject.toml` | `extra test nnsight` | Dependabot |
| `pyproject.toml` | `extra test openai` | Dependabot |
| `pyproject.toml` | `extra test pydantic-ai-slim` | Dependabot |
| `pyproject.toml` | `extra test pytest` | Dependabot |
| `pyproject.toml` | `extra test pytest-xdist` | Dependabot |
| `pyproject.toml` | `extra test sae-lens` | Dependabot |
| `pyproject.toml` | `extra test torch` | Manual |
| `pyproject.toml` | `extra test transformer-lens` | Dependabot outside the excluded versions |
| `pyproject.toml` | `extra test transformers` | Dependabot |
| `pyproject.toml` | `extra torch torch` | Manual |
| `pyproject.toml` | `group coverage coverage` | Dependabot |
| `pyproject.toml` | `group unused vulture` | Dependabot |
| `pyproject.toml` | `requires-python` | Manual |
| `registry/demos.toml` | `circuit_trace commit` | Manual |
| `registry/demos.toml` | `circuit_trace python_version` | Manual |
| `registry/demos.toml` | `stable_diffusion commit` | Manual |
| `registry/demos.toml` | `stable_diffusion python_version` | Manual |
| `registry/examples.toml` | `circuit_trace commit` | Manual |
| `registry/examples.toml` | `stable_diffusion commit` | Manual |
| `registry/versions.toml` | `arrow_ipc_library` | Manual with the archive hash |
| `registry/versions.toml` | `libtorch` | Manual with the archive hash |
| `registry/versions.toml` | `luau` | Manual with the archive hash |
| `sdk/js/package.json` | `devDependencies @types/node` | npm install |
| `sdk/js/package.json` | `devDependencies esbuild` | npm install |
| `sdk/js/package.json` | `devDependencies typescript` | npm install |
| `src/agent/sidecar/pyproject.toml` | `project anthropic` | Manual |
| `src/agent/sidecar/pyproject.toml` | `project openai` | Manual |
| `src/agent/sidecar/pyproject.toml` | `project pydantic-ai-slim` | Manual |
| `src/agent/sidecar/pyproject.toml` | `requires-python` | Manual |
| `src/agent/sidecar/requirements.lock` | `annotated-types` | uv export |
| `src/agent/sidecar/requirements.lock` | `anthropic` | uv export |
| `src/agent/sidecar/requirements.lock` | `anyio` | uv export |
| `src/agent/sidecar/requirements.lock` | `docstring-parser` | uv export |
| `src/agent/sidecar/requirements.lock` | `genai-prices` | uv export |
| `src/agent/sidecar/requirements.lock` | `griffelib` | uv export |
| `src/agent/sidecar/requirements.lock` | `h11` | uv export |
| `src/agent/sidecar/requirements.lock` | `httpcore2` | uv export |
| `src/agent/sidecar/requirements.lock` | `httpx2` | uv export |
| `src/agent/sidecar/requirements.lock` | `httpx2-jsfetch` | uv export |
| `src/agent/sidecar/requirements.lock` | `idna` | uv export |
| `src/agent/sidecar/requirements.lock` | `jiter` | uv export |
| `src/agent/sidecar/requirements.lock` | `logfire-api` | uv export |
| `src/agent/sidecar/requirements.lock` | `numpy` | uv export |
| `src/agent/sidecar/requirements.lock` | `openai` | uv export |
| `src/agent/sidecar/requirements.lock` | `opentelemetry-api` | uv export |
| `src/agent/sidecar/requirements.lock` | `pillow` | uv export |
| `src/agent/sidecar/requirements.lock` | `pydantic` | uv export |
| `src/agent/sidecar/requirements.lock` | `pydantic-ai-slim` | uv export |
| `src/agent/sidecar/requirements.lock` | `pydantic-core` | uv export |
| `src/agent/sidecar/requirements.lock` | `pydantic-graph` | uv export |
| `src/agent/sidecar/requirements.lock` | `sniffio` | uv export |
| `src/agent/sidecar/requirements.lock` | `truststore` | uv export |
| `src/agent/sidecar/requirements.lock` | `typing-extensions` | uv export |
| `src/agent/sidecar/requirements.lock` | `typing-inspection` | uv export |
| `src/agent/sidecar/requirements.lock` | `websockets` | uv export |
| `src/agent/sidecar/uv.lock` | `annotated-types` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `anthropic` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `anyio` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `caliper-agent-runtime` | Local project manifest |
| `src/agent/sidecar/uv.lock` | `docstring-parser` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `genai-prices` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `griffelib` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `h11` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `httpcore2` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `httpx2` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `httpx2-jsfetch` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `idna` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `jiter` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `logfire-api` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `numpy` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `openai` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `opentelemetry-api` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `pillow` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `pydantic` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `pydantic-ai-slim` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `pydantic-core` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `pydantic-graph` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `sniffio` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `truststore` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `typing-extensions` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `typing-inspection` | uv lock --upgrade |
| `src/agent/sidecar/uv.lock` | `websockets` | uv lock --upgrade |
| `src/compute/wgsl/Cargo.lock` | `arrayvec` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `autocfg` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `bit-set` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `bit-vec` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `bitflags` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `bytemuck` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `bytemuck_derive` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `caliper-wgsl` | Local project manifest |
| `src/compute/wgsl/Cargo.lock` | `cfg-if` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `cfg_aliases` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `codespan-reporting` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `crunchy` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `equivalent` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `foldhash` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `half` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `hashbrown` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `indexmap` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `libm` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `log` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `naga` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `naga-types` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `num-traits` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `once_cell` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `proc-macro2` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `quote` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `rustc-hash` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `spirv` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `syn (1)` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `syn (2)` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `thiserror` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `thiserror-impl` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `unicode-ident` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `unicode-width` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `zerocopy` | cargo update |
| `src/compute/wgsl/Cargo.lock` | `zerocopy-derive` | cargo update |
| `src/compute/wgsl/Cargo.toml` | `dependencies naga` | cargo add |
| `tests/support/headless/requirements.txt` | `anywidget` | Manual |
| `tests/support/headless/requirements.txt` | `ipykernel` | Manual |
| `tests/support/headless/requirements.txt` | `jupyterlab` | Manual |
| `tests/support/headless/requirements.txt` | `nbclient` | Manual |
| `tests/support/headless/requirements.txt` | `nbformat` | Manual |
| `tests/support/headless/requirements.txt` | `notebook` | Manual |
| `tests/support/headless/requirements.txt` | `numpy` | Manual |
| `tests/support/headless/requirements.txt` | `pillow` | Manual |
| `tests/support/headless/requirements.txt` | `playwright` | Manual |
| `tests/support/headless/requirements.txt` | `pytest` | Manual |
| `tests/support/headless/requirements.txt` | `websockets` | Manual |
| `tools/boundaries/python/requirements.txt` | `import-linter` | Manual |
| `tools/boundaries/python/requirements.txt` | `ruff` | Manual |
| `tools/boundaries/web/package-lock.json` | `@eslint-community/eslint-utils` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint-community/eslint-utils/node_modules/eslint-visitor-keys` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint-community/regexpp` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/config-array` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/config-array/node_modules/brace-expansion` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/config-array/node_modules/minimatch` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/config-helpers` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/core` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/eslintrc` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/eslintrc/node_modules/brace-expansion` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/eslintrc/node_modules/minimatch` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/js` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/object-schema` | npm update |
| `tools/boundaries/web/package-lock.json` | `@eslint/plugin-kit` | npm update |
| `tools/boundaries/web/package-lock.json` | `@humanfs/core` | npm update |
| `tools/boundaries/web/package-lock.json` | `@humanfs/node` | npm update |
| `tools/boundaries/web/package-lock.json` | `@humanfs/types` | npm update |
| `tools/boundaries/web/package-lock.json` | `@humanwhocodes/module-importer` | npm update |
| `tools/boundaries/web/package-lock.json` | `@humanwhocodes/retry` | npm update |
| `tools/boundaries/web/package-lock.json` | `@rtsao/scc` | npm update |
| `tools/boundaries/web/package-lock.json` | `@types/estree` | npm update |
| `tools/boundaries/web/package-lock.json` | `@types/json-schema` | npm update |
| `tools/boundaries/web/package-lock.json` | `@types/json5` | npm update |
| `tools/boundaries/web/package-lock.json` | `@typescript-eslint/parser` | npm update |
| `tools/boundaries/web/package-lock.json` | `@typescript-eslint/project-service` | npm update |
| `tools/boundaries/web/package-lock.json` | `@typescript-eslint/scope-manager` | npm update |
| `tools/boundaries/web/package-lock.json` | `@typescript-eslint/tsconfig-utils` | npm update |
| `tools/boundaries/web/package-lock.json` | `@typescript-eslint/types` | npm update |
| `tools/boundaries/web/package-lock.json` | `@typescript-eslint/typescript-estree` | npm update |
| `tools/boundaries/web/package-lock.json` | `@typescript-eslint/visitor-keys` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-android-arm-eabi` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-android-arm64` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-darwin-arm64` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-darwin-x64` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-freebsd-x64` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-arm-gnueabihf` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-arm-musleabihf` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-arm64-gnu` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-arm64-musl` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-loong64-gnu` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-loong64-musl` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-ppc64-gnu` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-riscv64-gnu` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-riscv64-musl` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-s390x-gnu` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-x64-gnu` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-linux-x64-musl` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-openharmony-arm64` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-win32-arm64-msvc` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-win32-ia32-msvc` | npm update |
| `tools/boundaries/web/package-lock.json` | `@unrs/resolver-binding-win32-x64-msvc` | npm update |
| `tools/boundaries/web/package-lock.json` | `acorn` | npm update |
| `tools/boundaries/web/package-lock.json` | `acorn-jsx` | npm update |
| `tools/boundaries/web/package-lock.json` | `ajv` | npm update |
| `tools/boundaries/web/package-lock.json` | `ansi-styles` | npm update |
| `tools/boundaries/web/package-lock.json` | `argparse` | npm update |
| `tools/boundaries/web/package-lock.json` | `array-buffer-byte-length` | npm update |
| `tools/boundaries/web/package-lock.json` | `array-includes` | npm update |
| `tools/boundaries/web/package-lock.json` | `array.prototype.findlastindex` | npm update |
| `tools/boundaries/web/package-lock.json` | `array.prototype.flat` | npm update |
| `tools/boundaries/web/package-lock.json` | `array.prototype.flatmap` | npm update |
| `tools/boundaries/web/package-lock.json` | `arraybuffer.prototype.slice` | npm update |
| `tools/boundaries/web/package-lock.json` | `async-function` | npm update |
| `tools/boundaries/web/package-lock.json` | `available-typed-arrays` | npm update |
| `tools/boundaries/web/package-lock.json` | `balanced-match` | npm update |
| `tools/boundaries/web/package-lock.json` | `brace-expansion` | npm update |
| `tools/boundaries/web/package-lock.json` | `call-bind` | npm update |
| `tools/boundaries/web/package-lock.json` | `call-bind-apply-helpers` | npm update |
| `tools/boundaries/web/package-lock.json` | `call-bound` | npm update |
| `tools/boundaries/web/package-lock.json` | `callsites` | npm update |
| `tools/boundaries/web/package-lock.json` | `chalk` | npm update |
| `tools/boundaries/web/package-lock.json` | `color-convert` | npm update |
| `tools/boundaries/web/package-lock.json` | `color-name` | npm update |
| `tools/boundaries/web/package-lock.json` | `concat-map` | npm update |
| `tools/boundaries/web/package-lock.json` | `cross-spawn` | npm update |
| `tools/boundaries/web/package-lock.json` | `data-view-buffer` | npm update |
| `tools/boundaries/web/package-lock.json` | `data-view-byte-length` | npm update |
| `tools/boundaries/web/package-lock.json` | `data-view-byte-offset` | npm update |
| `tools/boundaries/web/package-lock.json` | `debug` | npm update |
| `tools/boundaries/web/package-lock.json` | `deep-is` | npm update |
| `tools/boundaries/web/package-lock.json` | `define-data-property` | npm update |
| `tools/boundaries/web/package-lock.json` | `define-properties` | npm update |
| `tools/boundaries/web/package-lock.json` | `doctrine` | npm update |
| `tools/boundaries/web/package-lock.json` | `dunder-proto` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-abstract` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-abstract-get` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-define-property` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-errors` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-object-atoms` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-set-tostringtag` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-shim-unscopables` | npm update |
| `tools/boundaries/web/package-lock.json` | `es-to-primitive` | npm update |
| `tools/boundaries/web/package-lock.json` | `escape-string-regexp` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-import-context` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-import-resolver-node` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-import-resolver-node/node_modules/debug` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-import-resolver-typescript` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-module-utils` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-module-utils/node_modules/debug` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-plugin-import` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-plugin-import/node_modules/brace-expansion` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-plugin-import/node_modules/debug` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-plugin-import/node_modules/minimatch` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-plugin-import/node_modules/semver` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-plugin-playwright` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-plugin-playwright/node_modules/globals` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-scope` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint-visitor-keys` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint/node_modules/brace-expansion` | npm update |
| `tools/boundaries/web/package-lock.json` | `eslint/node_modules/minimatch` | npm update |
| `tools/boundaries/web/package-lock.json` | `espree` | npm update |
| `tools/boundaries/web/package-lock.json` | `esquery` | npm update |
| `tools/boundaries/web/package-lock.json` | `esrecurse` | npm update |
| `tools/boundaries/web/package-lock.json` | `estraverse` | npm update |
| `tools/boundaries/web/package-lock.json` | `esutils` | npm update |
| `tools/boundaries/web/package-lock.json` | `fast-deep-equal` | npm update |
| `tools/boundaries/web/package-lock.json` | `fast-json-stable-stringify` | npm update |
| `tools/boundaries/web/package-lock.json` | `fast-levenshtein` | npm update |
| `tools/boundaries/web/package-lock.json` | `fdir` | npm update |
| `tools/boundaries/web/package-lock.json` | `file-entry-cache` | npm update |
| `tools/boundaries/web/package-lock.json` | `find-up` | npm update |
| `tools/boundaries/web/package-lock.json` | `flat-cache` | npm update |
| `tools/boundaries/web/package-lock.json` | `flatted` | npm update |
| `tools/boundaries/web/package-lock.json` | `for-each` | npm update |
| `tools/boundaries/web/package-lock.json` | `fsevents` | npm update |
| `tools/boundaries/web/package-lock.json` | `function-bind` | npm update |
| `tools/boundaries/web/package-lock.json` | `function.prototype.name` | npm update |
| `tools/boundaries/web/package-lock.json` | `functions-have-names` | npm update |
| `tools/boundaries/web/package-lock.json` | `generator-function` | npm update |
| `tools/boundaries/web/package-lock.json` | `get-intrinsic` | npm update |
| `tools/boundaries/web/package-lock.json` | `get-proto` | npm update |
| `tools/boundaries/web/package-lock.json` | `get-symbol-description` | npm update |
| `tools/boundaries/web/package-lock.json` | `get-tsconfig` | npm update |
| `tools/boundaries/web/package-lock.json` | `glob-parent` | npm update |
| `tools/boundaries/web/package-lock.json` | `globals` | npm update |
| `tools/boundaries/web/package-lock.json` | `globalthis` | npm update |
| `tools/boundaries/web/package-lock.json` | `gopd` | npm update |
| `tools/boundaries/web/package-lock.json` | `has-bigints` | npm update |
| `tools/boundaries/web/package-lock.json` | `has-flag` | npm update |
| `tools/boundaries/web/package-lock.json` | `has-property-descriptors` | npm update |
| `tools/boundaries/web/package-lock.json` | `has-proto` | npm update |
| `tools/boundaries/web/package-lock.json` | `has-symbols` | npm update |
| `tools/boundaries/web/package-lock.json` | `has-tostringtag` | npm update |
| `tools/boundaries/web/package-lock.json` | `hasown` | npm update |
| `tools/boundaries/web/package-lock.json` | `ignore` | npm update |
| `tools/boundaries/web/package-lock.json` | `import-fresh` | npm update |
| `tools/boundaries/web/package-lock.json` | `imurmurhash` | npm update |
| `tools/boundaries/web/package-lock.json` | `internal-slot` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-array-buffer` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-async-function` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-bigint` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-boolean-object` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-bun-module` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-callable` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-core-module` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-data-view` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-date-object` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-document.all` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-extglob` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-finalizationregistry` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-generator-function` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-glob` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-map` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-negative-zero` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-number-object` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-regex` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-set` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-shared-array-buffer` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-string` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-symbol` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-typed-array` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-weakmap` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-weakref` | npm update |
| `tools/boundaries/web/package-lock.json` | `is-weakset` | npm update |
| `tools/boundaries/web/package-lock.json` | `isarray` | npm update |
| `tools/boundaries/web/package-lock.json` | `isexe` | npm update |
| `tools/boundaries/web/package-lock.json` | `js-yaml` | npm update |
| `tools/boundaries/web/package-lock.json` | `json-buffer` | npm update |
| `tools/boundaries/web/package-lock.json` | `json-schema-traverse` | npm update |
| `tools/boundaries/web/package-lock.json` | `json-stable-stringify-without-jsonify` | npm update |
| `tools/boundaries/web/package-lock.json` | `json5` | npm update |
| `tools/boundaries/web/package-lock.json` | `keyv` | npm update |
| `tools/boundaries/web/package-lock.json` | `levn` | npm update |
| `tools/boundaries/web/package-lock.json` | `locate-path` | npm update |
| `tools/boundaries/web/package-lock.json` | `lodash.merge` | npm update |
| `tools/boundaries/web/package-lock.json` | `math-intrinsics` | npm update |
| `tools/boundaries/web/package-lock.json` | `minimatch` | npm update |
| `tools/boundaries/web/package-lock.json` | `minimist` | npm update |
| `tools/boundaries/web/package-lock.json` | `ms` | npm update |
| `tools/boundaries/web/package-lock.json` | `napi-postinstall` | npm update |
| `tools/boundaries/web/package-lock.json` | `natural-compare` | npm update |
| `tools/boundaries/web/package-lock.json` | `node-exports-info` | npm update |
| `tools/boundaries/web/package-lock.json` | `node-exports-info/node_modules/semver` | npm update |
| `tools/boundaries/web/package-lock.json` | `object-inspect` | npm update |
| `tools/boundaries/web/package-lock.json` | `object-keys` | npm update |
| `tools/boundaries/web/package-lock.json` | `object.assign` | npm update |
| `tools/boundaries/web/package-lock.json` | `object.entries` | npm update |
| `tools/boundaries/web/package-lock.json` | `object.fromentries` | npm update |
| `tools/boundaries/web/package-lock.json` | `object.groupby` | npm update |
| `tools/boundaries/web/package-lock.json` | `object.values` | npm update |
| `tools/boundaries/web/package-lock.json` | `optionator` | npm update |
| `tools/boundaries/web/package-lock.json` | `own-keys` | npm update |
| `tools/boundaries/web/package-lock.json` | `p-limit` | npm update |
| `tools/boundaries/web/package-lock.json` | `p-locate` | npm update |
| `tools/boundaries/web/package-lock.json` | `parent-module` | npm update |
| `tools/boundaries/web/package-lock.json` | `path-exists` | npm update |
| `tools/boundaries/web/package-lock.json` | `path-key` | npm update |
| `tools/boundaries/web/package-lock.json` | `path-parse` | npm update |
| `tools/boundaries/web/package-lock.json` | `picomatch` | npm update |
| `tools/boundaries/web/package-lock.json` | `possible-typed-array-names` | npm update |
| `tools/boundaries/web/package-lock.json` | `prelude-ls` | npm update |
| `tools/boundaries/web/package-lock.json` | `punycode` | npm update |
| `tools/boundaries/web/package-lock.json` | `pyright` | npm update |
| `tools/boundaries/web/package-lock.json` | `reflect.getprototypeof` | npm update |
| `tools/boundaries/web/package-lock.json` | `regexp.prototype.flags` | npm update |
| `tools/boundaries/web/package-lock.json` | `resolve` | npm update |
| `tools/boundaries/web/package-lock.json` | `resolve-from` | npm update |
| `tools/boundaries/web/package-lock.json` | `resolve-pkg-maps` | npm update |
| `tools/boundaries/web/package-lock.json` | `safe-array-concat` | npm update |
| `tools/boundaries/web/package-lock.json` | `safe-push-apply` | npm update |
| `tools/boundaries/web/package-lock.json` | `safe-regex-test` | npm update |
| `tools/boundaries/web/package-lock.json` | `semver` | npm update |
| `tools/boundaries/web/package-lock.json` | `set-function-length` | npm update |
| `tools/boundaries/web/package-lock.json` | `set-function-name` | npm update |
| `tools/boundaries/web/package-lock.json` | `set-proto` | npm update |
| `tools/boundaries/web/package-lock.json` | `shebang-command` | npm update |
| `tools/boundaries/web/package-lock.json` | `shebang-regex` | npm update |
| `tools/boundaries/web/package-lock.json` | `side-channel` | npm update |
| `tools/boundaries/web/package-lock.json` | `side-channel-list` | npm update |
| `tools/boundaries/web/package-lock.json` | `side-channel-map` | npm update |
| `tools/boundaries/web/package-lock.json` | `side-channel-weakmap` | npm update |
| `tools/boundaries/web/package-lock.json` | `stable-hash-x` | npm update |
| `tools/boundaries/web/package-lock.json` | `stop-iteration-iterator` | npm update |
| `tools/boundaries/web/package-lock.json` | `string.prototype.trim` | npm update |
| `tools/boundaries/web/package-lock.json` | `string.prototype.trimend` | npm update |
| `tools/boundaries/web/package-lock.json` | `string.prototype.trimstart` | npm update |
| `tools/boundaries/web/package-lock.json` | `strip-bom` | npm update |
| `tools/boundaries/web/package-lock.json` | `strip-json-comments` | npm update |
| `tools/boundaries/web/package-lock.json` | `supports-color` | npm update |
| `tools/boundaries/web/package-lock.json` | `supports-preserve-symlinks-flag` | npm update |
| `tools/boundaries/web/package-lock.json` | `tinyglobby` | npm update |
| `tools/boundaries/web/package-lock.json` | `ts-api-utils` | npm update |
| `tools/boundaries/web/package-lock.json` | `tsconfig-paths` | npm update |
| `tools/boundaries/web/package-lock.json` | `type-check` | npm update |
| `tools/boundaries/web/package-lock.json` | `type-fest` | npm update |
| `tools/boundaries/web/package-lock.json` | `typed-array-buffer` | npm update |
| `tools/boundaries/web/package-lock.json` | `typed-array-byte-length` | npm update |
| `tools/boundaries/web/package-lock.json` | `typed-array-byte-offset` | npm update |
| `tools/boundaries/web/package-lock.json` | `typed-array-length` | npm update |
| `tools/boundaries/web/package-lock.json` | `typescript` | npm update |
| `tools/boundaries/web/package-lock.json` | `unbox-primitive` | npm update |
| `tools/boundaries/web/package-lock.json` | `unrs-resolver` | npm update |
| `tools/boundaries/web/package-lock.json` | `uri-js` | npm update |
| `tools/boundaries/web/package-lock.json` | `which` | npm update |
| `tools/boundaries/web/package-lock.json` | `which-boxed-primitive` | npm update |
| `tools/boundaries/web/package-lock.json` | `which-builtin-type` | npm update |
| `tools/boundaries/web/package-lock.json` | `which-collection` | npm update |
| `tools/boundaries/web/package-lock.json` | `which-typed-array` | npm update |
| `tools/boundaries/web/package-lock.json` | `word-wrap` | npm update |
| `tools/boundaries/web/package-lock.json` | `yocto-queue` | npm update |
| `tools/boundaries/web/package.json` | `devDependencies @typescript-eslint/parser` | npm install |
| `tools/boundaries/web/package.json` | `devDependencies eslint` | npm install |
| `tools/boundaries/web/package.json` | `devDependencies eslint-import-resolver-typescript` | npm install |
| `tools/boundaries/web/package.json` | `devDependencies eslint-plugin-import` | npm install |
| `tools/boundaries/web/package.json` | `devDependencies eslint-plugin-playwright` | npm install |
| `tools/boundaries/web/package.json` | `devDependencies pyright` | npm install |
| `tools/boundaries/web/package.json` | `devDependencies typescript` | npm install |
| `tools/shaders/naga-driver/Cargo.lock` | `arrayvec` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `autocfg` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `bit-set` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `bit-vec` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `bitflags` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `bytemuck` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `bytemuck_derive` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `caliper-naga-driver` | Local project manifest |
| `tools/shaders/naga-driver/Cargo.lock` | `cfg-if` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `cfg_aliases` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `codespan-reporting` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `crunchy` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `equivalent` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `foldhash` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `half` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `hashbrown` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `indexmap` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `libm` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `log` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `naga` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `naga-types` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `num-traits` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `once_cell` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `proc-macro2` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `quote` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `rustc-hash` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `spirv` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `syn (1)` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `syn (2)` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `thiserror` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `thiserror-impl` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `unicode-ident` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `unicode-width` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `zerocopy` | cargo update |
| `tools/shaders/naga-driver/Cargo.lock` | `zerocopy-derive` | cargo update |
| `tools/shaders/naga-driver/Cargo.toml` | `dependencies naga` | cargo add |
| `web/package.json` | `dependencies @caliper/view` | npm install |
| `web/package.json` | `devDependencies esbuild` | npm install |
| `web/package.json` | `devDependencies typescript` | npm install |
| `web/wasm/emscripten-version.txt` | `emscripten` | Manual |
| `web/wasm/test/package-lock.json` | `playwright-core` | npm update |
| `web/wasm/test/package.json` | `devDependencies playwright-core` | npm install |
<!-- END generated pins versions -->

### Manual Updates

The files below contain pins in commands or platform conditions. Review these rows when you change the commands. For each archive with a hash, update the version and the hash together. The bootstrap installer must also work without a checkout of the repository.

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
