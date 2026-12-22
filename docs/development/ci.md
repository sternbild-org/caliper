# CI

Caliper builds and checks code on GitHub Actions. Thirteen workflows validate native binaries, sanitizer builds, Linux builds, Caliper JS, shaders, the WGSL library, interpretability fixtures, packaged releases, the landing site, and documentation.

## Workflows

| Workflow | File | Triggers | Scope |
|---|---|---|---|
| Build | `.github/workflows/build.yml` | Pull requests, merge groups, pushes to `main` outside docs-only paths, and manual runs | Builds and tests Caliper App, Caliper Py, builder, and Caliper SDK targets on macOS and Windows. |
| Sanitizers | `.github/workflows/sanitizers.yml` | Pull requests, merge groups, pushes to `main` outside docs-only paths, manual runs, and the nightly workflow | Runs `scope` on every pull request, skips native jobs for docs-only changes, and checks headless suites on Linux and platform suites on macOS ([Sanitizer Workflow](#sanitizer-workflow)). |
| Identity | `.github/workflows/identity.yml` | Pull requests, merge groups and pushes to `main` | Checks commit identities and public output for contributor data. |
| Linux | `.github/workflows/linux.yml` | Pull requests, merge groups, pushes to `main` outside docs-only paths, and manual runs | Builds the app and the builder without Torch and CUDA on a hosted Linux aarch64 runner and runs the tests that need no GPU ([Linux Workflow](#linux-workflow)). |
| `Browser views` | `.github/workflows/web.yml` | Pull requests and pushes to `main` that change `web/`, WebAssembly sources, or packaging scripts, plus merge groups and manual runs | Builds WebAssembly views for Caliper JS at pinned Emscripten, runs Playwright suites in Chromium, uploads `caliper-views`, and builds the wheel on `main` or manual runs. |
| Nightly Tests | `.github/workflows/nightly.yml` | Daily at 00:30 UTC and manual runs | Runs native tests with the `nightly` label on macOS and Windows, browser bounds, pixel parity, and packaged install on macOS, plus the TSan stress job. |
| Shaders | `.github/workflows/shaders.yml` | Pull requests and pushes to `main` that change `src/gpu/shaders/`, `src/compute/gfx/gfx.h`, or `tools/shaders/`, plus manual runs | Uses the hosted Ubuntu toolchain and pinned Naga, runs `tools/shaders/generate.py --check`, tests the generator, validates SPIR-V, and checks C++17 headers ([Graphics and Pieces](graphics-and-pieces.md#translator)). |
| WGSL Library | `.github/workflows/wgsl.yml` | Pull requests and pushes to `main` that change `tools/shaders/caliper-wgsl/`, `cmake/CaliperWgsl.cmake`, `src/compute/programs/tests/`, or generated shaders, plus manual runs | Builds prebuilt `caliper_wgsl` archives on macOS and Windows, runs Rust and C tests, uploads archives, and publishes a release when requested on `main`. |
| Interpretability | `.github/workflows/interp.yml` | Pull requests and pushes to `main` that change `sdk/python/`, `tools/interp/`, `tests/commands/interp/`, library pieces, or `pyproject.toml`, plus manual runs | Runs offline CPU interpretability fixtures on `macos-15` and `windows-latest`. |
| Release | `.github/workflows/release.yml` | Tag pushes matching `v*` and manual runs | Builds `Caliper.app`, `Caliper-cpp-macos-arm64.tar.gz`, the Caliper Py wheel, WebAssembly views, `install.sh`, and `SHA256SUMS` on `macos-15`, runs `tests/install/acceptance_packaged_install.py`, and creates a draft release. |
| Docs | `.github/workflows/docs.yml` | Pull requests that change `docs/`, reference sources, or doc scripts, plus manual runs. A change to `site/` alone runs Site instead. | Runs heading, generated-reference, stale-reference, unit-test, and strict MkDocs checks without publication. |
| Site | `.github/workflows/site.yml` | Pull requests that change `site/`, `examples/`, `registry/`, or the site check scripts, plus manual runs | Builds the examples page, checks that every site script parses and every local file a page names exists, runs the site examples tests, and opens the landing page in headless Chrome. |
| Deploy Pages | `.github/workflows/pages.yml` | Pushes to `main` that change `site/`, `docs/`, or embedded sources, plus manual runs | Requires the static replay module and the generated pages. On `main` it deploys `site/` and `build/wiki-site/` to GitHub Pages. |

A new revision cancels only the older check of that pull request. Independent manual and push runs keep separate results. Pages serializes deployments to one site. Release serializes uploads to each tag.

## Workflow Selection and Merging

GitHub checks identity and native scope on every pull request. The path filters select the other workflows. For example, a change to a site page selects Site. A change to a documentation page selects Docs. Both changes skip native builds.

Build, Linux and Sanitizers check each draft revision. A change of review state does not require a second build. A merge group checks the combined revision.

Build, Linux, Sanitizers and the Caliper JS workflow use the `native-scope` action. It reads `tools/sanitizer_expectations.py` from the event base for pull requests and merge groups. A failed check or an invalid result fails the build. Only an explicit `native=false` result skips it.

The read-only `identity` job cancels only superseded revisions of one pull request. It uses full history to check each commit between the event base and head. It applies the [identity rule](code-conventions.md#commits-and-pull-requests) to the original author and committer addresses without mailmap aliases. It rejects addresses outside its allow list.

The job rejects absolute contributor home paths in commit messages, tracked text, the built site and the built docs. It checks each path on the line. The job fails if it cannot read the range, build the pages or check the output.

The check accepts an exact placeholder anywhere in a sentence. A longer word can identify a different account. In macOS and Linux examples, whitespace ends the account word. A slash in a later word can belong to a relative path.

Windows profile names can contain spaces, and Windows accepts both slashes and backslashes. A profile path can thus look like a placeholder followed by a relative path. The check accepts this ambiguous case if the first word matches the placeholder exactly. It rejects other profile names even if they contain spaces.

A home path error gives the file name and path relative to the checkout or the specified output folder. For a commit message, the error gives the full commit ID. Line numbers start at one and include blank lines. The job omits the matched text and masks private path components. It escapes special characters in file names because the runner can read them as commands.

Branch protection on `main` requires the six checks `macos`, `asan`, `tsan`, `windows`, `linux` and `identity`. Each required job has a fixed name. GitHub counts a job that skips a documentation change as successful. The native checks fail if the scope check fails. A cancelled run has no result to combine. A pull request merges through the merge queue only after every other check that ran on it passes. Branch protection does not apply to administrators. [Commits and Pull Requests](code-conventions.md#commits-and-pull-requests) gives the merge rule.

## Lane Workflows

[Test Lanes](testing.md#test-lanes) in Testing gives what the merge lane and the nightly lane run. Pull requests and pushes use the merge lane. The nightly workflow, which runs daily at 00:30 UTC and by hand (`workflow_dispatch`), calls the same native and browser workflows with `nightly: true`, and Sanitizers with `stress: true`. Thus both lanes use the same platforms, build options, and dependencies. The nightly workflow selects the nightly tests and the packaged install job.

[Time Limits](#time-limits) gives the rule for the time limits of jobs and steps.

Hosted macOS runners can expose Metal without PyTorch MPS. An acceptance suite can skip if the required device is unavailable. At the end of each native job, `CTest summary` reads the JUnit files of every `ctest` step with `tools/ctest_summary.py`. The script writes the passed, failed, and `NOT RUN ON THIS RUNNER` table to the CI log and the job summary. It lists each skipped test with its reason and emits one `notice` annotation with those names and reasons. A skipped test never counts as passed there, because the `ctest` line counts skipped tests as passed.

The [local real-model gate](testing.md#local-real-model-gate) of Testing runs outside hosted CI, and Testing gives its rules.

[GitHub schedule events](https://docs.github.com/en/actions/reference/workflows-and-actions/events-that-trigger-workflows#schedule) can face delays or cancellation under high load at the start of an hour. The nightly run uses the midpoint of the first UTC hour.

A scheduled run skips the three lanes only when its revision and the default branch match the last successful scheduled revision. A manual request always selects the tests. The report uses the last result of each job across attempts.

The nightly job uploads parity metrics and failure captures. An owner must inspect each nightly failure before the next merge.

## Time Limits

A workflow sets no time limit on a job or step. CTest entries use `TIMEOUT 0`. A test waits for its completion event. Runner load and cache state affect duration and cannot prove failure.

The hosted service and the merge queue each impose a limit of 360 minutes. A tool that measures performance can specify a sample duration. Sample duration does not determine success or failure.

A person or an agent can cancel a run whose log shows no progress. A cancellation is a decision with that evidence, and the test that did not end is a defect with its own pull request, as [Limits, Behaviors and Permissions](code-conventions.md#limits-behaviors-and-permissions) states.

## Platforms

| Platform | Runner | LibTorch | Graphics and GPU | Builder |
|---|---|---|---|---|
| macOS | `macos-15` (Apple Silicon) | Prebuilt `arm64` archive | Metal backend and MPS cases run when a Metal device exists | Enabled (`CALIPER_WITH_BUILDER=ON`) with C++ and Python suites |
| Windows | `windows-latest` (MSVC) | Prebuilt CPU archive | Vulkan through `volk` with fetched `Vulkan-Headers`, and `glslang` in-tree. `USE_CUDA` turns off without a toolkit | Disabled by default (`CALIPER_WITH_BUILDER=OFF`) |

On macOS, `tools/check_macos_min.py` fails unless `caliper`, `caliper-viewer`, `libcaliper_cpp.dylib`, `libcaliper_producer.dylib`, `libcaliper_embed.dylib`, and binaries built with Caliper SDK target macOS 14.0. The `Browser views` wheel job checks the wheel platform tag and bundled binaries in the same way. On Windows, `tests/CMakeLists.txt` copies LibTorch DLLs beside test binaries because Windows has no rpath.

Both platforms in `.github/workflows/build.yml` use these core steps. The external SDK probes run only in the merge lane:

1. Check out the repository and run `./init-submodules.sh`, which clears `third_party/` and build directories before submodule setup.
2. Restore the shared LibTorch cache at `~/.cache/caliper/libtorch` and initialize `sccache`.
3. Configure with `cmake --preset release`, `sccache` launchers, and external probe directories (`CALIPER_SDK_PROBE_DIR`, `CALIPER_EMBED_PROBE_DIR`, `CALIPER_CPP_PROBE_DIR`).
4. Build with `cmake --build cmake-build-release --parallel`. The core build compiles no instruments.
5. Run CTest with `-LE '^(nightly|manual)$'` for the merge lane or `-L '^nightly$'` for the nightly lane. The nightly pixel comparison step runs the dashboard and UI parity entries separately.
6. Upload `Testing/Temporary/LastTest.log` on failure.
7. Run the `sdk-instruments` action. It installs Caliper SDK and builds `examples/hello_world`. If the SDK includes LibTorch, it also builds `examples/mnist`. The same script uses `caliper new demo-starter` and checks the new instrument against the installed SDK. The job requires its fixture test.

The macOS job also builds the full `debug` preset because the default Arrow configuration treats warnings as errors in Debug. Caliper sets `BUILD_WARNING_LEVEL=PRODUCTION` only when CMake configures Arrow. The tests use the release build and can run if the debug build fails. Windows and macOS test the same merge commit.

The macOS merge lane adds Python, builder, and interpretability checks:

- Creates a Python 3.12 environment with `torch==2.15.0`, `torchvision`, interpretability packages (`transformers`, `transformer-lens`, `sae-lens`, `nnsight`, `circuit-tracer`), the `[agent]` and `[test]` extras in `pyproject.toml`, and `caliper._netio` (`tools/build_netio.py`). Configure passes this interpreter as `CALIPER_ACCEPTANCE_PYTHON` and `CALIPER_BUILDER_TEST_PYTHON`.
- Verifies Rust tools and sets `CALIPER_WGSL_FROM_SOURCE=ON` to compile the runtime WGSL library.
- Builds `_producer`, `_native`, and `_live` in `cmake-build-python` against `libcaliper_wgsl.a` and copies them into `sdk/python/caliper/`.
- Runs `builder_agent_py` in its own CTest step. A skip fails the step.
- Runs the individual acceptance suites for MNIST and programmable graphics. Each Metal or PyTorch MPS skip emits a CI log notice, and any other prerequisite skip fails the step.
- Runs the `sdk/python/tests/` CPU suite with `pytest -q -rs -p no:cacheprovider sdk/python/tests -m "not gpu and not window and not notebook and not timing" --strict-markers` and the canonical MNIST example check (`python -m caliper.examples.mnist --mode none --steps 20`).
- Runs `tests/commands/interp/test_native_capability.py` and `tests/commands/interp/test_command_sidecar.py` against `caliper-interpret-command-host` and Caliper MCP (`caliper-mcp`).

On a pull request, `Browser Fixtures and Module` can use the three Release WebAssembly files from `Browser views`. Build selects the artifact for the exact merge commit, runner OS, architecture and Emscripten version. It verifies the files and their checksums. If the files are unavailable or invalid, Build uses the pinned Emscripten version to build them. The `acceptance` action runs `caliper_dashboard_viewer_acceptance` and `caliper_browser_session_acceptance` by name. It runs after the build, Python modules and browser fixtures succeed. The same action checks the other native suites after the Python modules build. It reuses the test Python, MNIST cache, web packages, and headless Chromium. It copies the WebAssembly files from the fixture output folder into `sdk/python/caliper/_web/`.

The [Viewer test](testing.md#dashboard-viewer-acceptance) and [Browser Session Acceptance](testing.md#browser-session-acceptance) run the MNIST example on PyTorch MPS. Both entries are excluded from the general CTest selection. Hosted macOS runners expose no GPU for PyTorch MPS, thus the step emits a `notice` for a GPU skip. `CTest summary` lists each skipped test and its reason in the CI log and job summary. For either test, a non-GPU prerequisite skip, absent test, or nonzero CTest exit fails the step. Set `CALIPER_REQUIRE_GPU=1` on a GPU machine to fail a skip.

The nightly `macos-package` job and Release use the same Apple Silicon runner and installer check. The read-only build supplies the tested assets to a separate upload job. Only that job can update a draft. It refuses to change a published release. The `package-macos` action packages `Caliper.app`, `Caliper-cpp-macos-arm64.tar.gz`, the wheel, and `install.sh` with `tools/package_macos.py`, then runs the clean-prefix packaged acceptance check (`tests/install/acceptance_packaged_install.py`).

Hosted runners do not guarantee a GPU. GPU suites (`gfx`, `embed`, `torch`, `live`) exit with code 77 and report as skipped without a Metal or Vulkan device. On Windows, Caliper has no fallback renderer, so `caliper_gfx_tests`, drawing cases of `caliper_embed_tests`, `caliper_cli_shot_temp`, `caliper_cli_shot_data_dir`, and the offscreen run of `caliper_embed_install` skip with explicit reasons. The refusal suites (`caliper_cli_app_no_renderer`, `caliper_cli_shot_no_renderer`, `caliper_cli_app_renderer_gl`, `caliper_cli_shot_renderer_gl`, and `embed/refusal`) need no GPU and pass on both lanes. Set `CALIPER_REQUIRE_GPU=1` on a dedicated GPU lane to make skips fail.

To reproduce a lane locally, run the same configure, build, and test commands. [Setup and Build](setup-and-build.md) covers prerequisites and toolchains.

## Linux Workflow

`.github/workflows/linux.yml` builds Caliper on GitHub's hosted Linux aarch64 runner (`ubuntu-24.04-arm`). The job `linux` configures the `release-notorch` preset, builds the app `caliper` and five test binaries, and runs the Linux CPU gate tests. These tests cover the command-line parser and metrics cases, the builder subprocess cases, the Caliper C++ wire fixtures, the controls test, the secret service and the command-line error cases. The hosted runner has no GPU, and thus the CUDA and Vulkan tests stay in the Spark gate on the GB10.

The Linux job uses the same scope and cancellation rules as Build.

## Sanitizer Workflow

The Sanitizers workflow runs on native changes, merge groups, manual requests and pushes to `main` outside documentation paths. A draft receives the same checks as any other pull request. The `asan` job runs AddressSanitizer and UndefinedBehaviorSanitizer. It reports its own result. The standalone UI tests link the session library for the virtual pointer checks on `RunControl`.

The `linux-asan` and `linux-tsan` jobs run on `ubuntu-24.04-arm`. They use Clang and the `release-notorch` preset. The first job runs AddressSanitizer and UndefinedBehaviorSanitizer. The second runs ThreadSanitizer. Both jobs build `caliper_headless_tests` and run the CTest entries with the `headless` label. Each binary must report at least one doctest case. The Mac suppression file does not apply to Linux.

The Linux jobs use the system allocator because sanitizer runtimes must observe the lifetime of each allocation. The Python test environment includes the `interp` extra for the CPU model scripts. The native binaries do not link LibTorch. The agent unit tests use the in-memory store. The separate `linux` job checks the system keyring with a private D-Bus session and GNOME daemon.

The Mac jobs set `CALIPER_SANITIZER_PLATFORM_ONLY=ON`. CMake excludes portable test binaries from the default build and marks their CTest entries with `linux_sanitizer`. The Mac jobs skip this label in both the CPU and GPU steps. They retain platform services, Metal and suites with cases for both systems.

ThreadSanitizer took 3948 seconds and AddressSanitizer took 2587 seconds in the median of eight runs. Thus two jobs share the ThreadSanitizer suites. The `tsan-blueprint` job runs serial `blueprint_runtime` tests. The `tsan-main` job runs the CPU tests and the other GPU tests. The required `tsan` job checks both results unless the run ends by cancellation.

`tools/sanitize.sh` selects suites by label. It uses one worker per CPU unless `CMAKE_BUILD_PARALLEL_LEVEL` specifies a lower limit.

[Sanitizers and Thread Safety](testing.md#sanitizers-and-thread-safety) gives what `tools/sanitizer-suppressions/` can suppress. The `evidence/` folder of `tools/sanitizer-suppressions/` holds programs that reproduce the two causes of a false ThreadSanitizer report on macOS without Caliper. `source-cache` saves only after archive restore, submodule setup, and the build succeed, and `submodule-cache` saves only when the job succeeds.

ThreadSanitizer on macOS can report a data race between two accesses to different allocations. The runtime can keep the access history of a freed heap block, and of the `errno` of an ended thread. Memory that the system maps at the same address later inherits that history, for example the contents of a new `MTLBuffer`. Such a report shows two unrelated stacks and no `Location is heap block` line. `tools/sanitizer-suppressions/tsan.txt` suppresses these reports with `race_top` entries that name a DuckDB function as the top frame of one access. Each of these entries cites its CI reports and states what it can hide.

Each native job fails on a sanitizer finding. Any UBSan, TSan, or unexpected ASan report from Caliper or third-party code fails the job, even when `ctest` exits zero. A crash of a test process, an abort, a timeout, an unknown exception, truncated output, or an incomplete doctest summary also fails the job. So do a test that fails to start, a JUnit file in which every test skipped, and a `ctest` exit status that the failed tests do not explain. After each suite, the workflow passes `--ctest-exit-code` and `--reports-dir` to `tools/sanitizer_expectations.py`. The script applies the rule to the JUnit file and the report directory.

The two sanitizers differ for a plain assertion failure, which is a failed doctest assertion with a complete summary and no sanitizer report. The `asan` job fails on it, unless `tools/sanitizer-expectations.txt` lists it. Each entry has four pipe-delimited fields: the CTest test, the exact doctest `TEST CASE`, the diagnostic text, and the reason. The `file:line` of an assertion is not a key, because it moves when lines above it change. The `tsan` job does not fail on a plain assertion failure. It writes a warning annotation and a table in the job summary. The native jobs and the two AddressSanitizer jobs run the same assertions, and an unlisted failure fails them. Thus a slow assertion under ThreadSanitizer stays visible and does not block a merge.

The `GPU suites` step passes `--require-gpu` with the job's part (`all`, `blueprint`, or `other`) to verify native Metal execution in each required GPU suite of that part. Each suite step of a job runs when the build succeeds, thus one run reports both CPU and GPU findings.

An absent report directory fails the job. Under ASan, the checker classifies only deliberate zero-page signals in `test_crash_guard.cpp` as expected crash-guard signals. Each unexpected report keeps its full stack trace and first Caliper frame in the job summary. `tools/sanitize-summary.py` also lists each distinct report with its first Caliper frame in the job summary.

Each shard attempts to upload its reports, logs, and JUnit files even if a test fails. A canceled run skips the upload. The artifacts are `sanitizer-linux-asan`, `sanitizer-linux-tsan`, `sanitizer-asan-all`, `sanitizer-tsan-main`, `sanitizer-tsan-blueprint`, and `sanitizer-tsan-stress`. On the Mac, an upload failure raises a warning and leaves the shard result unchanged because the checks already read the local files.

The nightly workflow calls Sanitizers with `stress: true` to run `tsan-stress`. [Sanitizers and Thread Safety](testing.md#sanitizers-and-thread-safety) gives the suites that it repeats.

The stress job runs one pass and one repeat. This gives the threads another chance to change order without a time budget. A failed pass or a report stops the job.

Before a merge, a contributor reviews the log, summary, and available artifacts of each red sanitizer job. [Test Rules](testing.md#test-rules) gives the rules for a sanitizer report.

To run a suite locally, pass the worktree, sanitizer, step, and machine configure arguments to `tools/sanitize.sh`. The configure arguments apply to each configure of the build folder:

```bash
tools/sanitize.sh "$PWD" asan build -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DCMAKE_OBJC_COMPILER_LAUNCHER=ccache -DCMAKE_OBJCXX_COMPILER_LAUNCHER=ccache
tools/sanitize.sh "$PWD" asan test-cpu
python3 tools/sanitize-summary.py cmake-build-asan/sanitizer-reports-test-cpu
```

## WGSL Library Workflow

`.github/workflows/wgsl.yml` builds the `caliper_wgsl` static library (`tools/shaders/caliper-wgsl`) for `macos-15` (`macos-arm64`) and `windows-latest` (`windows-x64`). Both platforms check pull requests, including drafts. Each matrix job runs `tools/shaders/caliper-wgsl/build_library.py --out wgsl-out --archive` and `cargo test --locked`. It then configures `cmake --preset release-notorch -DCALIPER_WITH_BUILDER=OFF` with `CALIPER_WGSL_LIBRARY` set to the archive and runs `caliper_wgsl_tests` (`ctest -L wgsl --no-tests=error`). Each job uploads its `.tar.gz` archive and `.sha256` checksum as artifacts.

On a manual `workflow_dispatch` from `main` with `publish` enabled, an Ubuntu job downloads both archives, writes `SHA256SUMS`, and publishes release `caliper-wgsl-<version>`. The job refuses to overwrite an existing release tag.

## Interpretability Workflow

`.github/workflows/interp.yml` runs offline CPU interpretability fixtures on `macos-15` and `windows-latest`. Each job allocates isolated directories (`CALIPER_DATA_DIR`, `TMPDIR`) and sets offline flags (`CALIPER_AGENT_OFFLINE=1`, `CALIPER_TEST_RUN=1`, `HF_HUB_OFFLINE=1`, `HF_DATASETS_OFFLINE=1`, `HF_HUB_DISABLE_TELEMETRY=1`, `TOKENIZERS_PARALLELISM=false`). Both platforms run on pull requests. The job installs the dependencies and test extra from `pyproject.toml`. It runs the following command.

```sh
python -m pytest -q -n auto --dist worksteal tests/commands/interp -m "not local_model and not gpu" --strict-markers
```

## Site Checks

The `site-build` action prepares the generated pages. Deploy Pages uses the same strict documentation build as Docs. A deployment requires the WebAssembly files for static replay and the default branch.

`.github/workflows/site.yml` checks the landing site in `site/` on pull requests and manual runs:

- The `site-build` action checks the index and generates the interfaces, offerings and examples before the link check.
- `python tools/check_site.py`: Fails when a site script does not parse with `node --check`, or when a page or module names a local file that does not exist. Links into `docs/` are left to the Docs workflow, because the deploy adds the docs site there.
- The `site` extra in `pyproject.toml` pins the Python driver for Chrome. The site unit tests check the list and example generators and their templates.
- `python tools/smoke_site.py`: Serves `site/`, opens the landing page in the Chrome of the runner image, scrolls through every section, and fails on an uncaught page error.

## Documentation Checks

`.github/workflows/docs.yml` validates documentation on pull requests and manual runs with dependencies pinned in `[project.optional-dependencies].docs` in `pyproject.toml`:

- `sternbild-docs check-headings`: Rejects headings that break declarative Title Case rules.
- `python tools/generate_mcp_reference.py --check`: Fails if `docs/reference/mcp-commands.md` drifts from `src/core/commands/command_table.json`.
- `python tools/generate_piece_reference.py --check`: Fails if `docs/reference/piece-format.md` drifts from piece headers, validator checks, or JSON Schema.
- `python tools/registry.py --check`: Fails if generated registry files or listed literal copies drift from `registry/`.
- `python tools/check_doc_references.py`: Fails on broken links or anchors, stale paths, unknown commands or Caliper CLI subcommands, or unknown Python symbols in `docs/`, `AGENTS.md`, `CONTRIBUTING.md`, and `README.md`.
- `python -m unittest tests/commands/tools/test_doc_generators.py tests/commands/tools/test_check_doc_references.py tests/commands/tools/test_registry.py tests/commands/tools/test_registry_demos.py tests/commands/tools/test_ctest_summary.py tests/commands/tools/test_sanitizer_expectations.py tests/commands/tools/test_sanitize_summary.py -v`: Runs generator, registry, and checker unit tests. Site checks the examples separately. The `docs-build` action checks headings and builds with the dependencies of this revision.
- `mkdocs build --strict`: Checks a strict build of the docs site, and generates [Packages and Dependencies](../reference/packages-and-dependencies.md) through `mkdocs-gen-files`.

## Caliper JS Tests

The module check requires a draw, a snapshot update and a pixel comparison for each texture and labeled points view. The browser jobs use the pinned Emscripten compiler. The pull request artifact lasts one day because only the concurrent native build needs it.

The Caliper JS Playwright tests run in two steps on a hosted macOS runner.

The first step runs the `swiftshader` project on the SwiftShader WebGPU software adapter, one test at a time. It runs only WebGPU drawing blueprints, including WebAssembly views, renderer selection, fallback, 3-D points, colormap shaders, linked selection, and pixel readback.

The second step runs the `canvas2d` project with WebGPU off on two workers across all blueprints. Protocol blueprints (`codec`, `controls`, and `e2e`) run here. Both browser projects apply the selected lane filter.

`web/playwright.config.ts` applies this split when `CI` is set. Locally, every project runs every blueprint, and `webgpu` runs on the local GPU. Failed runs upload Playwright HTML reports, screenshots, and traces in `browser-views-report`.

## Caches

**LibTorch.** `actions/cache` stores `~/.cache/caliper/libtorch` under a key with `LIBTORCH_VERSION` from `build.yml`. Both `LIBTORCH_VERSION` and `PYTORCH_VERSION` in `cmake/Dependencies.cmake` track the `libtorch` entry in `registry/versions.toml`, and `tools/registry.py` checks both copies.

**Dependency archives.** `.github/actions/source-cache` stores the folder in `CALIPER_SOURCE_CACHE_DIR` under a key per job with the hash of the three files that pin the archives. See Run Failures for what a cold cache does.

**Submodules.** `.github/actions/submodule-cache` stores `.git/modules` under a key with the hash of the pinned submodule commits and sets `CALIPER_KEEP_SUBMODULE_GIT=1`. Then `init-submodules.sh` keeps that folder, checks out each pinned commit from it, and fetches only a commit that it lacks. Jobs that use this action initialize all nine submodules. They share a key per platform and save only after success. The script ends with a line for each submodule that is not at its pinned commit.

**Compiled objects.** [sccache](https://github.com/mozilla/sccache) stores objects on the runner. The compiler, flags and preprocessed source determine which objects it can reuse. The action `.github/actions/compiler-cache` restores one archive for the `sccache` version, operating system, architecture, build configuration and commit. If the exact key is absent, the action looks for the latest archive that matches all fields except the commit.

Build, Linux, Sanitizers and the wheel job save the archive after the last compile step succeeds. A later test failure does not invalidate compiler outputs. An exact hit needs no save because GitHub Actions cannot replace an archive. Release reads the archive from `macos-package`.

The `macos` job saves the cache only if both presets succeed because they share one compiler archive.

The last compile step in the merge lane builds the Python modules on macOS and the starter project on Windows. The Windows step also runs the fixture test. The nightly lane skips these steps. Thus the save checks the parity build on macOS and the release build on Windows.

**Docs packages.** `.github/workflows/docs.yml` and `.github/workflows/pages.yml` use the `pip-cache` action with the documentation extra, Python version, platform and `pyproject.toml` hash. When the pinned docs packages do not change, the install step reads them from the cache.

**Cache scope.** The `main-cache` action selects a read-only restore outside trusted runs. The `native-sources` action calls the archive and submodule actions before configure and after success. Other branches can read caches from the default branch. Thus only trusted pushes and scheduled runs on `main` can save a compiler archive. Pull requests, merge groups and manual runs can only restore it.

**Size and eviction.** The cache inventory on December 21, 2026 used 10064 MiB of the 10 GiB allowance. Each sanitizer archive gets a budget of 1 GiB (10 percent) and each other compiler archive gets 512 MiB (5 percent). These shares leave room for dependency archives. The sizes of capped archives cannot establish the full working set. GitHub evicts old entries when the repository needs space.

**Cache invalidation causes:**

- A runner image update to MSVC, Xcode, or AppleClang invalidates all entries for that lane.
- A submodule bump invalidates objects of that dependency.
- A change to a widely included header invalidates every translation unit that includes it.
- A global compile flag change invalidates affected units.
- An `sccache` upgrade can invalidate all entries.

### `sccache` Statistics

Check two fields in the `sccache` summary:

- **Cache hits and misses:** A warm run produces mostly hits.
- **Non-cacheable compilations:** `sccache` reports each reason. Known cases include:
  - **MSVC PDB writes (`/Zi`):** Release builds emit none because CMP0141 limits debug flags to Debug and RelWithDebInfo.
  - **Precompiled headers:** Only `glslang` `MachineIndependent` uses them, so Windows sets `CMAKE_DISABLE_PRECOMPILE_HEADERS=ON`.
  - **CMake C++20 module scanning (`-interface`):** One uncached object per build.

## Run Failures

**Downloads.** Configure steps fetch unauthenticated sources from GitHub. Each one is a source archive with a SHA-256 hash in `cmake/Dependencies.cmake`:

- Release archives of `zlib`, `curl`, Vulkan-Headers, `volk`, and `glslang` on Windows.
- Archives of the tags of `tomlplusplus`, `doctest`, `nlohmann_json`, and `luau`.
- The Apache Arrow release source archive from the Apache archive server (`src/runtime/instrument_process/arrow.cmake`), checked with the SHA-512 that Apache publishes. It is 17.8 MB, vendors flatbuffers, and has no other download.
- The archive of the pinned commit of the Sternbild design token repository, for jobs that configure Caliper App, Caliper JS, the wheel, or the WGSL library.

The build jobs keep these archives in one folder for the whole job. The local action `.github/actions/source-cache` sets `CALIPER_SOURCE_CACHE_DIR` to that folder, and `caliper_declare_archive` in `cmake/Dependencies.cmake` downloads each archive into it once and gives `FetchContent` the local file. Each workflow and job has its own cache, because jobs fetch different archives and a cache key is written once. The action restores the newest cache of the job with the same pins at the start of the job, else the newest cache of the job. The key holds the job, the hash of `cmake/Dependencies.cmake`, `cmake/SternbildTokens.cmake` and `src/runtime/instrument_process/arrow.cmake`, and the run number. The action saves the source cache near the end of the job only if prior steps succeeded and the job added an archive.

After one run has saved the cache, a job downloads no dependency source. Every configure in the job unpacks the same archives, including the second build folder, the Python extensions, the WebAssembly build, and the wheel. On a cold cache, the first configure downloads the archives. If GitHub fails at that time, the job fails once. The next run downloads again until a run saves the cache. A cache that no job read for seven days is deleted by GitHub, and the next run is cold again.

`cmake/SternbildTokens.cmake` pins `STERNBILD_TOKENS_TAG` and `STERNBILD_TOKENS_COMMIT`, and `cmake/Dependencies.cmake` holds the hash of the archive of that commit. Set `FETCHCONTENT_SOURCE_DIR_STERNBILD_TOKENS` to a local checkout at the pinned commit for offline configures. A local build that sets no `CALIPER_SOURCE_CACHE_DIR` downloads into its own build folder, as before.

**Windows Test Hangs.** A missing DLL can open a loader dialog on the runner and block the test. Run the executable directly in Bash. Exit code `0xC0000135` indicates a missing DLL.

**Windows stack overflow termination in `caliper_tests`.** The crash guard must re-arm the thread guard page after a contained overflow (`_resetstkoflw` in `src/core/platform/crash_guard.cpp`), or a second overflow on the same thread ends the process.
