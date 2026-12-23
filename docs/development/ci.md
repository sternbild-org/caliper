# CI

Caliper uses GitHub Actions to check code, documentation and packages. The table lists each workflow and its main inputs. The workflow files give the full path filters.

## Workflows

| Workflow | File | Triggers | Scope |
|---|---|---|---|
| Build | `.github/workflows/build.yml` | Pull requests, merge groups, pushes to `main` outside docs-only paths, and manual runs | Builds and tests Caliper App, Caliper Py, builder, and Caliper SDK targets on macOS and Windows. The Mac work runs in [three jobs](#mac-jobs). The [Linux job](#linux-job) checks the CPU build. The [reach job](#reach-of-checks) joins the test inventories. After a merge, the [cache jobs](#runs-after-a-merge) build each kind and save the compiler archives. Nightly Tests calls the macOS and Windows jobs. |
| Sanitizers | `.github/workflows/sanitizers.yml` | Pull requests, merge groups, pushes to `main` outside docs-only paths, manual runs, and the nightly workflow | Runs `scope` on every pull request, skips native jobs for docs-only changes, and runs the suites of `asan` in two jobs and the suites of `tsan` in five jobs on `macos-15` ([Sanitizer Workflow](#sanitizer-workflow)). |
| Unused Code | `.github/workflows/unused.yml` | Pull requests, merge groups and pushes to `main` | Checks Python, Caliper JS and CMake target membership. |
| Identity | `.github/workflows/identity.yml` | Pull requests, merge groups and pushes to `main` | Checks commit identities, public output for contributor data and the use of retired words. |
| `Browser views` | `.github/workflows/web.yml` | Pull requests and pushes to `main` that change `sdk/js/`, `web/`, WebAssembly sources, or packaging scripts, plus merge groups, manual runs and Nightly Tests | Builds WebAssembly views for Caliper JS at pinned Emscripten, runs Playwright suites in Chromium, uploads `caliper-views`, and builds the wheel on `main` or manual runs. |
| Nightly Tests | `.github/workflows/nightly.yml` | Daily at 00:30 UTC and manual runs | Runs native tests with the `nightly` label on macOS and Windows, browser bounds, pixel parity, and packaged install on macOS, plus the TSan stress job. |
| Shaders | `.github/workflows/shaders.yml` | Pull requests and pushes to `main` that change `src/gpu/shaders/`, `src/compute/gfx/gfx.h`, `tools/shaders/` or the generator test, plus manual runs | Uses the hosted Ubuntu toolchain and pinned Naga, runs `tools/shaders/generate.py --check`, tests the generator, validates SPIR-V, and checks C++17 headers ([Graphics and Pieces](graphics-and-pieces.md#translator)). |
| Boundaries | `.github/workflows/boundaries.yml` | Pull requests, merge groups and pushes to `main` | Checks [source boundaries](#source-boundaries) in the checkout. |
| Layout | `.github/workflows/layout.yml` | Pull requests, merge groups and pushes to `main` | Checks layer folders and test locations in the checkout. |
| WGSL Library | `.github/workflows/wgsl.yml` | Pull requests and pushes to `main` that change `tools/shaders/caliper-wgsl/`, `cmake/CaliperWgsl.cmake`, `src/compute/programs/tests/`, or generated shaders, plus manual runs | Builds prebuilt `caliper_wgsl` archives on macOS and Windows, runs Rust and C tests, uploads archives, and publishes a release when requested on `main`. |
| Interpretability | `.github/workflows/interp.yml` | Pull requests and pushes to `main` that change `sdk/python/`, `tools/interp/`, `tests/commands/interp/`, library pieces, or `pyproject.toml`, plus manual runs | Runs offline CPU interpretability fixtures on `macos-15` and `windows-latest`. |
| Release | `.github/workflows/release.yml` | Tag pushes matching `v*` and manual runs | Builds `Caliper.app`, `Caliper-cpp-macos-arm64.tar.gz`, the Caliper Py wheel, WebAssembly views, `install.sh`, and `SHA256SUMS` on `macos-15`, runs `tests/install/acceptance_packaged_install.py`, and creates or updates a draft release. |
| Docs | `.github/workflows/docs.yml` | Pull requests that change `docs/`, reference sources, or doc scripts, plus manual runs. A site change also selects Docs for cross-site links. | Runs heading, generated-reference, stale-reference, unit-test, and strict MkDocs checks without publication. |
| Site | `.github/workflows/site.yml` | Pull requests that change `site/`, `examples/`, `registry/`, or the site check scripts, plus manual runs | Builds the examples page and opens the landing page in headless Chrome. |
| Deploy Pages | `.github/workflows/pages.yml` | Pushes to `main` that change `site/`, `docs/`, or embedded sources, plus manual runs | Requires the static replay module and the generated pages. On `main` it deploys `site/` and `build/wiki-site/` to GitHub Pages. |

A new revision cancels earlier checks of the same pull request. Independent manual and push runs keep separate results. Deploy Pages cancels a previous deployment when a new run starts. Release serializes uploads for each tag. Nightly Tests queues requests for the same ref.

## Workflow Selection and Merging

GitHub checks identity, layout, boundaries, unused code and native scope on every pull request. A reference page can change a boundary rule. Path filters select other workflows. A change to `site/` selects Site and Docs because links cross both sites.

All pull requests share the hosted runners. On a draft, Build, Sanitizers, Caliper JS, WGSL Library and Interpretability skip native jobs on macOS and Windows. The `linux` job of Build and Unused Code check each draft revision. When a draft becomes ready, the event `ready_for_review` starts the workflows on the same revision. The `linux` job then runs again, because the `reach` job compares the results of one run. A merge group checks the combined revision.

Build, Sanitizers, Unused Code and the Caliper JS workflow use the `native-scope` action. On a pull request and a merge group, the action applies a path check. On a push, it looks for the run of a merge group on the same commit, as [Runs After a Merge](#runs-after-a-merge) explains.

Each path check reads `tools/sanitizer_expectations.py` from the event base. Thus a proposed checker cannot select its own jobs. The checker compares the base with the checkout through `--check-pr-paths "$BASE_SHA" HEAD`. A failed Git comparison selects the native jobs. A missing base, a missing script or an invalid result fails the scope check. Only an explicit `native=false` result exempts a change.

The read-only `identity` job uses full history to check each commit between the event base and head. It applies the [identity rule](code-conventions.md#commits-and-pull-requests) to the original author and committer addresses without mailmap aliases. It rejects addresses outside its allow list.

The `identity` job runs `tools/registry.py --check-retired` before the site and documentation builds. The base is the pull request base, the merge group base or the commit before the push. The check compares the count for each word under rename at that base and in the checkout. A higher count or a missing base commit fails the check. [Naming](code-conventions.md#naming) in Code Conventions gives the rule.

The base revision supplies the documentation dependencies. The job rejects absolute contributor home paths in commit messages, tracked text, the built site and the built docs. It checks each path on the line. The job fails if it cannot read the range, build the pages or check the output.

The check accepts an exact placeholder anywhere in a sentence. A longer word can identify a different account. In macOS and Linux examples, whitespace ends the account word. A slash in a later word can belong to a relative path.

Windows profile names can contain spaces, and Windows accepts both slashes and backslashes. A profile path can thus look like a placeholder followed by a relative path. The check accepts this ambiguous case if the first word matches the placeholder exactly. It rejects other profile names even if they contain spaces.

A home path error gives the file name and path relative to the checkout or the specified output folder. For a commit message, the error gives the full commit ID. Line numbers start at one and include blank lines. The job omits the matched text and masks private path components. It escapes special characters in file names because the runner can read them as commands.

Branch protection on `main` requires the eight checks `macos`, `asan`, `tsan`, `windows`, `linux`, `identity`, `boundaries` and `layout`. GitHub counts a job that skips a documentation change as successful. It also counts a job that a draft skips as successful. Thus the required check `tsan` gets no result on a draft, and a pull request cannot merge before the checks of the ready revision end. The native checks fail if the scope check fails. A cancelled run has no result to combine. A pull request merges through the merge queue only after every other check that ran on it passes. Branch protection does not apply to administrators. [Commits and Pull Requests](code-conventions.md#commits-and-pull-requests) gives the merge rule.

## Runs After a Merge

The merge queue moves `main` to the head commit of a merge group. Thus the pushed commit is the commit that the merge group tested. The last 60 pushes to `main` up to December 22, 2026 came from the queue, and each had a successful merge group run of Build on the same commit.

On a push, the `native-scope` action asks GitHub for the merge group run of the same workflow on the pushed commit. If that run passed or is still active, the test jobs do not run again. The queue merges when the required checks pass, thus a job outside the required checks can still be active. It reports its result on the same commit.

A push that did not come from the queue has no such run, and it runs the full merge lane. This also applies if the merge group run failed or was canceled, or if the query fails.

The cache jobs run after each merge. Each one builds one kind and saves its archives for later runs:

| Job | Workflow | Build Kind |
|---|---|---|
| `cache-release` | Build | The release preset on macOS, the Python modules and the test targets that the preset leaves out |
| `cache-debug` | Build | The debug preset on macOS |
| `cache-windows` | Build | The release preset on Windows |
| `cache-linux` | Build | The targets of the `linux` job |
| `cache-asan`, `cache-tsan` | Sanitizers | The two sanitizer builds on macOS |

A failed cache job shows that `main` does not build, although its merge group did. A manual run of Build or Sanitizers also runs the cache jobs and saves nothing. Use it to check a change to them on a branch.

The job `old-caches` runs after the cache jobs of each workflow. It keeps the newest archive of each kind on `main` and deletes the older ones, because a restore takes the newest one. The kind is the part of the key before the commit or the hash of the inputs. A manual run only lists what the job would delete. The archives of CodeQL stay, because CodeQL manages them.

After a merge, `Browser views` builds the module for the artifact `caliper-views` and builds the wheel, but it leaves out its tests. The scheduled run of Nightly Tests keeps its full set of tests.

## Layout Checks

The Layout workflow checks all tracked paths because a test can occur in any folder. A documentation change can also change the [Layers](system-architecture.md#layers) table. The workflow uses the merge checkout for pull requests and merge groups. Run the same commands from the repository root.

```sh
python3 -m unittest tests/commands/tools/test_check_layout.py -v
python3 tools/check_layout.py layers
python3 tools/check_layout.py tests
```

The first layout check reports each missing or extra layer folder under `src/`. It needs the tracked table in System Architecture. The second check applies [Test Structure](testing.md#test-structure) to the test files. An empty test inventory fails the comparison.

## Lane Workflows

[Test Lanes](testing.md#test-lanes) in Testing gives what the merge lane and the nightly lane run. Pull requests, merge groups and [pushes that did not come from the merge queue](#runs-after-a-merge) use the merge lane. The nightly workflow, which runs daily at 00:30 UTC and by hand (`workflow_dispatch`), calls the same native and browser workflows with `nightly: true`, and Sanitizers with `stress: true`. Thus both lanes use the same platforms, build options, and dependencies. The nightly workflow selects the nightly tests and the packaged install job.

[Time Limits](#time-limits) gives the rule for the time limits of jobs and steps.

Hosted macOS runners can expose Metal without PyTorch MPS. An acceptance suite can skip if the required device is unavailable. The native test jobs and the sanitizer jobs collect JUnit files for `tools/ctest_summary.py`. The script writes the passed, failed, and `NOT RUN ON THIS RUNNER` table to the CI log and the job summary. It lists each skipped test with its reason and emits one `notice` annotation with those names and reasons. A skipped test never counts as passed there, because the `ctest` line counts skipped tests as passed.

The [local real-model gate](testing.md#local-real-model-gate) of Testing runs outside hosted CI, and Testing gives its rules.

[GitHub schedule events](https://docs.github.com/en/actions/reference/workflows-and-actions/events-that-trigger-workflows#schedule) can face delays or cancellation under high load at the start of an hour. The nightly run uses the midpoint of the first UTC hour.

A scheduled run skips the three lanes only when its revision and the default branch match the last successful scheduled revision. A manual request always selects the tests. The report uses the last result of each job across attempts.

The nightly `macos-python` job uploads parity metrics. On failure it also uploads the available captures. On the default branch, the report job creates or updates a nightly issue for the run date. An owner must inspect each nightly failure before the next merge.

## Reach of Checks

Open the summary of the Build workflow for a native pull request. The `reach` job publishes a table of presets and tests. Each row names the job, lane or [local gate](testing.md#local-test-selection) that selects the item. A lane in this table identifies a selection. The job log gives the result of a run.

The jobs `macos-native`, `macos-python`, `windows` and `linux` each run `tools/check_reach.py record` with their build folder. Each job saves the CTest registrations, compilation units and JUnit results for the same revision. CTest supplies the executable paths, including targets that a Python driver starts. The two Mac jobs register the same tests, and the report joins their results. The `macos-python` job also reads the preset inheritance and the commands in the workflows. It asks pytest, unittest and Playwright to collect the tests. The browser check applies the workspace, project and tag filters of each lane.

Download the four `inventory-*` artifacts into one folder to repeat the check. Run `python tools/check_reach.py report FOLDER` at the same revision. The report checks the inventory against tracked test sources and CMake registrations. It fails if a preset or test has no job or local gate. A missing software dependency fails the native job. A hardware skip gives a local GPU row and no hosted pass.

## Time Limits

A workflow sets no time limit on a job or step. CTest entries use `TIMEOUT 0`. A test waits for its completion event. Runner load and cache state affect duration and cannot prove failure.

The hosted service and the merge queue each impose a limit of 360 minutes. A tool that measures performance can specify a sample duration. Sample duration does not determine success or failure.

A person or an agent can cancel a run whose log shows no progress. A cancellation is a decision with that evidence, and the test that did not end is a defect with its own pull request, as [Limits, Behaviors and Permissions](code-conventions.md#limits-behaviors-and-permissions) states.

## Platforms

| Platform | Runner | LibTorch | Graphics and GPU | Builder |
|---|---|---|---|---|
| macOS | `macos-15` (Apple Silicon) | Prebuilt `arm64` archive | Metal backend. MPS cases also need PyTorch MPS. | Enabled (`CALIPER_WITH_BUILDER=ON`) with C++ and Python suites |
| Windows | `windows-latest` (MSVC) | Prebuilt CPU archive | Vulkan through `volk` with fetched `Vulkan-Headers`, and `glslang` in-tree. `USE_CUDA` turns off without a toolkit | Disabled by default (`CALIPER_WITH_BUILDER=OFF`) |

On macOS, `tools/check_macos_min.py` fails unless `caliper`, `caliper-viewer`, `libcaliper_cpp.dylib`, `libcaliper_producer.dylib`, `libcaliper_embed.dylib`, and binaries built with Caliper SDK target macOS 14.0. The `Browser views` wheel job checks the wheel platform tag and bundled binaries in the same way. On Windows, `tests/CMakeLists.txt` copies LibTorch DLLs beside test binaries because Windows has no rpath.

The jobs `macos-native` and `windows` in `.github/workflows/build.yml` use these core steps. The external SDK probes run only in the merge lane.

1. Check out the repository and run `./init-submodules.sh`, which clears `third_party/` and build directories before submodule setup.
2. Restore the shared LibTorch cache at `~/.cache/caliper/libtorch` and initialize `sccache`.
3. Configure with `cmake --preset release`, `sccache` launchers, and external probe directories (`CALIPER_SDK_PROBE_DIR`, `CALIPER_EMBED_PROBE_DIR`, `CALIPER_CPP_PROBE_DIR`).
4. Build with `cmake --build --preset release --parallel`. The core build compiles no instruments.
5. Run CTest with `-LE '^(nightly|manual)$'` for the merge lane or `-L '^nightly$'` for the nightly lane. The nightly pixel comparison step runs the dashboard and UI parity entries separately.
6. Upload `Testing/Temporary/LastTest.log` on failure.
7. In the merge lane, run the `sdk-instruments` action. It installs Caliper SDK and builds `examples/hello_world`. If the SDK includes LibTorch and the MNIST project exists, it also builds `examples/mnist`. The same script uses `caliper new demo-starter` and checks the new instrument against the installed SDK. The job requires its fixture test.

Windows and macOS test the same merge commit.

Hosted runners do not guarantee a GPU. GPU suites (`gfx`, `embed`, `torch`, `live`) exit with code 77 and report as skipped without a Metal or Vulkan device. On Windows, Caliper has no fallback renderer, so `caliper_gfx_tests`, drawing cases of `caliper_embed_tests`, `caliper_cli_shot_temp`, `caliper_cli_shot_data_dir`, and the offscreen run of `caliper_embed_install` skip with explicit reasons. The refusal suites (`caliper_cli_app_no_renderer`, `caliper_cli_shot_no_renderer`, `caliper_cli_app_renderer_gl`, `caliper_cli_shot_renderer_gl`, and `embed/refusal`) need no GPU and pass on both lanes. Set `CALIPER_REQUIRE_GPU=1` on a dedicated GPU lane to make skips fail.

To reproduce a lane locally, run the same configure, build, and test commands. [Setup and Build](setup-and-build.md) covers prerequisites and toolchains.

## Mac Jobs

Three jobs divide the Mac work of Build. Each job restores the archives and builds what it tests, because no job reads a result of another one. Thus the slowest job sets the time of the Mac work.

| Job | Work |
|---|---|
| `macos-native` | The release build, the CTest run, the minimum macOS version of the binaries, and the external projects against the installed Caliper SDK |
| `macos-python` | The release build, the agent suites, the Python modules and their suites, the acceptance suites, and the browser comparisons with Caliper App |
| `macos-debug` | The build of the `debug` preset, without a test |

The required check `macos` reports the three results. It fails when a job fails or gives no result, unless the scope check skipped all three.

The `macos-debug` job exists because the default Arrow configuration treats warnings as errors in Debug. Caliper sets `BUILD_WARNING_LEVEL=PRODUCTION` only when CMake configures Arrow.

The `macos-python` job does this work in the merge lane:

- Creates a Python 3.12 environment with `torch==2.15.0`, `torchvision`, interpretability packages (`transformers`, `transformer-lens`, `sae-lens`, `nnsight`, `circuit-tracer`), the `test` and `examples` extras in `pyproject.toml`, and `caliper._netio` (`tools/build_netio.py`). Configure passes this interpreter as `CALIPER_ACCEPTANCE_PYTHON` and `CALIPER_BUILDER_TEST_PYTHON`.
- Uses the preset setting `CALIPER_WGSL_FROM_SOURCE=ON` to compile the runtime WGSL library with Cargo.
- Builds `_producer`, `_native`, and `_live` in `cmake-build-python` against `libcaliper_wgsl.a` and copies them into `sdk/python/caliper/`.
- Runs `builder_agent_py` in its own CTest step. A skip fails the step.
- Runs the individual acceptance suites for MNIST and programmable graphics. Each Metal or PyTorch MPS skip emits a CI log notice, and any other prerequisite skip fails the step.
- Runs the CPU tests in `sdk/python/tests/` with strict markers. Both selections exclude `gpu`, `window`, `notebook` and `timing`. The job runs cases without `serial` through pytest-xdist and then runs `serial` cases separately.
- Checks the canonical MNIST example with `python -m caliper.examples.mnist --mode none --steps 20`.
- Runs `tests/commands/interp/test_native_capability.py` and `tests/commands/interp/test_command_sidecar.py` against `caliper-interpret-command-host` and Caliper MCP (`caliper-mcp`).

On a pull request, `Browser Fixtures and Module` can use the three Release WebAssembly files from `Browser views`. Build selects the artifact for the exact merge commit, runner OS, architecture and Emscripten version. It verifies the files and their checksums. If the files are unavailable or invalid, Build uses the pinned Emscripten version to build them. The `acceptance` action runs `caliper_dashboard_viewer_acceptance`, `caliper_browser_session_acceptance` and `caliper_browser_run_again_acceptance` by name. It runs after the build, Python modules and browser fixtures succeed. The same action checks the other native suites after the Python modules build. It reuses the test Python, MNIST cache, web packages, and headless Chromium. The preceding staging step copies the WebAssembly files from the fixture output folder into `sdk/python/caliper/_web/`.

The [Viewer test](testing.md#dashboard-viewer-acceptance) and [Browser Session Acceptance](testing.md#browser-session-acceptance) run the MNIST example on PyTorch MPS. The CTest run of `macos-native` excludes both entries. The step emits a `notice` when the runner lacks Metal or PyTorch MPS. `CTest summary` lists each skipped test and its reason in the CI log and job summary. For either test, a non-GPU prerequisite skip, absent test, or nonzero CTest exit fails the step. Set `CALIPER_REQUIRE_GPU=1` on a GPU machine to fail a skip.

The nightly `macos-package` job and Release use the same Apple Silicon runner and installer check. The read-only build supplies the tested assets to a separate upload job. Only that job can update a draft. It refuses to change a published release. The `package-macos` action packages `Caliper.app`, `Caliper-cpp-macos-arm64.tar.gz`, the wheel, and `install.sh` with `tools/package_macos.py`, then runs the clean-prefix packaged acceptance check (`tests/install/acceptance_packaged_install.py`).

## Linux Job

The Build workflow builds Caliper on GitHub's hosted Linux aarch64 runner (`ubuntu-24.04-arm`). Outside the nightly lane, `linux` configures the `release-notorch` preset, builds the app `caliper` and five test binaries, and runs the Linux CPU gate tests. These tests cover the command-line parser and metrics cases, the builder subprocess cases, the Caliper C++ wire fixtures, the controls test, the secret service and the command-line error cases. The hosted runner has no GPU, and thus the CUDA and Vulkan tests stay in the Spark gate on the GB10.

## Sanitizer Workflow

The Sanitizers workflow runs on native changes, merge groups, manual requests and pushes to `main` outside documentation paths. A draft runs only `scope`. The `asan` jobs run AddressSanitizer and UndefinedBehaviorSanitizer. The standalone UI tests link the session library for the virtual pointer checks on `RunControl`.

Each job builds one sanitizer from the compiler cache and runs one part of its suites:

| Job | Step of `tools/sanitize.sh` | Suites |
|---|---|---|
| `asan-cpu` | `test-cpu` | The suites without a GPU label |
| `asan-gpu` | `test-gpu` | The suites with a GPU label |
| `tsan-cpu-builder` | `test-cpu-builder` | The CPU suites with the label `builder` |
| `tsan-cpu-other` | `test-cpu-other` | The other CPU suites |
| `tsan-gpu-exemplars` | `test-gpu-exemplars` | The exemplars suite of Blueprint Runtime |
| `tsan-gpu-blueprint` | `test-gpu-blueprint` | The other suites with the label `blueprint_runtime` |
| `tsan-gpu-other` | `test-gpu-other` | The GPU suites without the label `blueprint_runtime` |

A part of a sanitizer can cost more time than its build. In four merge groups of December 22, 2026, the ThreadSanitizer build took 3 to 9 minutes. The CPU suites then took 25 to 28 minutes, and the suites with the label `blueprint_runtime` took 26 to 30 minutes. Thus two jobs divide each of the two sets. The two selections of a set are complements, and a new suite enters exactly one of them.

The required checks `asan` and `tsan` report the jobs of their sanitizer. Each one fails when a job fails or gives no result, unless the scope check skipped the jobs.

`tools/sanitize.sh` selects suites by label, and the exemplars suite by its name. It uses one worker per CPU unless `CMAKE_BUILD_PARALLEL_LEVEL` specifies a lower limit.

[Sanitizers and Thread Safety](testing.md#sanitizers-and-thread-safety) gives what `tools/sanitizer-suppressions/` can suppress. The `evidence/` folder of `tools/sanitizer-suppressions/` holds programs that reproduce the two causes of a false ThreadSanitizer report on macOS without Caliper.

ThreadSanitizer on macOS can report a data race between two accesses to different allocations. The runtime can keep the access history of a freed heap block, and of the `errno` of an ended thread. Memory that the system maps at the same address later inherits that history, for example the contents of a new `MTLBuffer`. Such a report shows two unrelated stacks and no `Location is heap block` line. `tools/sanitizer-suppressions/tsan.txt` suppresses these reports with `race_top` entries that name a DuckDB function as the top frame of one access. Each of these entries cites its CI reports and states what it can hide.

Each native job fails on a sanitizer finding. Any UBSan, TSan, or unexpected ASan report from Caliper or third-party code fails the job, even when `ctest` exits zero. A crash of a test process, an abort, a timeout, an unknown exception, truncated output, or an incomplete doctest summary also fails the job. So do a test that fails to start, a JUnit file in which every test skipped, and a `ctest` exit status that the failed tests do not explain. After each suite, the workflow passes `--ctest-exit-code` and `--reports-dir` to `tools/sanitizer_expectations.py`. The script applies the rule to the JUnit file and the report directory.

The two sanitizers differ for a plain assertion failure, which is a failed doctest assertion with a complete summary and no sanitizer report. The `asan` jobs fail on it, unless `tools/sanitizer-expectations.txt` lists it. Each entry has four pipe-delimited fields: the CTest test, the exact doctest `TEST CASE`, the diagnostic text, and the reason. The `file:line` of an assertion is not a key, because it moves when lines above it change. In the merge lane, a plain assertion failure alone does not fail a TSan job. The job writes a warning annotation and a table in the job summary. The `macos` and `asan` checks run the same assertions, and an unlisted failure fails them. Thus a slow assertion under ThreadSanitizer stays visible and does not block a merge.

A GPU job passes `--require-gpu` with its part (`all`, `blueprint`, `exemplars` or `other`) to verify native Metal execution in each required GPU suite of that part. A failure in one job does not stop the other jobs, thus one run reports the findings of each part.

An absent report directory fails the job. Under ASan, the checker classifies only deliberate zero-page signals in `test_crash_guard.cpp` as expected crash-guard signals. Each unexpected report keeps its full stack trace and first Caliper frame in the job summary. `tools/sanitize-summary.py` also lists each distinct report with its first Caliper frame in the job summary.

Each job attempts to upload its reports, logs, and JUnit files even if a test fails. A canceled run skips the upload. The name of an artifact is `sanitizer-` and the name of its job, for example `sanitizer-asan-cpu`. An upload failure raises a warning and leaves the job result unchanged because the checks already read the local files.

The nightly workflow calls Sanitizers with `stress: true` to run `tsan-stress`. [Sanitizers and Thread Safety](testing.md#sanitizers-and-thread-safety) gives the suites that it repeats.

A manual run with `stress` also selects only the stress job after scope. The stress job runs one pass and one repeat. This gives the threads another chance to change order without a time budget. A failed pass or a report stops the job.

Before a merge, a contributor reviews the log, summary, and available artifacts of each red sanitizer job. [Test Rules](testing.md#test-rules) gives the rules for a sanitizer report.

To run a suite locally, pass the worktree, sanitizer, step, and machine configure arguments to `tools/sanitize.sh`. The configure arguments apply to each configure of the build folder:

```bash
tools/sanitize.sh "$PWD" asan build -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DCMAKE_OBJC_COMPILER_LAUNCHER=ccache -DCMAKE_OBJCXX_COMPILER_LAUNCHER=ccache
tools/sanitize.sh "$PWD" asan test-cpu
python3 tools/sanitize-summary.py cmake-build-asan/sanitizer-reports-test-cpu
```

## WGSL Library Workflow

`.github/workflows/wgsl.yml` builds the `caliper_wgsl` static library (`tools/shaders/caliper-wgsl`) for `macos-15` (`macos-arm64`) and `windows-latest` (`windows-x64`). Both platforms check each pull request that is ready for review. Each matrix job runs `tools/shaders/caliper-wgsl/build_library.py --out wgsl-out --archive` and `cargo test --locked`. It then configures `cmake --preset release-notorch -DCALIPER_WITH_BUILDER=OFF` with `CALIPER_WGSL_LIBRARY` set to the archive and runs `caliper_wgsl_tests` (`ctest -L wgsl --no-tests=error`). Each job uploads its `.tar.gz` archive and `.sha256` checksum as artifacts.

On a manual `workflow_dispatch` from `main` with `publish` enabled, an Ubuntu job downloads both archives, writes `SHA256SUMS`, and publishes release `caliper-wgsl-<version>`. The job refuses to overwrite an existing release tag.

## Interpretability Workflow

`.github/workflows/interp.yml` runs offline CPU interpretability fixtures on `macos-15` and `windows-latest`. Each job allocates isolated directories (`CALIPER_DATA_DIR`, `TMPDIR`) and sets offline flags (`CALIPER_AGENT_OFFLINE=1`, `CALIPER_TEST_RUN=1`, `HF_HUB_OFFLINE=1`, `HF_DATASETS_OFFLINE=1`, `HF_HUB_DISABLE_TELEMETRY=1`, `TOKENIZERS_PARALLELISM=false`). Both platforms run on each pull request that is ready for review. The job installs the dependencies and test extra from `pyproject.toml`. It runs the following command.

```sh
python -m pytest -q -n auto --dist worksteal tests/commands/interp -m "not local_model and not gpu" --strict-markers
```

## Unused Code

The [unused code rule](code-conventions.md#file-shape-unused-code-and-repeated-code) applies to source files and tests.
Each `sources` job uses `native-sources` and reads the CMake File API after configuration with `release-notorch`. The macOS job also configures the separate WebAssembly project with the shared Emscripten action. The `membership` job combines the four lists because each build selects different platform files.

The Linux configuration includes the CUDA tests. Windows enables the builder to include its child process code. These jobs need no GPU because they inspect target membership without a build.

The `unused-scope` job uses the scope checker of [Workflow Selection and Merging](#workflow-selection-and-merging) for pull requests, merge groups and pushes to `main`.
A docs-only change skips the `sources` and `membership` jobs, and thus it uses no macOS or Windows runner.
The `unused` job runs Vulture and Knip for every change because the documentation folders also contain Python files.

Each native translation unit under `src/` must belong to a target.
Headers can belong to a target directly, through a compile definition or through includes from a target source.
An isolated group of headers fails the check even if the headers include each other.
The device target names the CUDA source because the Windows build embeds its precompiled PTX.

Vulture checks tracked Python files for unused imports and unreachable code.
The check selects these two categories because a callback or a test fixture can require an argument that the function never reads.
CI does not identify unused Python functions.
Maintainers compare coverage reports from macOS and Linux, then check callers, public interfaces and callbacks by hand before they remove a function.

Knip reads the root workspace and both packages.
It starts at the Caliper JS bundles, the Caliper Web pages and the tests of both packages.
The shell expands the Node test patterns for esbuild. Knip reads the same patterns as entry points because they are not module names.
Caliper Web copies the bundles of `@caliper/view` in `web/build.mjs`. Knip cannot see this dependency in an import.
The workflows also load the Playwright reporter by name.
The registry generates a complete set of constants for each language.
Knip checks whether the web code reaches each generated module. Each client uses only part of the common vocabulary.
The device table in `sdk/js/devices.gen.ts` has no web reader.
[Device Adapter Follow-Ups](https://github.com/sternbild-org/caliper/pull/100) changes its generator and reference tables.
Remove the file exception when the device work removes the TypeScript output or adds a web reader.

## Site Checks

The `site-build` action prepares the generated pages. Deploy Pages uses the same strict documentation build as Docs. A deployment requires the WebAssembly files for static replay and the default branch.

`.github/workflows/site.yml` checks the landing site in `site/` on pull requests and manual runs:

- The `site-build` action checks the index and generates the interfaces, offerings and examples before the browser check.
- The `site` extra in `pyproject.toml` pins the Python driver for Chrome.
- `python tools/smoke_site.py`: Serves `site/`, opens the landing page in the Chrome of the runner image, scrolls through every section, and fails on an uncaught page error.

## Source Boundaries

The `boundaries` job checks the [layer rules](system-architecture.md#layers) on each pull request, merge group and push to `main`.
It checks the proposed tree because two changes can introduce a violation together.
Run the commands from the repository root in a Python environment.

| Check | Setup | Command |
|---|---|---|
| C and C++ includes | `sh tools/boundaries/includes/install.sh` | `python -m tools.boundaries.check includes` |
| Caliper Py imports | `python -m pip install -r tools/boundaries/python/requirements.txt` | `python -m tools.boundaries.check python` |
| Caliper JS imports | `npm ci --prefix tools/boundaries/web --ignore-scripts` | `python -m tools.boundaries.check web` |
| Platform conditions | Python standard library | `python -m tools.boundaries.check platform` |

The installer downloads `buildtools/checkdeps` from `chromium.googlesource.com` only when it has no local copy.
The cache key uses the hash of `install.sh` because the script specifies the Chromium tag and checksum.
After a push to `main`, the job saves the unpacked Python files in the cache for pull requests and merge groups.
The installer verifies the checksum on every run, even when the cache supplies the files.

Chromium `checkdeps` checks each include against the `DEPS` rules.
The check compares the rules with the layer tables, [Module Dependencies](system-architecture.md#module-dependencies) and the [public interface](system-architecture.md#layers) of each module.
When a layer permits only that interface, the check rejects headers outside the CMake property `PUBLIC_HEADER`.
Each module inherits its layer rules. Its own file blocks includes of the modules that use it.
Use `python -m tools.boundaries.includes.deps` to generate these files after a change to the source of the rules.

Import Linter checks [Caliper Py imports](code-conventions.md#file-placement-and-includes).
Each violation fails the check because the base package must work without the optional dependencies.

The ESLint rule `import/no-restricted-paths` checks [TypeScript imports](code-conventions.md#file-placement-and-includes) across the entire Caliper JS package.
The linter has a separate lock file because the parser needs TypeScript 5 and the web build uses TypeScript 7.
The import plugin supports ESLint through version 9.

The [platform check](system-architecture.md#architecture-properties) examines preprocessor conditions in native sources and tests.
It counts each directive once, even when a condition spans lines or names more than one platform.
An OS suffix on a file name gives no exemption because shared folders must stay independent of the OS.

Every include and import must pass, and those checks have no exceptions.
The platform check rejects a condition that the base does not have, because [Enforced Boundaries](../roadmap/plan.md#enforced-boundaries) still removes the present ones.
It counts the uses of the text of each condition at the base commit and in the tree, and it fails when a count rises.
The path is not part of the count, thus a move, a split or a removal passes with no other edit.
The message names each new condition and the files that gained a use.
The base is the event base in CI and the merge base with `origin/main` locally, and `--base <commit>` selects another one.
`--list` shows the files that still hold conditions.
Run `python -m unittest tests/commands/tools/test_boundaries.py` for the isolated cases.

## Documentation Checks

Docs and Deploy Pages run `python tools/check_site.py` after both builds. The check resolves local links against the Pages project prefix. It checks files, directory indexes, fragments, stylesheets and script imports. It also checks JavaScript syntax with Node. The check makes no request to other sites.

`.github/workflows/docs.yml` validates documentation on pull requests and manual runs with dependencies pinned in `[project.optional-dependencies].docs` in `pyproject.toml`:

- `sternbild-docs check-headings`: Rejects headings that break declarative Title Case rules.
- `python tools/generate_mcp_reference.py --check`: Fails if `docs/reference/mcp-commands.md` drifts from `src/core/commands/command_table.json`.
- `python tools/generate_piece_reference.py --check`: Fails if `docs/reference/piece-format.md` drifts from piece headers, validator checks, or JSON Schema.
- `python tools/registry.py --check`: Fails if generated registry files or listed literal copies drift from `registry/`.
- `python tools/check_api_reference.py` checks that each public symbol has a reference page.
- `python tools/check_doc_references.py`: Fails on broken links or anchors, stale paths, unknown commands or Caliper CLI subcommands, or unknown Python symbols in `docs/`, `AGENTS.md`, `CONTRIBUTING.md`, and `README.md`.
- `python -m unittest -v` runs the files in `tests/commands/tools/`. They include the site generators, reference coverage and shared colors. Boundaries runs `test_boundaries.py`, because that file needs the linters.
- `mkdocs build --strict`: Checks a strict build of the docs site, and generates [Packages and Dependencies](../reference/packages-and-dependencies.md) through `mkdocs-gen-files`.

The jobs check result counts from CTest, doctest, Cargo, unittest, pytest and Playwright. The CTest summary rejects missing results, zero doctest cases and a set of results with no executed test. The acceptance action reports each permitted hardware skip separately.

## Caliper JS Tests

Outside the nightly lane, the module check requires a draw, a snapshot update and a pixel comparison for each texture and labeled points view. The browser jobs use the pinned Emscripten compiler. The optional handoff to Build lasts one day because only the concurrent native build needs it.

The browser job checks the types and runs the Node tests of Caliper JS and Caliper Web separately.

These checks also cover independent mounts and access from another origin. The Playwright tests run in two steps on a hosted macOS runner without a GPU.

The first step runs the `swiftshader` project on the SwiftShader WebGPU software adapter, one test at a time. It excludes the `codec`, `controls` and `e2e` specifications in CI. The other specifications cover WebAssembly views, renderer selection, fallback, 3-D points, colormap shaders, linked selection and pixel readback.

The second step runs the `canvas2d` project with WebGPU off and two workers. It includes the protocol tests. Both projects apply the selected lane filter. The job also checks the committed bundles and runs the Python asset and WebAssembly script tests.

`tests/support/browser/playwright.ts` applies this split when `CI` is set. Outside CI the SwiftShader exclusions do not apply. The `webgpu` project uses the local GPU. The nightly `macos-python` job selects it for the WebAssembly memory test. The `audio` project selects only the audio specification. Failed runs upload Playwright HTML reports, screenshots, and traces in `browser-views-report`.

## Caches

**LibTorch.** `actions/cache` stores `~/.cache/caliper/libtorch` under a key with `LIBTORCH_VERSION` from `build.yml`. Both `LIBTORCH_VERSION` and `PYTORCH_VERSION` in `cmake/Dependencies.cmake` track the `libtorch` entry in `registry/versions.toml`, and `tools/registry.py` checks both copies.

**Dependency archives.** `.github/actions/source-cache` stores the folder in `CALIPER_SOURCE_CACHE_DIR` under a key per system with the hash of the three files that pin the archives. [Run Failures](#run-failures) states when a job downloads an archive in spite of the cache.

**Submodules.** `.github/actions/submodule-cache` stores `.git/modules` under a key with the hash of the pinned submodule commits and sets `CALIPER_KEEP_SUBMODULE_GIT=1`. Then `init-submodules.sh` keeps that folder, checks out each pinned commit from it, and fetches only a commit that it lacks. Jobs that use this action initialize all nine submodules. All systems share one archive for each set of pins, because Git stores the same objects on each system. A Windows job cannot save the archive. Git on Windows records in each repository that the system has no symbolic links, and DuckDB contains some. Only successful jobs on trusted refs can save the cache. The script ends with a line for each submodule that is not at its pinned commit.

**Compiled objects.** [sccache](https://github.com/mozilla/sccache) stores objects on the runner. The compiler, flags and preprocessed source determine which objects it can reuse. The action `.github/actions/compiler-cache` restores one archive for the `sccache` version, operating system, architecture, build kind and commit. If the exact key is absent, the action looks for the latest archive that matches all fields except the commit. Jobs that compile with the same flags name the same kind, thus they share one archive.

The action turns the direct mode of `sccache` off. That mode skips the preprocessor and compares only the headers that an earlier compile read. A later commit can add a header that comes first on the include path or that `__has_include` finds. Direct mode then returns the old object. A test of version 0.19.0 on December 22, 2026 gave this wrong result, and the same test without direct mode gave the correct object. A merge depends on these builds, thus the time of the preprocessor is the cost of a correct object.

The action `.github/actions/save-compiler-cache` first removes each object that the build did not use. `sccache` sets the time of an object on each use, thus an object from before the restore is old. Without this step, an archive keeps the objects of old commits until it reaches the limit of `sccache`. The step prints the count and the size of the objects of one build.

At its limit, `sccache` removes the object with the oldest use. If the restored archive almost fills the limit, a new object can remove one that the same build needs later. The compile of that object then removes another one. A test of version 0.19.0 on December 22, 2026 added one file to a build of ten files. With a full limit, the build had no hit. With twice the limit, it had ten hits. Thus the limit is 4 GiB, which holds the restored objects and a full set of new ones.

The [cache jobs](#runs-after-a-merge) request a save after the last compile step. The wheel job and the package action do the same for their own kinds. A job that runs tests saves no compiler archive. An exact hit needs no save because GitHub Actions cannot replace an archive. Release reads the archive from `macos-package`.

The release build and the debug build of macOS each have an archive, because their compile flags differ and they share no object. The jobs `macos-native` and `macos-python` restore the release archive. The external projects of the `sdk-instruments` action are in no archive, because only the test jobs compile them.

**Docs packages.** `.github/workflows/docs.yml` and `.github/workflows/pages.yml` use the `pip-cache` action with the documentation extra, Python version, platform and `pyproject.toml` hash. When the pinned docs packages do not change, the install step reads them from the cache.

**Cache scope.** The `main-cache` action selects a read-only restore outside trusted runs. The `native-sources` action calls the archive and submodule actions before configure. The `cache-release` job calls it again after its builds to save both archives. The jobs `cache-windows` and `cache-linux` save the dependency archives of their systems. Other branches can read caches from the default branch. Thus only trusted pushes and scheduled runs on `main` can save a compiler archive. Pull requests, merge groups and manual runs can only restore it.

**Size and eviction.** The repository can keep 20 GB of caches. GitHub evicts the entries with the oldest use when the caches exceed this limit, and it removes an archive that no job read for seven days. On December 22, 2026, the caches used 16802 MiB, because the store had the archives of up to three commits for each kind. The `old-caches` job keeps one archive of each kind.

The table gives the size of one full generation. The sizes are measurements of the same day, except for two estimates. The store had no WGSL compiler archive of the debug build and no dependency archive for Windows. Their sizes come from the archives of the other build kinds and systems. The first push to `main` that saves these two archives gives the measured values. The objects of the compiler archives are the objects that one build uses.

| Archives | Size in MiB |
|---|---|
| Submodules | 1177 |
| Compiled objects of the macOS debug build | 1019 |
| Compiled objects of the ASan build | 869 |
| Compiled objects of the TSan build | 389 |
| Compiled objects of the Windows build | 145 |
| Compiled objects of the macOS release build | 112 |
| Compiled objects of the Linux build | 66 |
| Compiled objects of the wheel | 33 |
| Python packages of `pip` and `uv` | 1027 |
| Emscripten | 490 |
| LibTorch for macOS and Windows | 194 |
| WGSL compiler for the release, ASan and TSan builds | 126 |
| WGSL compiler for the debug build (estimate) | 42 |
| Dependency archives for macOS and Linux | 57 |
| Dependency archives for Windows (estimate) | 30 |
| Sum | 5776 |

CodeQL manages its own archives, which used 958 MiB more. During a push to `main`, the new compiler archives are in the store together with the old ones. Thus the caches need about 9.8 GB at that time.

**Cache invalidation causes:**

- A runner image update to MSVC, Xcode, or AppleClang invalidates all entries for that lane.
- A submodule bump invalidates objects of that dependency.
- A change to a widely included header invalidates every translation unit that includes it.
- A global compile flag change invalidates affected units.
- An `sccache` upgrade can invalidate all entries.

### `sccache` Statistics

The `sccache` summary at the end of a job counts all compiles of the job. The server of `sccache` keeps these counts in memory, thus `compiler-cache` turns its idle timeout off. Check two fields in the summary:

- **Cache hits and misses:** A warm run produces mostly hits.
- **Non-cacheable compilations:** `sccache` reports each reason. Known cases include:
  - **MSVC PDB writes (`/Zi`):** Release builds emit none because CMP0141 limits debug flags to Debug and RelWithDebInfo.
  - **Precompiled headers:** Only `glslang` `MachineIndependent` uses them, so Windows sets `CMAKE_DISABLE_PRECOMPILE_HEADERS=ON`.
  - **CMake C++20 module scanning (`-interface`):** One uncached object per build.

## Run Failures

**Downloads.** Configure steps fetch unauthenticated sources from GitHub. The archives use SHA-256 in `cmake/Dependencies.cmake`, except for the Apache Arrow archive.

- Release archives of `zlib`, `curl`, Vulkan-Headers, `volk`, and `glslang` on Windows.
- Archives of the tags of `tomlplusplus`, `doctest`, `nlohmann_json`, and `luau`.
- The Apache Arrow release source archive from the Apache archive server (`src/runtime/instrument_process/arrow.cmake`), checked with the SHA-512 that Apache publishes. It is 17.8 MB, vendors flatbuffers, and has no other download.
- The archive of the pinned commit of the Sternbild design token repository, for jobs that configure Caliper App, Caliper JS, the wheel, or the WGSL library.

The build jobs keep these archives in one folder for the whole job. The local action `.github/actions/source-cache` sets `CALIPER_SOURCE_CACHE_DIR` to that folder, and `caliper_declare_archive` in `cmake/Dependencies.cmake` downloads each archive into it once and gives `FetchContent` the local file. The jobs of one system share a cache, because a configure of the release preset fetches each archive that another job on that system needs. The action restores the newest cache of the system with the same pins at the start of the job, else the newest cache of the system. The key includes the operating system, architecture, run ID and attempt. It also includes a hash of `cmake/Dependencies.cmake`, `cmake/SternbildTokens.cmake` and `src/runtime/instrument_process/arrow.cmake`. The [cache jobs](#runs-after-a-merge) save it only if their builds succeeded and the job added an archive.

A complete cache with the same pins avoids a second download of those archives. Every configure in the job unpacks the same archives, including the second build folder, the Python extensions, the WebAssembly build, and the wheel. A job makes a download although the store has caches in these cases:

- No cache has the prefix of the system. This case starts with a change of the prefix and ends when the next push to `main` saves a cache. The prefix contains no workflow name and no job name, because with them each new name would lose the cache.
- A pin changed after the last push to `main`. Then the job restores the archives of the old pins and downloads only the changed ones.
- GitHub removed the cache, because no job read it for seven days or because the store was above its limit (see [Caches](#caches)).

The first configure of the job then downloads the archives that are absent. Each archive gets up to three attempts. A new attempt follows a connection error, a timeout, or an HTTP answer that `curl --retry` lists as temporary, for example 504. The wait is one second before the second attempt and two seconds before the third. A `Retry-After` header in seconds replaces the wait. If the third attempt fails, the configure fails, thus a longer failure of the archive server still stops the job.

`cmake/SternbildTokens.cmake` pins `STERNBILD_TOKENS_TAG` and `STERNBILD_TOKENS_COMMIT`, and `cmake/Dependencies.cmake` holds the hash of the archive of that commit. Set `FETCHCONTENT_SOURCE_DIR_STERNBILD_TOKENS` to a local checkout at the pinned commit for offline configures. A local build that sets no `CALIPER_SOURCE_CACHE_DIR` downloads into its own build folder, as before.

**Windows Test Hangs.** A missing DLL can open a loader dialog on the runner and block the test. Run the executable directly in Bash. Exit code `0xC0000135` indicates a missing DLL.

**Windows stack overflow termination in `caliper_tests`.** The crash guard must re-arm the thread guard page after a contained overflow (`_resetstkoflw` in `src/core/platform/crash_guard.cpp`), or a second overflow on the same thread ends the process.
