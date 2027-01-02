# Testing

Caliper tests use doctest, pytest, and Playwright across native C++, Caliper Py, Caliper JS, and shader targets. [Module Map](module-map.md#test-locations) lists the test folders and shared fixtures.

## Test Suite Design

This section states the target design of the test suite, and the suite does not meet it. A first count on `main` on 19 December 2026 found 599 test files, and 23 of them have more than 2,000 lines. These counts report the state, and the design sets no line limit. The time scan in [Design Checks](#design-checks) identifies sleeps and numeric time limits in test code. The [Plan](../roadmap/plan.md) gives the entries that bring the suite to this design. [Old Tests](#old-tests) states the rules for the tests that do not meet it.

### Test Structure

Tests follow the layers of [System Architecture](system-architecture.md#layers). A module keeps its unit tests in `src/<layer>/<module>/tests/`, and each module has one test target. Each registered device adapter is a module with tests in `src/compute/device/<name>/tests/`. Caliper CLI uses `src/cli/tests/` because the layer itself is the module. Packages and examples with their own build keep tests beside their sources. Rust also permits an inline `#[cfg(test)]` module because the compiler includes it only in the test build. [Test Files](source-file-structure.md#test-files) gives the name and the scope of one test file.

Tests that span modules use `tests/commands/`, `tests/interface/`, `tests/acceptance/` or `tests/install/`. No test file sits loose at the top of `tests/`. Shared fixtures, helpers and runners without cases go in `tests/support/`. A script that takes the source tree as its `--root` option is a check tool. It stays in a purpose folder under `tools/` when CTest runs it on this tree.

Each module has its own test executable. Use the `module` label to run the module suites.

The build sets `DOCTEST_CONFIG_USE_STD_HEADERS` for doctest in `cmake/Dependencies.cmake`, and doctest then includes the standard stream headers on each platform. A test can thus print each operand that has a stream operator, such as a `std::string_view`. A test file includes `<ostream>` only when the test itself uses a stream.

A `const char*` operand prints its text in a message and in a failed assertion, for example the result of `caliper_core_last_error`. The library prints the number 1 for such a pointer before C++23. `tests/support/include/doctest/doctest.h` adds the text for the test programs of the repository. The [SDK package](../instruments/sdk-package.md) installs the header of the library with no change, thus an instrument outside the repository gives doctest a `std::string`.

### Subjects of Tests

A test proves one of five subjects. A person judges the rest at the demo.

1. **Protocol and file formats.** Check the wire protocol, each command result and its events as a client sees them. Check each file that a later run or another process reads.
2. **Memory and threads.** Check object lifetimes and access to shared data across threads.
3. **Approval path.** Check each approval and who can run each command. Check each token, code or link that gives access.
4. **Instrument numbers.** Compare the numbers that an instrument shows with the tensor.
5. **Real-model demos.** Check the whole system on the real model.

A case has a subject when at least one assertion reads a state or a value that other code depends on. Examples are a phase of a model, a count of side effects, a saved field and an access decision. An event that a client receives and a resource lifetime are two more. Such a case stays unless a remaining test proves the same in full. A case goes when its assertions read only the picture, only wording or source text, or only a time or a rate. The picture includes pixels, colors, positions, sizes and the item under the pointer. The demo is the proof of a picture, and a time with no result proves nothing.

Judge each case before you change it. Apply these steps in order.

1. **Subject.** Identify the subject. Remove a case that proves none. A person judges the position of a control, the text on a page and the order of tabs at the demo.
2. **Repeat.** If another test proves the same subject, remove the repeat and name the other test.
3. **Cheapest form.** Keep only the part that proves the subject. Try a unit test first, then a command-level test. Next, try an app case with `press`. Use a pointer step only when the subject needs it.
4. **Protected cases.** Remove a test of approval or a file format only if you can name a cheaper test of the same behavior. Apply the same rule to sanitizer tests where the frame thread and the command thread meet. Keep an app case for each path in ASan and TSan unless a cheaper test runs the same two threads.

### Test Kinds

Each test has one of four kinds, and its kind sets what the test can do:

- **Unit test.** It tests one module and uses only that module and the layers below it. It starts no process, opens no window and uses no network. It writes only to a temporary folder.
- **Command-level test.** It submits commands to a headless session and waits for the event that proves the result. It includes no app code, opens no window and reads no log text.
- **Interface test.** It covers input or pixels where a subject needs them, and it states which of the two it covers. It can start the hidden app and use the GPU. It does not test a behavior that a command-level test can prove.
- **Real-model acceptance.** It follows the path that a person uses on a real model: the app, the real demo model and the real interface. Synthetic fixtures do not replace it. It has two uses, and both stay. The [real-model gate](#local-real-model-gate) runs it on `main` after each large merge, and before the merge of a pull request that touches it. The [Plan Rules](../roadmap/plan.md#plan-rules) give its second use, the demo at the end of each plan entry.

The package and install checks, such as `caliper_sdk_install`, sit in `install/` under `tests/`.

### Design Rules

These rules apply to every test of the design, and a new or changed test keeps them. The rules are:

- **One behavior.** A test proves one behavior that a person or a format relies on, and its name states that behavior. It survives a refactor. A numeric bound in a test cites its source in a comment.
- **Events, not time.** A test is deterministic. It waits for the event, output line or published state that proves the behavior. It has no time limit, sleep, retry, frame count or speed check, and it never fails because a computer is slow.
- **Values from the product.** A test reads each value of its environment from the product: the port that the product reports, the scale of the framebuffer, the path of a created file. It assumes no free port, no display scale, no order of threads and no speed.
- **Shared waits.** One helper in the support library serves each kind of wait, such as a complete draw at a given version. A test adds no private copy of such a wait.
- **No timed waits.** The support library offers no wait that takes a time. The only time guard is the job limit of CI.
- **Shared fixtures.** Shared fixtures live only in `support/` under `tests/`.
- **No repeats.** No test repeats another test. A new check extends the existing test of its behavior.
- **Product code rules.** Tests follow the names, style and file shape rules of product code in [Code Conventions](code-conventions.md#file-shape-unused-code-and-repeated-code). A unit test file proves one product file and has its name. A test of a behavior through a public interface or across files has the name of that behavior. [Test Files](source-file-structure.md#test-files) gives both rules. Each test still proves one behavior.
- **Removal.** A change removes a case that proves none of the subjects, or that repeats another test. The pull request has one line for each removed case: the test that proves its subject, or what a person sees at the demo.
- **Cheapest form.** A test takes the cheapest form that proves its subject: a unit test of the module, then a command-level test, then an app case that activates controls by name, then a pointer step.

### Skip Reports

A required GPU or real-model test that cannot run reports "not run" or fails. It never counts as a pass. A check in CI fails when a required suite reports a skip as a pass. [GPU Tests](#gpu-tests) gives the skip convention of the native GPU suites, and `tools/ci/ctest_summary.py` lists each skip as not run in the CI summary.

### Sanitizer Runs

The headless unit and command suites run under ASan, UBSan and TSan on Linux without a window. The Mac jobs keep the platform files and Metal backend. [Sanitizers and Thread Safety](#sanitizers-and-thread-safety) gives the selection rules.

### Design Checks

[Layout Checks](ci.md#layout-checks) gives the CI commands for layer folders and test locations. The location check reads case declarations, suite file names and CTest registrations.

The checks in the table hold the design in CI. The last column links to the Plan entry of each check. [Source Boundaries](ci.md#source-boundaries) lists the checks that run on module tests.

<!-- by hand: The Layout and Boundaries workflows specify the checks. Code Conventions gives the rule for jscpd. The plan assigns each check to an entry. -->
| Check | Fails When | Plan Entry |
|---|---|---|
| Test locations | A test file sits outside the folders in [Test Structure](#test-structure) | [Ordered Layers](../roadmap/plan.md#ordered-layers) |
| Time scan | Test code calls a sleep or sets a numeric time limit. Ruff's banned-API rule checks Python, the Playwright lint rule `no-wait-for-timeout` checks web tests, and a repository check script checks C++. | [One Command Path](../roadmap/plan.md#one-command-path) |
| Boundary checks | A test target includes, imports or links code against the layer order | [Enforced Boundaries](../roadmap/plan.md#enforced-boundaries) |
| Repeated-code scan | It does not fail. jscpd lists each new repeated block of a pull request for its reviewer. | [One Name per Concept](../roadmap/plan.md#one-name-per-concept) |
| Retry scan | A workflow or the test setup adds an option that runs a failed test again until it passes | [One Command Path](../roadmap/plan.md#one-command-path) |
| Interface driver check | A test outside `tests/interface/` uses a scripted interface driver or a pointer step on a control | [One Command Path](../roadmap/plan.md#one-command-path) |
| Skip check | A required suite reports a skip as a pass | [One Command Path](../roadmap/plan.md#one-command-path) |
| Raw read scan | A test file outside `tests/support/` reads page state with no assertion that waits for it, uses `waitForFunction` or `requestAnimationFrame`, has a loop that only draws a fixed count of frames, or runs a `wait` step of a scripted driver | [One Command Path](../roadmap/plan.md#one-command-path) |

The `boundaries` job runs all five test scans on pull requests, merge groups and pushes to `main`. Install Ruff from `[project.optional-dependencies].docs` in `pyproject.toml` and run `npm ci --prefix tools/boundaries/web --ignore-scripts`. Run `python -m tools.boundaries.check_test_design` from the repository root. The default base is the merge base with `origin/main`, and `--base <commit>` selects another commit. Pass `--list` to list every current case by scan, file and form.

Each scan counts every form over the whole tree, at the base commit and in the checkout. The check fails when the count of a form rises. The path is not part of the count, thus a test that moves and a file that splits pass with no other edit. A removal of one form does not offset a new case of another form. Each failure line names the scan, the form, both counts and each file that gained a case.

The time scan uses Ruff rule `TID251` for Python sleeps and Playwright rule `no-wait-for-timeout` for browser waits. It also checks numeric timeouts, timers, C++ waits with a limit and the limits of the Playwright configuration. A value of zero is no limit, and no scan counts it. The retry scan checks workflow options, test setup, Python markers and Playwright configuration. The interface driver check runs outside `tests/interface/`, and the raw read scan runs outside `tests/support/`. The raw read scan uses Playwright rule `prefer-web-first-assertions`. In page tests, it also counts `expect(await ...)`, `evaluate`, `waitForFunction` and `requestAnimationFrame`. In C++ tests, it counts loops that only draw a fixed count of frames. A loop that uses its counter in the body or checks a result in each pass is no wait for frames, and the scan does not count it. In each test, it counts the `wait` steps of the scripted drivers. A C++ wait for an event with no time limit and `expect.poll` in a page test are forms of the design, and no scan counts them.

The skip scan checks Python and C++ tests for a skip message or skip exception with a zero exit. `tools/ci/ctest_summary.py` fails when a CTest pass prints a suite skip marker, runs zero doctest cases or leaves every test not run. The sanitizer jobs fail on a JUnit file in which every test skips. The `macos-release` acceptance steps accept only a pass or the [no-GPU report](#local-real-model-gate). `web/check-results.mjs` fails a Playwright run when zero tests pass.

### Old Tests

An old test can fail by its own check with no relation to a change. Such a failure does not stop that change, because a pull request has one result. The contributor records the test and its failure line and runs the job again one time. The fault then gets its own pull request directly after the change. That pull request fixes the cause in the product, or it rewrites the test under this design. No person or agent runs a job again and again until it passes. A sanitizer report is different, and the rule in [Test Rules](#test-rules) holds for it.

Older tests carry time limits. Some native waits scale with `CALIPER_TEST_TIMEOUT_SCALE`. These limits are the present state, and none of them has a recorded source. [One Command Path](../roadmap/plan.md#one-command-path) is the Plan entry that replaces or rewrites the old tests under this design.

## Test Rules

These rules apply to every new and changed test, together with the [Design Rules](#design-rules):

- **Headless runs.** A test never shows or focuses a window. It uses the hidden app (`--hidden`), hidden test windows and headless browsers.
- **Orderly ends.** A test ends its child processes with `end_child` or `end_process` in `tests/support/platform/test_proc_posix.h`, or with `end_processes` in `tests/support/process_end.py`. These helpers send SIGTERM and wait for the exit with no time limit. They send no SIGKILL, and a slow exit fails no test. If a process never exits, the [time limit of the job](ci.md#time-limits) ends the run. Only a test of a crash sends SIGKILL itself.
- **Python worker errors.** If a test waits for data from a thread, use `RunThread` from `tests/support/run_thread.py`. Start the thread from the task that waits for messages because a worker error cancels that task. Supply a callback for synchronous waits because task cancellation cannot wake a thread. In `finally`, release the worker and call `join()` even if the worker already stopped. The call to `join()` raises the original error. For a demo in `asyncio.to_thread`, use `asyncio.TaskGroup` to interrupt the viewer if the demo fails.
- **Offline agents.** A test that starts Caliper AI or another agent sidecar sets `CALIPER_AGENT_OFFLINE=1` and never reaches the network interface of a real model.
- **Own data folder.** Every test, preview and manual run of a test binary uses its own `CALIPER_DATA_DIR`, as [Test Data Location](#test-data-location) describes.
- **No looser checks.** A change never loosens an existing check to pass. The pull request lists each changed expectation with its reason.
- **Cause before rerun.** A failure gets a cause before a rerun. A report of a flaky test gives its evidence, and a test that fails only under load runs again alone before anyone calls it flaky.
- **Small case first.** A test of large data first runs on a small case. The measured cost of that case sets the plan for the full run.
- **Sanitizer reports.** A sanitizer report in Caliper code blocks the merge, and a red `asan` or `tsan` check blocks the merge. A report in third-party code goes into the suppression file with its proof. A report is a fault in the code or a false report with a proof. Each report needs a classification before the next run, and no person or agent runs a job again past a sanitizer report. A failure of a kind that also occurs on `main` gets an issue and a fix pull request on the same day. Other pull requests wait for that fix. No job retries a test, extends a timeout, or sets `continue-on-error`. [Sanitizer Workflow](ci.md#sanitizer-workflow) tells how to read a red sanitizer job.
- **Proportion.** Tests stay in proportion to the code that they cover, and no test exists only to police the process.

## Suite Reference

The native CTest suites use `tests/`, `src/**/tests/`, `sdk/cpp/tests/` and `sdk/instrument/tests/`. The release preset selects the build directory for the full run.

<!-- by hand: tests/CMakeLists.txt constructs test names in a loop. sdk/js/playwright.config.ts and web/playwright.config.ts pass testDir to defineConfig(). -->
| Suite | Location | Command | Notes |
|---|---|---|---|
| Native CTest suites | `cmake-build-release/` | `ctest --preset release` | Runs doctest binaries and Caliper CLI checks across CTest labels. |
| Caliper AI Python | `src/agent/sidecar/tests/` | `ctest --test-dir cmake-build-release -R '^builder_agent_py$'` | Uses `CALIPER_BUILDER_TEST_PYTHON` with agent test extras. |
| Caliper Py with the hidden app | `sdk/python/tests/test_scene_app.py, sdk/python/tests/test_scene_pieces_app.py, sdk/python/tests/test_scene_events.py, sdk/python/tests/test_stream_list_app.py` | `ctest --test-dir cmake-build-release -L live -R '_py$'` | Runs `caliper_scene_app_py`, `caliper_scene_pieces_app_py`, `caliper_scene_events_py` and `caliper_stream_list_app_py` with the app of the build folder and `CALIPER_ACCEPTANCE_PYTHON`. Without a Metal device each entry reports not run. |
| Interpretability pieces | `tests/interface/interp_pieces/` | `ctest --test-dir cmake-build-release -L interp` | Runs `caliper_interp_piece_contracts`, `caliper_interp_hover_tests`, and `caliper_interp_piece_gpu`. |
| Caliper JS | `sdk/js/tests/` | `npm test -w sdk/js && npm run test:browser -w sdk/js` | Protocol, controls, elements, replay and views |
| Caliper Web | `web/test/` | `npm test -w web && npm run test:browser -w web` | Pages, audio and WebAssembly integration |
| GPU programs on Metal | `tests/commands/wgsl_host/` | `ctest --test-dir cmake-build-release -R '^caliper_wgsl_metal$'` | Needs a Metal device. |
| CUDA kernels on the processor | `tests/commands/wgsl_host/` | `ctest --test-dir cmake-build-release -R '^caliper_wgsl_host$'` | Needs no GPU and no CUDA toolkit. |
| CUDA kernels against Vulkan | `tests/commands/wgsl_host/` | `ctest --test-dir cmake-build-release -R '^caliper_wgsl_devices$'` | Needs CUDA and Vulkan on one GPU and `CALIPER_TEST_VULKAN_CUDA=ON`. |

The following entries depend on the system or on the GPU interface. The table gives the registrations in the full builds.

<!-- BEGIN generated systems registrations caliper_scene_app_py caliper_scene_pieces_app_py caliper_scene_events_py caliper_stream_list_app_py caliper_wgsl_metal caliper_wgsl_host caliper_wgsl_devices -->
| CTest Entry | System |
|---|---|
| `caliper_scene_app_py` | macOS |
| `caliper_scene_pieces_app_py` | macOS |
| `caliper_scene_events_py` | macOS |
| `caliper_stream_list_app_py` | macOS |
| `caliper_wgsl_metal` | macOS |
| `caliper_wgsl_host` | Linux |
| `caliper_wgsl_devices` | Linux |
<!-- END generated systems registrations caliper_scene_app_py caliper_scene_pieces_app_py caliper_scene_events_py caliper_stream_list_app_py caliper_wgsl_metal caliper_wgsl_host caliper_wgsl_devices -->

With `CALIPER_WITH_BUILDER=ON`, run `ctest --test-dir cmake-build-release -R '^builder_'` for the builder suites. Their sources are in `src/core/*/tests/`, `src/compute/programs/tests/` and `src/agent/*/tests/`.

For Caliper Py, run `PYTHONPATH=sdk/python pytest -q sdk/python/tests -m "(not gpu or gpu(hosted=True)) and not window and not notebook and not timing" --strict-markers`. Omit the `-m` expression on a local macOS Metal host.

For the interpretability fixtures, run `PYTHONPATH=sdk/python pytest -q tests/commands/interp -m "not local_model and not gpu" --strict-markers`. The 18 `test_*.py` suites cover probes, leases, the service and sidecar RPC. Run `pytest -q src/core/runner/tests/test_inference_entry.py` for the CPU subprocess checks of prompt isolation in `caliper.interp._entry`.

Run `python -m pytest tests/interface/headless` for the headless Chromium and JupyterLab screenshot harness. See `tests/support/headless/README.md`.

Run `python3 tools/shaders/generate.py --check && python3 tools/shaders/validate_spirv.py` to check the generated MSL, SPIR-V and WGSL. Use `ctest --test-dir cmake-build-release -L wgsl` to run `caliper_wgsl_tests` and the other tests with this label. The shader and WGSL checks use `tools/shaders/`, `src/gpu/shaders/tests/` and `src/compute/programs/tests/`.

Run `npm ci` and `npm run typecheck` at the repository root.
The Caliper JS project emits declarations because Caliper Web needs the types of its imports.
Use `npm run typecheck -w sdk/js` for Caliper JS alone.
Run `npm run build` before the Node and browser suites because they import the built package.
For the browser suites, also run `npx playwright install chromium-headless-shell`. The tests of Caliper JS use only its own bundles, and `npm run build -w sdk/js` is sufficient for them.
Both suites use the fixtures in `tests/support/browser/`.

To run standalone pytest suites without `sdk/python/tests/conftest.py`, pass `--noconftest`. For example, run `pytest --noconftest -q sdk/python/tests/test_assets.py sdk/python/tests/test_wasm_scripts.py`.

## Merge Run

A merge group runs the complete set of tests for a change. This set of tests is the merge run. A push to `main` repeats it only if the commit lacks a [passed merge group](ci.md#cache-transfer). A pull request runs the same tests without the wheel build and the Mac sanitizer suites, which its merge group runs ([Sanitizer Workflow](ci.md#sanitizer-workflow)). The [path filters](ci.md#workflow-selection-and-merging) leave out the workflows that a change cannot affect. No test runs on a schedule. The merge run has the behavior tests on macOS and Windows, the wire golden tests, the crash and data-loss tests, and the acceptance suites. It also has the SDK install checks, the [archive installation check](#package-and-boundary-tests), the check of the minimum macOS version, the registry checks and the documentation links.

The `macos-release` and `linux` jobs run `tools/ci/caliper_py_tests.py` with the test Python of each runner. Both pytest calls use strict markers and exclude cases with the `window`, `notebook` or `timing` marker. They also exclude `gpu` cases without `hosted=True`. The first call uses pytest-xdist for Caliper Py, the acceptance tests and the model runner tests. It excludes cases with the `serial` marker. The second call runs only the `serial` cases of Caliper Py because concurrent workers can affect the benchmark. A failure in either call fails the job.

The CTest label `long` marks the native tests that take many minutes. These are the tests with measured bounds, the soak runs, the saved image comparisons, and the pixel parity. The job `macos-long` runs them beside the other Mac tests. It sets `CALIPER_SLOW_TESTS=1` for the full colormap comparisons. Windows also registers some of these entries, and only the Mac runs them.

A mixed doctest binary has a separate CTest entry, which selects the cases in the `long` test suite. The other behavior cases remain in the original entry. Mock clock tests and tests of product resource limits do not have the label, because they check deterministic behavior. The `macos-release` job supplies the app path to `builder_mcp_app`.

Run either selection with these commands:

<!-- recipe -->
```sh
ctest --test-dir cmake-build-release -LE '^(long|manual)$' --output-on-failure
ctest --test-dir cmake-build-release -L '^long$' --output-on-failure --no-tests=error
```

Playwright uses the `@long` tag for the same separation. The `views` job of the web workflow runs the cases without the tag (`--grep-invert @long`) in headless Chromium with the `swiftshader` and `canvas2d` projects. The `macos-long` job runs each case with the tag (`--grep @long`).

The jobs `macos-release` and `macos-long` each write the native interpretation fixtures and supply the WebAssembly views. The layout, hover, and selection checks run in `macos-release`. The web workflow runs `session_page_startup.spec.ts` on SwiftShader. This test starts the page 40 times at device scale 2.

The `macos-long` job compares native captures with browser output on SwiftShader. Two CTest entries draw the dashboard and UI fixtures on Metal and write the `page.snapshot` answers beside the captures. The browser draws those answers with the app's runtime in the module. The app uses Metal for these comparisons, and an exit code of 77 fails them. The job sets `CALIPER_REQUIRE_PARITY_APP=1`, and missing fixtures or Metal fail the comparison.

The `macos-long` job also runs the browser memory soak on the GPU of the machine. The fixed heatmaps draw there and on SwiftShader. The GPU lasso draws on SwiftShader.

The merge run checks host names and theme colors. Docs checks the coverage of the public reference.

The network, CLI, app session and API suites use `RUN_SERIAL` for tests that need exclusive access to ports or timers.

Caliper sets `TIMEOUT 0` for its CTest entries. This explicit value disables the CTest timeout. The `--stop-time` option sets a stop time for the CTest run. CI job limits also apply. Some older tests still have their own wait limits, as [Old Tests](#old-tests) states. [CTest TIMEOUT](https://cmake.org/cmake/help/latest/prop_test/TIMEOUT.html)

The shared doctest listener and the root pytest hook use the 60-second notice interval from Rust libtest. The notice gives the test name and available thread stacks. On macOS the notice of a doctest case also gives the stacks of each child process. The test continues after the notice. [Rust libtest interval](https://github.com/rust-lang/rust/blob/main/library/test/src/time.rs#L13) · [Rust libtest event loop](https://github.com/rust-lang/rust/blob/main/library/test/src/lib.rs#L414-L434)

## Sanitizers and Thread Safety

The sanitizer build keeps the factor of four for old waits until Old Test Conversion removes their deadlines. [Old Tests](#old-tests) describes the remaining waits.

The Linux jobs use the `headless` label for unit and command tests. Register a target with `caliper_headless_test` after its CTest entries. The builder test helper does this by default. Use `APP` for a builder test that needs the app. Use `KEEP_MAC` for an entry with Mac platform cases. The Mac jobs then run the entry too. Also use it for an entry that only the Mac build registers, because the Linux jobs do not have that entry. Use `KEEP_PROGRAM` when only other entries of the program need the Mac, such as its GPU or app entries. The Mac jobs then build the program and do not repeat the headless entry. The sanitizer jobs exclude the `long`, `manual`, `acceptance`, `slow`, `soak` and `boundary` labels.

A headless entry selects no case that needs a GPU device, because a skipped entry fails the Linux jobs. Put such a case into the doctest suite `gpu`, and give that suite an entry of its own.

On Linux, install the build dependencies, Clang, the Clang runtimes, LLVM, uv and zsh. On Ubuntu 24.04, also install `libstdc++-14-dev`. The hosted runner has this library, and Clang takes the newest one. Code can compile with version 13 and fail with version 14. Set `PYTHON` to the Python executable with the `interp` extra and the agent and loader dependencies. Run the commands from the repository root. Replace `asan` with `tsan` for ThreadSanitizer.

Use Clang and not the GCC of Ubuntu. That GCC sets `_FORTIFY_SOURCE`, which replaces `siglongjmp` with `__longjmp_chk`. ThreadSanitizer does not see this jump and continues as if the signal handler still runs. Each job with a caught fault then gives false reports of a signal-unsafe call.

<!-- recipe -->
```sh
CC=clang CXX=clang++ tools/sanitizers/sanitize.sh "$PWD" asan build \
    -DENABLE_JEMALLOC=OFF -DCALIPER_WITH_SECRET_SERVICE=OFF \
    -DCALIPER_BUILDER_TEST_PYTHON="$PYTHON"
tools/sanitizers/sanitize.sh "$PWD" asan test-cpu
```

The `Sanitizers` workflow runs parallel shards for each sanitizer on macOS. The `main` shard runs the CPU suites and the general GPU suites, while the `blueprint` shard runs the serial `blueprint_runtime` suites. After each step, `tools/sanitizers/sanitizer_expectations.py` validates the JUnit file and report folder with `--ctest-exit-code`, `--reports-dir`, and `--require-gpu` on GPU steps. Any sanitizer finding, crash, abort, timeout, or exception fails the job, while the AddressSanitizer jobs accept only exact per-case assertion entries in `tools/sanitizers/sanitizer-expectations.txt`.

On macOS, `tools/sanitizer-suppressions/tsan.txt` suppresses only documented false reports with reproduction proofs, and `tools/sanitizer-suppressions/` never suppresses genuine undefined behavior. ThreadSanitizer does not see that a Metal completion block runs after the commit of its command buffer. The Metal code of Caliper states this order with `metal_tsan_release` and `metal_tsan_acquire` from `src/compute/gfx/metal_backend.h`, and a new completion block needs the same two calls. Only the completion block of Dear ImGui has an entry. The `race_top` entries of `tsan.txt` classify stale-shadow reports from freed DuckDB blocks and reused `errno` addresses without broad wildcards. On Linux, `tools/sanitizer-suppressions/tsan-linux.txt` has one entry, for the release of a future's shared state inside `libstdc++.so` at thread exit.

ThreadSanitizer reports a race only in a run that takes the bad order of the threads. The other shards run each test once. The `stress` shard repeats the `live_session` suites for the network receiver and shared memory, and the `live` suites for the hidden app, to find intermittent races. The owner of a module with threads adds its label to `STRESS_LABELS` in `tools/sanitizers/sanitize.sh`.

Static lock checks complement dynamic ThreadSanitizer runs on macOS. Targets in `CALIPER_THREAD_SAFETY_SOURCES` compile with Clang `-Wthread-safety` (`-Werror=thread-safety`), which checks `CALIPER_GUARDED_BY` and `CALIPER_REQUIRES` annotations at build time. The target `caliper_ui_vector` compiles with the same options, which check the thread role of the vector surface. The CTest entry `caliper_thread_role_use_without_check` proves that Clang refuses a guarded member with no check before it. The network receiver (`src/runtime/live/live_net_source.mm`) uses these annotations first, and [Thread Safety Annotations](code-conventions.md#thread-safety-annotations) explains the macros and limits.

### Offscreen Suites with the NVIDIA Driver

The Linux jobs run no suite that draws, because their runners have no Vulkan device. On a Linux machine with the NVIDIA driver, `caliper_builder_pane_gpu`, `caliper_alive_hub_restart` and `caliper_alive_run_step` draw offscreen. These commands run them in the two sanitizer builds:

<!-- recipe -->
```sh
suites='^(caliper_builder_pane_gpu|caliper_alive_hub_restart|caliper_alive_run_step)$'
export CALIPER_HIDDEN=1 CALIPER_AGENT_OFFLINE=1 CALIPER_REQUIRE_GPU=1
for kind in asan tsan; do
    cmake --build "cmake-build-$kind" --target caliper_builder_pane_tests caliper_alive_tests
done

DBUS_SYSTEM_BUS_ADDRESS=unix:path=/dev/null \
    ctest --test-dir cmake-build-asan --no-tests=error --output-on-failure -R "$suites"

clang++ -shared -fPIC -O1 tools/sanitizer-suppressions/evidence/pthread_lookup.cpp \
    -o cmake-build-tsan/pthread_lookup.so
LD_PRELOAD="$PWD/cmake-build-tsan/pthread_lookup.so" TSAN_OPTIONS=halt_on_error=0 \
    ctest --test-dir cmake-build-tsan --no-tests=error --output-on-failure -R "$suites"
```

The driver looks up `pthread_create` in the C library itself. ThreadSanitizer does not see the threads that the driver starts, and the process stops at the first allocation of such a thread. The preloaded library gives the driver the functions of the sanitizer. The driver then works, and ThreadSanitizer sees its threads.

The driver does not release three allocations, which belong to one message of the system bus. LeakSanitizer reports them at the exit of each process that starts the driver, and the exit status is then 1. The variable gives the process no system bus. A suppression entry is not necessary, and Caliper code has no part in these reports.

`tools/sanitizer-suppressions/evidence/vulkan_driver.cpp` gives each report without Caliper. That program also destroys its Vulkan instance, and the loader then removes the driver library. This gives two more reports, which these suites do not have, because Caliper keeps the instance.

## CTest Selection

The [reach check](ci.md#reach-of-checks) compares the table with the lists that CTest supplies. A new test needs a row and a job, lane or local gate. After configuration, CTest lists the tests that match the name and label filters of each Linux job. The reader compares these filters with the workflow commands. It reads no CMake source.

The table covers the Linux release, CPU and sender configurations. The Build summary also includes registrations unique to other platforms and tests from other runners. The native release lane uses `ctest --preset release`. The [local gates](#local-test-selection) select tests that need a device or a real model.

<!-- BEGIN generated reach tests -->
| CTest Entry | Job, Lane or Local Gate |
|---|---|
| `builder_acp` | Native release |
| `builder_acp_harness` | Native release |
| `builder_agent` | Native release |
| `builder_agent_e2e` | Native release |
| `builder_agent_py` | Native release |
| `builder_agent_secret_service` | Build / linux, Native release |
| `builder_agent_widget` | Native release |
| `builder_blueprint` | Native release |
| `builder_catalog` | Native release |
| `builder_command_server` | Native release |
| `builder_commands` | Native release |
| `builder_former_names` | Native release |
| `builder_loaders` | Native release |
| `builder_loaders_python` | Native release |
| `builder_loaders_python_host` | Native release |
| `builder_mcp` | Native release |
| `builder_mcp_acceptance` | Native release |
| `builder_mcp_app` | Native release |
| `builder_offline_switch` | Native release |
| `builder_operators` | Native release |
| `builder_piece_layouts` | Native release |
| `builder_programs` | Build / sender, Native release |
| `builder_session` | Native release |
| `builder_subprocess` | Build / linux, Native release |
| `builder_text` | Native release |
| `caliper_agent_settings` | Native release |
| `caliper_agent_settings_agent` | Native release |
| `caliper_agent_settings_app` | Native release |
| `caliper_agent_settings_gpu` | Native release |
| `caliper_alive` | Native release |
| `caliper_alive_hub_restart` | Native release |
| `caliper_alive_run_step` | Native release |
| `caliper_alive_shot` | Native release |
| `caliper_api_commands` | Native release |
| `caliper_api_tests` | Native release |
| `caliper_app_launch_agent` | Native release |
| `caliper_app_launch_reply` | Native release |
| `caliper_app_live_capture` | Native release |
| `caliper_app_live_controls` | Native release |
| `caliper_app_live_drop` | Native release |
| `caliper_app_live_entropy` | Native release |
| `caliper_app_live_home_keeps` | Native release |
| `caliper_app_live_second_stream` | Native release |
| `caliper_app_restore` | Native release |
| `caliper_app_route` | Native release |
| `caliper_app_save_close` | Native release |
| `caliper_app_save_dialog` | Native release |
| `caliper_app_save_open` | Native release |
| `caliper_app_session` | Native release |
| `caliper_app_session_hidden` | Native release |
| `caliper_approval_cards` | Native release |
| `caliper_approval_cards_app` | Native release |
| `caliper_artifact_service_tests` | Native release |
| `caliper_audio_wire_tests` | Native release |
| `caliper_audio_wire_tests_gpu` | Native release |
| `caliper_automatic_launch_acceptance` | Local real model (Linux) |
| `caliper_background_tests` | Build / linux, Native release |
| `caliper_blueprint_instrument_session` | Native release |
| `caliper_blueprint_runtime` | Native release |
| `caliper_blueprint_runtime_gpu` | Native release |
| `caliper_blueprint_runtime_gpu_exemplars` | Native release |
| `caliper_blueprint_runtime_gpu_gallery` | Native release |
| `caliper_browser_run_again_acceptance` | Local real model (Linux) |
| `caliper_browser_session_acceptance` | Local real model (Linux) |
| `caliper_builder_app` | Native release |
| `caliper_builder_components` | Native release |
| `caliper_builder_pane` | Native release |
| `caliper_builder_pane_gpu` | Native release |
| `caliper_catalog_providers_tests` | Native release |
| `caliper_catalog_providers_tests_gpu` | Native release |
| `caliper_chart_history_acceptance` | Local real model (Linux) |
| `caliper_chat_pane` | Native release |
| `caliper_chat_tests` | Native release |
| `caliper_class_separation_acceptance` | Local real model (Linux) |
| `caliper_cli_api` | Native release |
| `caliper_cli_api_elsewhere` | Build / linux, Native release |
| `caliper_cli_app_hidden` | Native release |
| `caliper_cli_app_no_display` | Build / linux, Native release |
| `caliper_cli_app_no_renderer` | Native release |
| `caliper_cli_app_renderer_gl` | Native release |
| `caliper_cli_bad_option` | Build / linux, Native release |
| `caliper_cli_build` | Native release |
| `caliper_cli_build_instruments` | Build / linux, Native release |
| `caliper_cli_build_operand` | Build / linux, Native release |
| `caliper_cli_check` | Native release |
| `caliper_cli_check_build_folder` | Native release |
| `caliper_cli_check_missing` | Build / linux, Native release |
| `caliper_cli_demo` | Native release |
| `caliper_cli_demo_bad_action` | Build / linux, Native release |
| `caliper_cli_help` | Build / linux, Native release |
| `caliper_cli_hidden_elsewhere` | Build / linux, Native release |
| `caliper_cli_info` | Build / linux, Native release |
| `caliper_cli_install` | Native release |
| `caliper_cli_install_default` | Native release |
| `caliper_cli_instruments_needs_folder` | Build / linux, Native release |
| `caliper_cli_list` | Native release |
| `caliper_cli_new` | Native release |
| `caliper_cli_new_builds` | Native release |
| `caliper_cli_new_reserved` | Build / linux, Native release |
| `caliper_cli_serve` | Native release |
| `caliper_cli_serve_operand` | Build / linux, Native release |
| `caliper_cli_serve_option_elsewhere` | Build / linux, Native release |
| `caliper_cli_setup_remove_needs_feature` | Build / linux, Native release |
| `caliper_cli_shot_bad_size` | Build / linux, Native release |
| `caliper_cli_shot_data_dir` | Native release |
| `caliper_cli_shot_needs_launch` | Build / linux, Native release |
| `caliper_cli_shot_no_renderer` | Native release |
| `caliper_cli_shot_option_elsewhere` | Build / linux, Native release |
| `caliper_cli_shot_renderer_gl` | Native release |
| `caliper_cli_shot_temp` | Native release |
| `caliper_cli_shot_unknown_instrument` | Native release |
| `caliper_cli_tests` | Build / linux, Native release |
| `caliper_cli_url_stdin` | Native release |
| `caliper_cli_workspace_elsewhere` | Build / linux, Native release |
| `caliper_colormap_exhaustive` | Native release |
| `caliper_colormaps_tests` | Native release |
| `caliper_core_exit_tests` | Native release |
| `caliper_cpp_audio_tests` | Build / sender, Native release |
| `caliper_cpp_controls_tests` | Build / linux, Build / sender, Native release |
| `caliper_cpp_install` | Native release |
| `caliper_cpp_sending_tests` | Build / sender, Native release |
| `caliper_cpp_tensor_views` | Native release |
| `caliper_cpp_torch_tests` | DGX Spark |
| `caliper_cpp_wire_tests` | Build / sender, Native release |
| `caliper_crash_guard_tests` | Native release |
| `caliper_dashboard_viewer_acceptance` | Local real model (Linux) |
| `caliper_demo_run_again_acceptance` | Local real model (Linux) |
| `caliper_demo_workspace_tests` | Native release |
| `caliper_desktop_menu_tests` | Native release |
| `caliper_device_cuda` | Build / sender, DGX Spark |
| `caliper_device_cuda_tests` | Build / sender, DGX Spark |
| `caliper_device_host` | Build / sender, DGX Spark |
| `caliper_device_names` | Native release |
| `caliper_device_names_script` | Native release |
| `caliper_device_refusal_tests` | Build / sender, DGX Spark |
| `caliper_device_test_adapter` | Build / sender, DGX Spark |
| `caliper_draw_parity_tests` | Native release |
| `caliper_embed_tests` | Native release |
| `caliper_embed_tests_gpu` | Native release |
| `caliper_embed_version_example` | Native release |
| `caliper_export_tests` | Native release |
| `caliper_feed_exit_tests` | Build / linux, Native release |
| `caliper_finished_stock_acceptance` | Local real model (Linux) |
| `caliper_finished_stock_early_acceptance` | Local real model (Linux) |
| `caliper_gfx_cuda_tests` | Build / linux, Build / sender, Native release |
| `caliper_gfx_draw_tests` | Native release |
| `caliper_gfx_tests` | Native release |
| `caliper_gfx_vulkan_tests` | DGX Spark |
| `caliper_gpu_programs_acceptance` | Local real model (Linux) |
| `caliper_gpu_skip_tests` | Build / linux, Native release |
| `caliper_held_locks` | Native release |
| `caliper_host_names_no_instrument` | Native release |
| `caliper_hosted_runs_acceptance` | Local real model (Linux) |
| `caliper_hub_tests` | Native release |
| `caliper_hub_tests_long` | Native release |
| `caliper_instrument_acceptance` | Local real model (Linux) |
| `caliper_instrument_building_acceptance` | Local real model (Linux) |
| `caliper_instrument_example` | Native release |
| `caliper_instrument_host_tests` | Native release |
| `caliper_instrument_process_tests` | Native release |
| `caliper_instrument_start_tests` | DGX Spark |
| `caliper_instrument_surface_tests` | DGX Spark |
| `caliper_instrument_tests` | Build / sender, Native release |
| `caliper_interp_hover_tests` | Native release |
| `caliper_interp_piece_contracts` | Native release |
| `caliper_intervention_limit` | Native release |
| `caliper_job_events` | Native release |
| `caliper_jobs_tests` | Native release |
| `caliper_jobs_tests_long` | Native release |
| `caliper_launch_stages_py` | Native release |
| `caliper_layout_tests` | Native release |
| `caliper_live_camera_tests` | Native release |
| `caliper_live_components_tests` | Native release |
| `caliper_live_net_values_tests` | Native release |
| `caliper_live_panels_tests` | Native release |
| `caliper_live_posix_tests` | Build / sender, DGX Spark |
| `caliper_live_wire_tests` | Native release |
| `caliper_loader_noblueprint` | Native release |
| `caliper_loading_tests` | Native release |
| `caliper_login_shell` | Native release |
| `caliper_m17_demo_acceptance` | Local real model (Linux) |
| `caliper_machine_budget_tests` | Build / linux, Build / sender, Native release |
| `caliper_mnist_agent_acceptance` | Local real model (Linux) |
| `caliper_mnist_cpp_smoke` | Native release |
| `caliper_mnist_ui_piece_acceptance` | Local real model (Linux) |
| `caliper_net_tests` | Build / sender, Native release |
| `caliper_no_image_tests` | DGX Spark |
| `caliper_node_editor` | Native release |
| `caliper_node_editor_mnist_acceptance` | Local real model (Linux) |
| `caliper_pages_tests` | Native release |
| `caliper_piece_commands_tests` | Native release |
| `caliper_piece_path_acceptance` | Local real model (Linux) |
| `caliper_platform_tests` | Build / linux, Native release |
| `caliper_platform_tests_gpu` | Native release |
| `caliper_pool_fallback_tests` | DGX Spark |
| `caliper_producer_tests` | Build / sender, DGX Spark |
| `caliper_programmable_graphics_acceptance` | Local real model (Linux) |
| `caliper_protocol_base_tests` | Native release |
| `caliper_python_host_services` | Native release |
| `caliper_recording_tests` | Native release |
| `caliper_registry` | Native release |
| `caliper_registry_script` | Native release |
| `caliper_renderer_tests` | Build / linux, Native release |
| `caliper_run_controls` | Native release |
| `caliper_runner` | Native release |
| `caliper_runs_panel` | Native release |
| `caliper_runs_panel_shot` | Native release |
| `caliper_scene_tests` | Native release |
| `caliper_sdk_install` | Native release |
| `caliper_sdk_mnist_install` | Native release |
| `caliper_shell_tests` | Native release |
| `caliper_shown_programs_tests` | Native release |
| `caliper_side_by_side_runs` | Native release |
| `caliper_side_chat` | Native release |
| `caliper_side_chat_app` | Native release |
| `caliper_side_chat_gpu` | Native release |
| `caliper_stores_tests` | Native release |
| `caliper_system_tests` | Build / linux, Build / sender, Native release |
| `caliper_tensor_bridge_tests` | Native release |
| `caliper_test_data_guard` | Native release |
| `caliper_theme_colors` | Native release |
| `caliper_theme_colors_script` | Native release |
| `caliper_thread_stacks` | Build / linux, Native release |
| `caliper_torch_tests` | DGX Spark |
| `caliper_ui_sliced_tests` | Native release |
| `caliper_ui_soak_tests` | Native release |
| `caliper_ui_soak_tests_long` | Native release |
| `caliper_ui_tests` | Native release |
| `caliper_ui_tests_long` | Native release |
| `caliper_ui_vector_tests` | Native release |
| `caliper_vulkan_graphics_tests` | DGX Spark |
| `caliper_vulkan_slot_acceptance` | DGX Spark, Local real model (Linux) |
| `caliper_wgsl_devices` | DGX Spark |
| `caliper_wgsl_host` | Build / linux, Native release |
| `caliper_wgsl_tests` | Build / linux, Native release |
| `caliper_widget_app` | Native release |
| `caliper_widget_surface` | Native release |
| `caliper_widget_surface_agent` | Native release |
| `caliper_widget_surface_gpu` | Native release |
| `caliper_workspace_tests` | Native release |
| `test_audio_engine` | Native release |
| `test_ui_audio` | Native release |
<!-- END generated reach tests -->

### System Differences

Port each behavior and its test to both macOS and Linux. If a package form, GPU call or OS service requires a difference, [declare the reason](../reference/system-differences.md#change-procedure). Remove the open row when the difference ends or has a reason. The check rejects a new name or a change of system in the open list, even if another row leaves.

Run `python -m tools.ci.system_differences` from the repository root. The command compares the full CTest lists and checks the open rows against the merge base with `origin/main`. Use `--base <commit>` for a different base. The check reads no test results.

### Inventory Update

Use a separate build folder for each configuration because the build options determine the test list. Install the [Linux build dependencies](setup-and-build.md#linux-training-build) and the Python build dependencies from `pyproject.toml`.

Configure the CPU build in a clean checkout without a local `.venv`. CMake can use that folder for extra builder tests. Set `TEST_PYTHON` to the absolute path of the test interpreter outside the checkout. Install `nanobind` in that environment because the CPU job builds the Python modules.

<!-- recipe -->
```sh
cmake --preset release-notorch -B build/linux \
  -DCALIPER_BUILD_PYTHON=ON -DPython_EXECUTABLE="$TEST_PYTHON"
cmake --preset release-notorch -DCALIPER_TOP_LAYER=compute -DCALIPER_BUILD_PYTHON=ON
```

For the release build, use the Linux configuration of the [local real-model gate](#local-real-model-gate). Add `-DCALIPER_BUILD_INSTRUMENTS=ON` and set `CALIPER_BUILDER_TEST_PYTHON` to the test interpreter. Keep the Secret Service headers available because CMake needs them for the keyring test.

On macOS, configure the release preset with the test interpreters and `CALIPER_BUILD_INSTRUMENTS=ON`. Set `CALIPER_PACKAGED_STAGED` to the staged app folder because the complete list includes the package tests.

<!-- recipe -->
```sh
python tools/ci/check_reach.py inventory cmake-build-release --profile macos --write
```

On Linux, use GNU for the release list. Configure the same release with Clang in `build/clang` because Clang supplies additional compiler diagnostics. The `clang` profile saves only the extra registrations.

Run the commands below from the repository root on Linux. The inventory command reads `ctest --show-only=json-v1`. It compares the compilation databases to identify the test sources that need a local gate. The CPU build omits such a source, or it compiles the source and registers no test of its target. The comparison reads the CPU registrations from the saved list, thus update that list first. For a test driver, the command arguments identify the executable and its CTest registration. Without `--write`, it compares the configured tree with the saved list.

<!-- recipe -->
```sh
python tools/ci/check_reach.py inventory build/linux --profile linux --write
python tools/ci/check_reach.py inventory cmake-build-notorch --profile sender --write
python tools/ci/check_reach.py inventory cmake-build-release --profile release --cpu-build build/linux --write
python tools/ci/check_reach.py inventory build/clang --profile clang --write
python -m tools.ci.system_differences
python tools/docs/bound_tables.py --write
python tools/docs/bound_tables.py --check
```

## Local Test Selection

The [CTest table](#ctest-selection) names the local gate for each test that needs a device or a package. Use a separate data folder for each run. For a GPU skip, repeat the named CTest entry on that platform with `CALIPER_REQUIRE_GPU=1`. Check the JUnit result for a pass.

On the DGX Spark, enable CUDA, Vulkan and `CALIPER_TEST_VULKAN_CUDA`. Set `CALIPER_ACCEPTANCE_PYTHON` to the test Python. Run `ctest --test-dir BUILD -L '^(spark|device)$' --no-tests=error --output-on-failure`. This gate includes the live reader, producer, [kernel comparison](#kernel-comparison-on-the-gpu), instrument surface, Vulkan and [device adapter](#device-adapter-conformance) suites. With CUDA LibTorch, it also checks the instrument adapter, C++ streams and slot reader. On the Mac, set `CALIPER_PACKAGED_STAGED` to the staged app folder and use `-L '^packaged$'` for the package tests.

The file `web/test/blueprint-e2e.spec.ts` drives the hidden app and its browser page. The `macos-release` job runs it. No hosted Linux job runs it, because the app on Linux does not start without a CUDA device. On a Linux machine with the NVIDIA driver, copy the WebAssembly views into `sdk/python/caliper/_web/` and run `npm run build:test`. Set `CALIPER_BIN` to the built app and `CALIPER_PYTHON` to a Python with PyArrow. Then run `npx playwright test --project=swiftshader test/blueprint-e2e.spec.ts` in `web/`.

Run `python -m pytest sdk/python/tests tests/acceptance tests/commands/interp -m "gpu or notebook or window or timing"` with the required device and test dependencies. Use the Spark for one CUDA device and the Mac for Metal. The Spark has one GPU. On a host with two CUDA devices, run `python -m pytest sdk/python/tests -m "gpu(devices=2)"`. These cases check labels from a different device. Set `CALIPER_WATCH_TIMING=1` for the watch benchmark. Run `python -m pytest tests/interface/headless` with the notebook environment and headless Chromium.

Each case that needs a GPU has the `gpu` marker. The hosted jobs also select cases with `gpu(hosted=True)`. These cases report a skip when the runner has no suitable device. A case that only CUDA can run names the device, as `gpu(device="cuda")`. The Reach report reads the marker to find the local gate of a case. A marker without a device is for a case that also runs on Metal.

## Local Real-Model Gate

The real-model suites are the CTest entries with the label `acceptance`. They run on `main` after each large merge, on a Mac with Metal and on a Linux machine with CUDA. When a suite fails on `main`, contributors fix the cause at once, before other work merges on top.

A pull request runs the suites that it touches before it merges, on at least one of the two platforms. It touches a suite when it changes what the suite covers: the producer, the live protocol, the renderer, the instruments of the MNIST demo or the app session. When it is not clear that a change leaves a suite alone, the pull request runs that suite. The text of the pull request says which suites ran, on which platform, and which suites did not run. A pull request that touches no suite, such as a documentation change, runs none.

The drivers wait with `AppWaits` in `tests/support/app_wait.py`. A wait ends when the expected state arrives, when the run fails, when the UI script stops or when the app ends. It has no time limit. If a wait continues, a notice on the standard error output names the wait, its last state and the last event of the app. The notice fails nothing, and the person who started the suite decides on the end. The notice of a wait for a browser page names the last step of the page. The files `browser-*.log` in the work folder of the entry hold all its steps and console messages.

The desktop drivers use the device that `caliper.examples.mnist.resolve_device("auto")` selects for the run. The shared helper in `tests/acceptance/platforms/desktop.py` checks the renderer that Caliper App reports at startup. On macOS the model uses PyTorch MPS and the app uses Metal. On Linux the model uses CUDA and the app uses Vulkan. The hidden app needs a desktop session on both platforms.

Only a machine without a GPU that a Caliper device adapter supports can skip an entry. When Caliper Py selects the CPU, the driver gives that reason and returns 77 to CTest. With `CALIPER_REQUIRE_GPU=1`, the same result fails the test. A missing dependency, a failed probe or an incorrect or absent renderer report fails the test.

The stock tests use the packaged runtime on macOS. On Linux they use the installed runtime or the test interpreter for a build tree. The offscreen test `caliper_vulkan_slot_acceptance` needs shared GPU slots on Linux. The signed app tests need a staged macOS package or its wheel.

On Linux a hidden window uses immediate presentation when its Vulkan surface supports it. A hidden X11 surface can take a second per frame with FIFO presentation. Visible windows and surfaces without immediate presentation use FIFO. The Spatial Robustness check waits for the grid result at the held model step.

[Hosted checks](ci.md#workflow-selection-and-merging) cannot prove this gate. The hosted Mac lacks a GPU for PyTorch. The hosted Windows, Linux and sanitizer jobs run no real-model suite.

Configure `CALIPER_ACCEPTANCE_PYTHON` with an interpreter that has the test dependencies and native Python modules. Build the WebAssembly views for the browser suites. [Setup and Build](setup-and-build.md) gives these steps. On the Mac, configure the release preset with this command:

<!-- recipe -->
```sh
cmake --preset release -DCALIPER_ACCEPTANCE_PYTHON="$PWD/.venv/bin/python"
```

On Linux, also pass the CUDA options and the CMake prefix of the installed Torch wheel, as [Linux Training Build](setup-and-build.md#linux-training-build) describes. The option `CALIPER_TEST_VULKAN_CUDA` adds `caliper_vulkan_slot_acceptance`:

<!-- recipe -->
```sh
torch_prefix=$(.venv/bin/python -c 'import torch; print(torch.utils.cmake_prefix_path)')
cmake --preset release -DUSE_CUDA=ON -DCALIPER_TORCH_DIR="$torch_prefix" \
  -DCALIPER_TEST_VULKAN_CUDA=ON -DCALIPER_ACCEPTANCE_PYTHON="$PWD/.venv/bin/python"
```

Then build and run the suites on either platform. Put the names of the suites in the pattern of the last command:

<!-- recipe -->
```sh
cmake --build cmake-build-release --parallel 6
CALIPER_REQUIRE_GPU=1 CALIPER_HIDDEN=1 CALIPER_TEST_NO_WINDOW=1 CALIPER_AGENT_OFFLINE=1 \
  ctest --test-dir cmake-build-release --output-on-failure -V --no-tests=error \
  -R '^caliper_(<suite>|<suite>)_acceptance$'
```

For a full run on either platform, replace the `-R` option with `-L '^acceptance$'`.

The MNIST instrument suites `caliper_mnist_agent_acceptance`, `caliper_mnist_ui_piece_acceptance` and `caliper_class_separation_acceptance` check real data in their panels and retained sources. Each fixture sets a history capacity of eight steps and fills it before the run pauses. The expected kept count comes from that capacity, and test comments identify the source. This check permits the live path to coalesce updates through its adaptive cadence.

The MNIST agent driver holds the model weights fixed for the three probe reads. The optimizer skips parameters without gradients while the run advances to the next GPU update. The filter ablation must change per-digit accuracy. After the driver clears the intervention, all ten values must match the baseline exactly.

## Environment Variables

<!-- BEGIN generated registry env CALIPER_DATA_DIR CALIPER_TEST_RUN CALIPER_AGENT_OFFLINE CALIPER_ACCEPTANCE_PYTHON CALIPER_BUILDER_TEST_* CALIPER_REQUIRE_GPU CALIPER_TEST_FORCE_NO_GPU -->
| Variable | Effect |
|---|---|
| `CALIPER_DATA_DIR` | Moves the entire [App-Data Folder](../reference/folders-and-environment.md#app-data-folder) for Caliper App, Caliper CLI, Caliper C++, Caliper Viewer, and Caliper Py. |
| `CALIPER_TEST_RUN` | Marks a process and its children as a test run, and blocks OS app-data access without `CALIPER_DATA_DIR`. |
| `CALIPER_AGENT_OFFLINE` | Blocks Caliper AI and Caliper Py from non-loopback model or network requests when non-empty and not `0`. |
| `CALIPER_ACCEPTANCE_PYTHON` | Names the Python interpreter with PyTorch and Caliper Py for acceptance and runner test suites. |
| `CALIPER_BUILDER_TEST_APP` | Names the `caliper` executable for the Caliper MCP test in `src/agent/mcp/tests/test_app_e2e.cpp`. |
| `CALIPER_BUILDER_TEST_PYTHON` | Names the Python interpreter with NumPy, PyArrow, and Caliper AI dependencies for builder CTest suites. |
| `CALIPER_REQUIRE_GPU` | Turns test skips without a GPU into test failures when equal to `1`. |
| `CALIPER_TEST_FORCE_NO_GPU` | Makes GPU test suites behave as if no GPU device exists when equal to `1`. |
<!-- END generated registry env CALIPER_DATA_DIR CALIPER_TEST_RUN CALIPER_AGENT_OFFLINE CALIPER_ACCEPTANCE_PYTHON CALIPER_BUILDER_TEST_* CALIPER_REQUIRE_GPU CALIPER_TEST_FORCE_NO_GPU -->

Set `CALIPER_DATA_DIR` for manual runs of test binaries and for `--hidden`. The file `src/core/cmake/CaliperOfflineTests.cmake` sets `CALIPER_TEST_RUN` and `CALIPER_AGENT_OFFLINE` to `1`. This blocks network model calls in the builder, runner and interpretability suites.

CMake reads the interpreter paths and the path to the app from its cache. The acceptance suites and `caliper_runner` need an interpreter with `caliper._netio`. The builder interpreter needs the test packages for `caliper-agent`. The `builder_mcp_app` test starts the specified executable.

The following values come from the CMake cache, CTest and the build workflow.

<!-- by hand: tests/CMakeLists.txt sets CALIPER_MATCH_REFERENCES in the ENVIRONMENT arguments of test rules. -->
| Variable | Value | Effect |
|---|---|---|
| `CALIPER_TEST_TIMEOUT_SCALE` | `1` | Default factor for older waits that use `caliper_test::scaled_wait()`. The script `tools/sanitizers/sanitize.sh` sets it to `4`. See [Old Tests](#old-tests). |
| `CALIPER_MATCH_REFERENCES` | `${CMAKE_SOURCE_DIR}/tests/support/match_references` | Sets the folder for saved reference images in match suites. |
| `HF_HUB_OFFLINE` | `1` | Stops Hugging Face Hub downloads during offline interpretability tests. |
| `CALIPER_REQUIRE_PARITY_APP` | `1` | Fails a comparison if the app output, a fixture or the WebAssembly views are absent. Without this variable, Playwright skips the comparison. |

The parity check applies to `draw_parity.spec.ts`, `session_page_parity.spec.ts`, `session_ui_parity.spec.ts` and `interp_pieces.spec.ts`.

## Fast Unit Suite

The `caliper_cli_tests` target checks instrument search, setup, demo management and command options. Process tests also use the app executable.

The command suites have separate executables. The `builder_piece_layouts` suite checks library layouts with the blueprint parser and the program compiler. The `builder_command_server` suite links the command server and the Caliper MCP client. The `caliper_live_wire_tests` suite checks live programs with the hub. The `caliper_shown_programs_tests` suite checks the programs of all instruments that the app window and a browser window show, with a link in place of the script.

The runtime build runs `caliper_piece_commands_tests` with the Luau compiler. It checks source locations and the full set of lint warnings. The compiler requires an explicit provider for each session and blueprint check.

The runtime targets include `caliper_instrument_host_tests`, `caliper_tensor_bridge_tests`, `caliper_layout_tests`, `caliper_live_camera_tests`, `caliper_live_wire_tests` and `caliper_loading_tests`. The loader and layout suites use different instrument fixtures. The loading suite checks the progress of a load, the waits that the views report and the state of the run on a loading card. The layout suite also checks display fonts, kerning and window bars.

The `caliper_jobs_tests`, `caliper_platform_tests` and `caliper_stores_tests` targets check the core services. The `caliper_workspace_tests` target checks file operations, staging cleanup and the workspace lock. In the `protocol` layer, `caliper_machine_budget_tests` checks the budget rules of `base` and `caliper_system_tests` checks the RAM probe of `platform` on a POSIX host. The `builder_subprocess` suite checks child processes. The `builder_command_server` suite uses the Caliper MCP client.

The feed test in `caliper_stores_tests` checks that a concurrent reader receives each sample once in sequence order. The writer signals each completed push. The reader checks the push count before each read. Thus, a push during a read causes another read.

The `caliper_instrument_tests` target checks Instrument ABI, the fixture host and the C++ wrappers. The `builder_programs` suite checks the sandbox without a host. The interface engine checks compiler diagnostics.

The `caliper_net_tests` executable checks wire frames, WebSocket traffic, hub scenes and memory pressure in the hub. Run it with `ctest --preset release -R '^caliper_net_tests$'`.

The app targets are `caliper_api_tests`, `caliper_hub_tests`, `caliper_audio_wire_tests` and `caliper_crash_guard_tests`. The API and hub tests use POSIX sockets.

The API page tests use a fixed clock for launch codes. Only the expiry tests advance that clock. Two tests control when the frame takes a request. One stops the server with a capture in the queue. The other ends the browser session before the frame takes the command.

`caliper_pages_tests` checks recent projects and the event log. `caliper_demo_workspace_tests` checks demo discovery, workspace updates and launch commands.

Use `ctest --preset release -L '^module$'` for the module suites below. Add `-LE '^long$'` to exclude the long cases. Use `-R` with a suite name to select one module.

The device cases have separate entries. The CPU entries exclude the doctest suite `gpu`. The entries `caliper_platform_tests_gpu` and `caliper_audio_wire_tests_gpu` hold the GPU lock. The audio case requires the POSIX live client.

<!-- by hand: This summary groups cases from the module suites, tests/commands, tests/interface and sdk/instrument/tests by subject. tests/install/abi_c_check.c checks the C headers. -->
| Layer | Coverage |
|---|---|
| Manifest | The parser accepts a valid manifest, rejects a missing or malformed field, validates the instrument id and ignores unknown keys. |
| Negotiation | The pre-load checks run in order: epoch, `min_host`, then required services, each with its refusal message. |
| Loader | The loader scans a folder, runs the `hello_world` instrument through its full lifecycle, tears down an old instance before a relaunch, checks the descriptor against the manifest, shows a missing binary as a failed card, and refuses a path-escaping id. |
| Crash guard | A fault or an exception in an instrument call is contained and reported, in the frame call and in a background job. The exception cases use `tests/support/fixtures/throwing`, a hand-written descriptor that throws across Instrument ABI, which the sugar would otherwise catch. |
| UI recovery | Caliper App unwinds its UI stack after an instrument fault leaves windows, plots, and style pushes open. |
| Frame watchdog | Three consecutive slow frames latch the flag, a good frame resets the streak, and the flag stays until a reset. |
| Services | Each service store and wrapper has its own tests: jobs, device, metrics, feed, artifacts, data and the tensor bridge. |
| Sugar | `CALIPER_INSTRUMENT`, the typed service wrappers, exception capture at the Instrument ABI edge, and a run at a `dpi_scale` of 2. |
| Instrument ABI | `test_abi.cpp` asserts that Instrument ABI structs are standard layout with `struct_size` first, and checks the epoch and every published table. |
| C compile check | `abi_c_check.c` includes every public header, newest first, in a C translation unit. A header that lacks its own includes cannot hide behind another one. |

The build makes the `hello_world` instrument and `throwing_instrument` first, because the loader tests load them from the build folder.

## Fixture Host

`sdk/instrument/testing/caliper/fixture_host.h` is a headless fake `CaliperHost`. It serves `caliper.log.v1` and returns `NULL` for every other service. A test can inject a table for any other service with `provide`. The fixture lets an instrument's logic and the sugar run without the UI. Only one fixture exists per process. The CMake target is `caliper::sdk_testing`. See [C++ Sugar](../instruments/cpp-sugar.md) for its use in an instrument's own tests.

## Pixel-Exact Graphics Suite

`caliper_gfx_tests` checks the path from a tensor to a texture and the scene core. It needs a graphical session because it opens a hidden window. The cases in `tests/interface/gfx/platform/gfx_tensor_bridge_mac.cpp` and `tests/interface/gfx/platform/gfx_tensor_bridge_linux_win.cpp` compare GPU pixels with a CPU reference.

The suite runs on the backend that the platform offers:

- Metal runs on macOS when a Metal device is present. It also covers the device paths, built from raw `MTLBuffer` allocations: the compute path for `f32` with a lookup table and for `u8` with 1 to 3 channels, the blit path for `u8` with 4 channels, stream-ordered updates, and imported allocations.
- Vulkan runs on Windows and Linux with the CPU-staged path. Cases that need CUDA hardware run only when a CUDA device is present. They cover direct updates, `alloc_shared` and imported allocations on both platforms. The Windows cases add the buffer path. The Linux cases hold a CUDA stream until the test opens it, thus they prove that no call waits for the stream, and they check the copy counters.

A change of the Vulkan code on Linux also needs one manual run with the Khronos validation layer. No CTest entry starts it. Set `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`, `VK_LAYER_VALIDATE_SYNC=1` and `VK_LAYER_ENABLE_MESSAGE_LIMIT=false`, because the layer otherwise hides each message after its tenth report. Then run `caliper_gfx_tests -tc="gfx/Vulkan*,gfx/Linux*"`. Compare each message with the [known false messages](platform-and-memory.md#messages-of-the-validation-layer). Each other message is a fault.

### Renderer Core Rows

The Metal rows check the graphics layer, colormap compute programs and library scene pieces.
The layer rows compare offscreen color, ID and depth targets with CPU expectations.
The colormap rows run `colormap_texture` from layer buffers and imported Metal buffers.
Each output texel must equal `map_f32_to_rgba8`.

The scene view rows draw protocol fixtures at 256 by 256 pixels.
The fixtures cover arrows, boxes, edges, lit and textured meshes, cameras, images and camera-space annotations.
Their expected images are saved PNGs in `tests/support/match_references/`.
The tests retain the pixel tolerances for edges, interpolation, transparency and lighting.
They do not execute the removed scene compiler.

The standalone suites compare `points@1`, `lines@1`, `arrows@1`, `path@1`, `boxes@1`, `mesh@1` and `surface@1` with saved images.
Their metadata records original camera matrices and pick identities where the fixture needs them.
A pick check reads the piece's ID target at the saved pixel and checks the expected item.
`tests/support/match_references/README.md` describes the reference source and update procedure.
The current renderer cannot write replacement references through these tests.

`web/test/scenes.spec.ts` checks that every scene fixture draws pieces, produces nonclear pixels and has no notes.
`web/test/draw_parity.spec.ts` compares the same scenes between the app and browser, including color, IDs and picks.
`caliper_scene_tests` checks the CPU scene model, camera, labels and frame-pick decode without a GPU.
`caliper_live_camera_tests` checks how the camera controller distinguishes a click from a drag and applies changes during a press.
[Graphics and Pieces](graphics-and-pieces.md#scene-core) describes the shared view code.

### Shader Tests

`caliper_shader_tests` (`src/gpu/shaders/tests/`), also under the `gfx` label, checks the shader programs of the graphics layer on Metal without a window:

- Every generated MSL program compiles on the default device.
- Every compute entry and checked pair of entries becomes a pipeline state.
- The colormap decided by integer keys matches `map_f32_to_rgba8` byte for byte on its boundary cases, with the compiler's fast math on and off.

`web/test/shaders.spec.ts` checks the WGSL of the same programs in headless Chromium on a default and a compatibility-mode device. [Graphics and Pieces](graphics-and-pieces.md#translator) describes the programs and their checks.

### Colormap Proof

The colormap by keys ([Colormap by Keys](graphics-and-pieces.md#colormap-by-keys)) is proved at three levels, on one set of boundary cases. `tests/support/shaders/colormap_cases.h` holds fourteen ranges, and for each its keys and their neighbors, special values and 65,536 random bit patterns.

- On the CPU, `caliper_colormaps_tests --test-case="colormap keys*"` compares the C++ decision of `src/gpu/colormaps/colormap_keys.h` with `map_f32_to_rgba8` on those cases. The cases `colormaps:*` of the same target check entries of each table and the range of the ids. `caliper_colormap_exhaustive` does so for all 2<sup>32</sup> inputs of each range.
- On Metal, `caliper_colormap_gpu_exhaustive` runs the generated `colormap_texture` through the layer, compiled as the layer compiles it, on the same 2<sup>32</sup> inputs of each range. It works in 256 chunks of 4,096 x 4,096 texels that it reads back and compares with the reference in up to 6 CPU threads.
- On the GPU, the `gfx/Metal colormap` rows above and the browser rows of `web/test/shaders.spec.ts` run the same cases through the generated programs.

Each exhaustive test makes 60 billion comparisons. The first takes about 16 seconds and the second about 30 seconds on an M-series Max, in under 10 MB and under 500 MB of resident memory. They are heavy jobs, so their ctest entries carry the label `slow` and skip unless `CALIPER_SLOW_TESTS=1`:

<!-- recipe -->
```sh
CALIPER_SLOW_TESTS=1 ctest --test-dir cmake-build-release -L slow --output-on-failure
```

`CALIPER_EXHAUSTIVE_RANGES=<n>` and `CALIPER_GPU_EXHAUSTIVE_CHUNKS=<n>` run only the first n ranges or chunks and then fail, and thus a small case shows the peak memory of a test before a full run.

The browser rows, and `sdk/js/tests/colormap.spec.ts`, which checks the TypeScript colormap of the Canvas 2D fallback, compare with vectors that the C++ generates. `caliper_colormap_cases <file>` writes the block, inputs and reference colors of each range, and `CALIPER_COLORMAP_CASES=<file>` passes them to Playwright, which skips those tests without it. The web workflow builds the same CMake target from `tests/support/shaders` without the desktop dependencies.

### Views Suite

`caliper_gfx_views_tests` (`tests/interface/gfx/gfx_points_view.mm`) draws the points view through an offscreen core.
It compares `points@1` with saved scene images in `tests/support/match_references/points_view/`.
The cases cover 2-D lattices, point sizes, subpixel positions, colormaps, categorical colors, selections and 3-D depth cues.
CPU, shared-storage and private-storage payloads use the same library piece.

A pixel with a uniform 3 by 3 reference neighborhood must keep that color.
At an edge, it can differ by one level from a color in that neighborhood.
Lattice center pixels also retain the CPU reference colors.
The interaction rows compare hover, click, rectangle and lasso results between CPU and device payloads.
They require a real pick and selection events, then compare the selected pictures.

### WebAssembly Views

The `openBlueprint` helper sets `globalThis.__caliperTestUiClock` before the page loads the module. The module reads this name unchanged in the release build. The fixed clock prevents a slow frame mark during a test draw. Input, animation and the scheduler still use the browser clock.

The finite slice tests in `web/test/ui_parity.spec.ts` control the browser clock separately. They advance it past the slice budget until the page reports Held. For a draw with an input, the test also waits for the bound source and the new snapshot. The clock then stays fixed within each frame until the piece publishes the result.

Before browser acceptance tests, run `python3 tools/package/build_wasm.py` from the checkout under test. The command installs the module and its JavaScript files in `sdk/python/caliper/_web/`. The app in `cmake-build-release/` serves those files to the browser by default. The `--no-copy` option leaves the previous installation in place.

The browser tests that draw on the backend of the module and read its targets need the test build of the module. Run `python3 tools/package/build_wasm.py --tests` for them. The test build links the objects of the module with the sources in `tests/interface/browser_module/`, and it stays in the folder `tests` of the module's build folder. Without it, these tests skip with the reason, and in CI they fail.

The WebAssembly views of Caliper JS draw through the WebGPU backend of the graphics layer. `web/test/wasm.spec.ts` checks it in headless Chromium on SwiftShader and on the machine's GPU, on a default and a compatibility-mode device.

- A frame of compute dispatches, a buffer-to-texture copy, an indexed quad and instanced draws with an ID target, depth and blending goes through the layer with its draw program already released. Every target read back through its asynchronous readback equals the CPU's expectation byte for byte.
- Two more frames check the refusals. The core refuses a draw that samples its own target, and a dispatch that WebGPU refuses is reported through the error scope of its submit.
- The same blueprint compares the fixed heatmaps and points, byte for byte, with a set of pictures saved from an earlier build, and the module itself compares every heatmap texture with `map_f32_to_rgba8`.

`web/wasm/README.md` describes these checks.

The Playwright tests of Caliper JS run in three projects of headless Chromium: `webgpu` on the machine's GPU, `swiftshader` on the SwiftShader software adapter, and `canvas2d` with WebGPU off. The WebAssembly views draw in the two WebGPU projects. The own views of the `<caliper-view>` element, written in TypeScript, draw with Canvas 2D in all three, because they have no WebGPU path ([Renderer Selection](../web/browser-elements.md#renderer-selection)).

- `sdk/js/tests/views.spec.ts` checks every kind of the element's own views against known data, the color of every cell, pixel and point included.
- `sdk/js/tests/edges.spec.ts` checks the color of every colormap edge case in both renderers.
- `sdk/js/tests/points3d.spec.ts` checks the 3-D box, default camera, depth cues and rotate toggle in WebAssembly and Canvas 2D. Four WebGPU cases also compare the initial and replaced payload draws through `points@1`.
- `sdk/js/tests/renderer.spec.ts` and `sdk/js/tests/fallback.spec.ts` check which renderer draws a view, with a stub of the loader of the WebAssembly views and without the loader.

Software WebGPU on SwiftShader runs slower than hardware WebGPU, thus two Playwright suites have guards for it. In `web/test/gpu_marks.spec.ts`, the lasso test draws 10,000 points on the `swiftshader` project and 1,000,000 points on hardware WebGPU. In `sdk/js/tests/edges.spec.ts`, `elementPixels` reuses the single PNG capture on `swiftshader` in CI when the element bounds and pixel grid match.

### Hidden Windows

`caliper_gfx_tests` and `caliper_export_tests` open their windows hidden and never show or focus them. The suites start GLFW through `tests/support/glfw_background.h`. On macOS this file selects the null platform of GLFW, whose windows are plain memory. The process then makes no window in the window server, shows no Dock icon and needs no login at the screen. One case in each suite checks the platform.

The Metal renderer makes no `CAMetalLayer` for a window that is hidden when the renderer starts. It draws the frames in its own texture and presents nothing. The same rule applies to Caliper App with `--hidden`. Thus these runs do not test the presentation of a frame.

These tests need a native window, because it is what they test:

- `sdk/python/tests/test_window_real.py` presents frames in a visible window. The variable `CALIPER_TEST_NO_WINDOW=1` skips it.
- `caliper_cpp_embed_tests` presents frames in the view of a host window, which is the window mode of the Caliper C++ view part.
- `caliper_mouse_latency_tests` sends native mouse events to a hidden window. It sets the activation policy to `NSApplicationActivationPolicyProhibited` around `glfwInit()` (`src/app/platform/background_process.h`), thus it has no Dock icon and no menu bar.
- `caliper_occluded_window_tests` draws into a native window that never comes on the screen. The window reports the state that the test sets. The test checks that the renderer asks for a drawable only while the window is visible, and that a capture always returns the present frame.

Caliper App also uses the background activation policy with `--hidden` or `CALIPER_HIDDEN=1` ([Hidden Window](../reference/cli.md#hidden-window)). Its hidden window is a native window. On macOS the app needs a login at the screen, and without one it stops at once with a message. The ctest entry `caliper_cli_app_hidden` (`src/app/api/tests/platform/test_api_posix.cpp`) starts the real app this way with `--api`. It uses every endpoint of [Caliper API](../agents/http-api.md) and checks that a capture is a PNG of the hidden framebuffer. It then closes the app with SIGTERM and checks that no process, file, or socket remains. CTest skips the entry if the machine has no GPU.

## Caliper C++ View Part and Live Streaming

`caliper_embed_tests` drives the Caliper C++ view part (`libcaliper`) as a third-party embedder would. The entry checks the refusal gates, the services and the log of a core with no canvas, and it needs no GPU. The entry `caliper_embed_tests_gpu` attaches an offscreen canvas, loads the `hello_world` instrument, pumps frames, reads pixels back, and shuts down.

`caliper_instrument_process_tests` checks the service proxies of an instrument process on macOS and Linux. The proxies must give the same runs, Arrow data, artifacts, log lines and jobs as the direct service tables. A child that exits must release its pending query.

On Linux with CUDA and Vulkan, `caliper_instrument_surface_tests` starts the instrument process and reads each pixel of its shared images. A test instrument shows a CUDA tensor and an imported allocation there.

`caliper_live_posix_tests` starts a separate producer and uses the shared-memory reader on macOS and Linux.
It checks discovery, slot claims, view replacement, detach and cleanup after producer death.
A viewer holds a frame while the test kills the producer. The viewer then reports the loss, the bytes of the frame stay, and no segment has a name.
It checks that a token has one producer and one viewer at a time, and that a fork child keeps no lock and no connection. It also checks malformed layouts, the limit of open files and Linux allocation failure. On macOS the reader uses Metal without a window.

The CPU reader in `sdk/python/tests/test_live_run.py` sends a heartbeat only when it receives a command. The CUDA slot tests check that the first heartbeat reached the session. Then the `demand` fixture keeps the reader active between commands. The age of the first heartbeat does not decide the result.

<!-- BEGIN generated systems registrations caliper_live_tests caliper_live_views_tests -->
| CTest Entry | System |
|---|---|
| `caliper_live_tests` | macOS |
| `caliper_live_views_tests` | macOS |
<!-- END generated systems registrations caliper_live_tests caliper_live_views_tests -->

These entries cover live streaming in one process with an offscreen core. See [Live Streaming](../python/live-streaming.md). Both check the copy counters of [Rendering](../instruments/rendering.md#copy-counters-and-frame-statistics) on every route:

- An MPS-style heatmap through the shared-memory session, and `MTLBuffer` payloads of every kind, count no copy in their frames.
- A CPU heatmap, image and points payload count their uploads.
- A network snapshot counts its copy into the slot, and series and histogram values count their copy at apply.
- Browser CPU-memory import counts one copy per buffer on a stand-in renderer with no GPU.

`caliper_live_views_tests` also checks that `CALIPER_METAL_STATS` records frame times, GPU times and updates by path, and `caliper_tensor_bridge_tests` checks the counts of the tensor bridge with its stub renderer. The live tests check the controls of the Caliper Net wire protocol (version 3.1) at three levels:

- The state of the live page on a scripted source: who may control, the rate of `set`, pending values, actions and selections.
- The native stream against a fake script.
- The run bar, drawn on an offscreen canvas and clicked through the ImGui input queue (`src/runtime/live/live_ui_driver.h`).

The CTest entry `caliper_run_controls` submits `run.pause`, `run.set_param` and `run.action` to a headless session. The test checks the requests at the script and the replies at the viewer through a hub in the test process. A read-only viewer sends no control.

The CTest entry `caliper_app_live_controls` starts the hidden app with a private stream link on standard input. The viewer sends Pause and receives a checkpoint while the app draws. A text parameter repeats the stream token. The test checks that the app redacts the control update and omits the token and private path from its output.

## Caliper CLI

The entries named `caliper_cli_*` (label `cli`) run the `caliper` executable as a user runs it, through `tests/commands/cli_run.cmake`. Each entry checks the exit code and the output. The entries run with `CALIPER_INSTRUMENT_PATH` unset and with `CALIPER_DATA_DIR` on a folder that must not exist after the run. This proves that the read-only subcommands create nothing in the app-data folder. `caliper_cli_new_builds` (labels `cli` and `sdk`) configures, builds, and tests the project that `caliper new` writes against the installed Caliper SDK.

`caliper_cli_shot_temp` and `caliper_cli_shot_data_dir` (labels `cli` and `shot`) run [`caliper shot`](../reference/shot-and-serve-commands.md#caliper-shot) on the `hello_world` fixture through `tests/interface/shot_run.cmake`. `caliper_png_check` checks that the image has the requested size and is not one flat color. The first entry runs without `CALIPER_DATA_DIR` and checks that the temporary data folder is gone and that nothing exists under `HOME`. The caches of the GPU driver go to a folder outside that `HOME`. The second entry runs with it and checks that the instrument's data folder exists and that no `imgui.ini` was written. Without a GPU both entries are skipped, unless `CALIPER_REQUIRE_GPU=1` makes the skip a failure.

Caliper has no fallback renderer ([No Fallback Renderer](../instruments/rendering.md#no-fallback-renderer)). Four entries check the refusals where the renderer cannot start, on any machine and with no GPU:

- `caliper_cli_app_no_renderer` and `caliper_cli_shot_no_renderer` run the hidden app and `caliper shot` with the test variable `CALIPER_TEST_RENDERER_FAIL=1`, which makes the start of the Metal or Vulkan renderer fail.
- `caliper_cli_app_renderer_gl` and `caliper_cli_shot_renderer_gl` run them with `CALIPER_RENDERER=gl`.

Each checks the message of its platform and exit code 1, and that the run left at most the empty data folder. The `embed/refusal` cases of `caliper_embed_tests` check the same for the Caliper C++ view part. `caliper_core_attach_canvas` returns 0 with the message in `caliper_core_last_error`, and `caliper_core_create` refuses `CALIPER_RENDERER=gl` with the message in the log of the embedder.

## Test Data Location

No test reads or writes your own app-data folder. ctest runs every entry with `CALIPER_DATA_DIR` on `test-app-data/` in the build folder and with `CALIPER_TEST_RUN=1`. The file that `caliper_offline_tests()` writes (`src/core/cmake/CaliperOfflineTests.cmake`) sets both, so an entry cannot forget them. Some entries replace that folder with their own:

- CTest sets `CALIPER_DATA_DIR` to a private folder under the build directory for each suite that opens the stores.
- Every command-line test has its own `CALIPER_DATA_DIR`.
- Every test that starts the hidden app, `caliper shot` or a producer gives that process its own folder.

`CALIPER_DATA_DIR` moves the entire app-data folder into the build folder. Stores, instrument data folders, `imgui.ini`, live session files, stream files, `api.json` files, and user instruments stay there. The Caliper Py tests (`sdk/python/tests/conftest.py`) set `CALIPER_TEST_RUN=1` and give every test a temporary `CALIPER_DATA_DIR`.

The app-data guard backs this up ([Folders and Environment](../reference/folders-and-environment.md#app-data-folder)). A test or hidden run that would use your own app-data folder stops at once with exit code 1, before it creates anything there. The guard applies to `--hidden`, `CALIPER_HIDDEN=1`, any `CALIPER_TEST_*` variable and any test binary, because each binary links `tests/support/test_run_marker.cpp`. A test binary that you run by hand, from a shell or an IDE, thus needs `CALIPER_DATA_DIR`, as ctest gives it.

`caliper_test_data_guard` (labels `cli` and `shot`, `tests/commands/data_guard_run.cmake`) runs the typical launches with `HOME` on a stand-in folder: the hidden app, `caliper_embed_tests`, `caliper shot` and `caliper.serve()`. It checks that each refusal happens and that nothing appears in the stand-in's app-data folder. A test that needs another root, such as the embedding tests of `CaliperCoreDesc.data_dir`, sets its own.

## Instrument and Adapter Tests

`caliper_torch_tests` tests the torch adapter in `sdk/instrument/include/caliper/adapters/torch.hpp`. It links libtorch and exists only when torch is enabled, which keeps the torch link cost out of the other instrument tests.

On CUDA, the suite forces an export failure after the pool maps a block. Each failed export must release the mapping, address range and allocation before the call returns. The registry must contain no entry for that block.

On Linux with CUDA, `caliper_pool_fallback_tests` hides the export operation from the pool. The pool must stay inactive, and Torch must still allocate a usable tensor. This case needs a separate process because the pool resolves the driver functions once per process.

## Package and Boundary Tests

The [Mac package jobs](ci.md#mac-package-checks) run `tests/install/acceptance_packaged_install.py`. The required job checks the archives, wheel and installer against `SHA256SUMS`. It checks the Caliper C++ package and its consumers. It also tests repeated installation in a clean prefix, demo management, setup, live MNIST and uninstall.

The full check also verifies the disk image checksum, signature and integrity. Step 7 mounts the image, checks the link to `/Applications`, copies `Caliper.app` and detaches the image. It tests First-Launch Setup, Settings, live MNIST and both uninstall modes on that copy. The local [package tests](#local-test-selection) still use the staged app.

`caliper_device_names` runs `python3 tools/boundaries/check_device_names.py` on the sources of Caliper Py and Caliper C++. It checks device kinds, framework names and vendor names. Only `caliper/_device.py` reads the DLPack device type in Python. A second dispatch site would need an edit for each new device. The registry check verifies the generated tables and public constructors. The device check excludes those tables, the upstream DLPack header and tests. The `caliper_device_names_script` suite checks the rule.

`caliper_sdk_install` (label `sdk`) proves that an instrument builds against Caliper SDK alone and cannot include `<caliper/embed.h>`. It installs the `sdk` component into a work folder and builds `tests/install/sdk_install_probe` and `examples/hello_world` with only `-DCMAKE_PREFIX_PATH` set. It runs the probe, checks the library and stamped manifest of `hello_world`, and fails if either build reads the source tree. It also builds an instrument that includes `caliper/embed.h` against every Caliper SDK target, and each build must fail. `tests/install/sdk_install_probe/run.cmake` holds the steps, and `CALIPER_SDK_PROBE_DIR` sets the work folder. See [Caliper SDK Package](../instruments/sdk-package.md).

`caliper_embed_install` (label `embed`) does the same for the Caliper C++ view part. It installs the embed component alone and checks the installed tree. On macOS it checks that the library exports exactly the C functions that `libcaliper` defines. It builds `examples/embed_host` against the install and runs it offscreen on a copy of the `hello_world` fixture. Without a GPU the run is skipped, unless `CALIPER_REQUIRE_GPU=1` makes the skip a failure. `tests/install/embed_install/run.cmake` holds the steps, and `CALIPER_EMBED_PROBE_DIR` sets the work folder. See [Caliper C++ View Part Reference](../cpp/embedding-api.md).

`caliper_theme_colors` (label `boundary`) runs `tools/colors/check_theme_colors.py`. The script fails if `src/runtime/ui/sternbild_theme.h`, `src/runtime/ui/sternbild_theme_colors.inc`, `src/runtime/ui/sternbild_theme.cpp`, or `src/runtime/ui/sternbild_fonts.h` holds a manual color literal outside the region marked `colours without a token`. Without explicit file arguments, the script also checks that generated theme and colormap files match `tools/colors/shared_colors.json`, like `python3 tools/colors/shared_colors.py --check`. `caliper_theme_colors_script` runs the tests of the script.

`caliper_host_names_no_instrument` (label `boundary`) runs `tools/boundaries/check_app_names_no_instrument.py`. The script fails if the `[instrument]` id or name of a manifest under `examples/`, or a window title that their sources pass to `ImGui::Begin()`, is a whole string literal in `src/` or `sdk/c/include/`. The script omits comments, test fixtures and the screenshot tool. The check permits no exception for the MNIST titles. CMake registers the test only when it finds Python 3.

## Builder Suites

With `CALIPER_WITH_BUILDER` on, the default except on Windows, the build also compiles the [headless builder modules](module-map.md#headless-builder-modules). CTest then runs those tests beside the tests of Caliper App. CTest names the module entries `builder_<module>`, such as `builder_blueprint`, `builder_loaders` and `builder_session`. Other entries run Caliper MCP (`caliper-mcp`), `caliper-acp-harness`, and `caliper-builder-host` as child processes against a stub agent. `builder_agent_py` runs the pytest suite of Caliper AI (`caliper-agent`). The command `ctest --test-dir cmake-build-release -R '^builder_'` runs only these suites.

The `builder_session` suite checks that `instrument.save` keeps the [guide](../instruments/manifest.md#instrument-guides) of the target manifest after an overwrite. It also checks that a new instrument does not inherit the guide. On macOS and Linux, `caliper_blueprint_instrument_session` checks that the loader reads the guide after a manifest rewrite.

The live scene tests in `caliper_blueprint_runtime_gpu` use the canvas renderer for captures. Its GPU queue orders each scene draw before the canvas reads the texture. A program can report `running` while the draw is still on the queue.

Two environment variables control the entries that need outside tools:

- `CALIPER_BUILDER_TEST_PYTHON` names an interpreter with numpy, pyarrow and the test dependencies of `caliper-agent`. Without it, the cases that run Python are skipped and say so.
- `CALIPER_BUILDER_TEST_APP` names a `caliper` executable. Without it, `builder_mcp_app` is skipped. With it, the entry runs `caliper-mcp` against that app.

The builder session in the app has its own entries. The entries that start the hidden app run with `CALIPER_AGENT_OFFLINE=1`. The hidden app takes scripted input through `CALIPER_TEST_BLUEPRINT_UI`.

An entry that needs the renderer of the hidden app checks the startup message for Metal on macOS and Vulkan on supported Linux builds (`tests/support/app_renderer.h`). It follows [GPU Tests](#gpu-tests) if the app reports no device. Other startup failures fail the test. A case that needs a tool of one platform does not start the app on the other platforms. It counts as not applicable there.

The File menu determines which builds register the following entries.

<!-- BEGIN generated systems registrations caliper_app_live_f4_stream caliper_app_save_new -->
| CTest Entry | System |
|---|---|
| `caliper_app_live_f4_stream` | macOS |
| `caliper_app_save_new` | macOS |
<!-- END generated systems registrations caliper_app_live_f4_stream caliper_app_save_new -->

<!-- by hand: CMakeLists.txt builds _app_live_cases by platform and cmake/CaliperModuleTests.cmake constructs test names. -->
| Entry | Coverage |
|---|---|
| `caliper_app_session, caliper_app_session_hidden` | The session in `src/app/builder/app_session.h`. The first uses a fake frame loop. The second runs a command script ([Workspace](../reference/cli.md#workspace)) that imports a CSV file, builds and saves a blueprint-based instrument and renders a panel, then checks the workspace and its journal. |
| `caliper_app_route` | The route of an outside agent against the real app, started with `--hidden --api --api-port 0 --api-token-file <file> --workspace`. It imports a Parquet file and a safetensors file, builds, saves and opens the three-panel instrument, and captures a non-blank frame through Caliper API. Then it runs `caliper-mcp` and `caliper shot --launch` against the app. |
| `caliper_side_by_side_runs` | Two hidden apps side by side, each with its own data folder, workspace and managed run of `src/core/runner/tests/stand_in_run.py`. The first run stops and its app closes while the second run continues, and the second run ends at its own stop. The entry runs on macOS and Linux with the Python of `caliper_runner`. |
| `caliper_app_live_entropy, caliper_app_live_capture, caliper_app_live_home_keeps, caliper_app_live_second_stream, caliper_app_live_drop, caliper_app_live_f4_stream` | The landing screen and live page of the hidden app and the case "plot attention entropy per layer while it trains" (`tests/interface/test_app_live.cpp`). The case for F4 and F5 needs the File menu. `caliper-attention-producer` is a test tool with its own hub and no torch. The entries cover stream attach and detach, a second stream, a second session of one hub, Home from the live page, dropped files, and a capture of the live page. |
| `caliper_app_save_open, caliper_app_save_close, caliper_app_save_new, caliper_app_save_dialog` | Save, discard and cancellation before a new instrument, a tab change or a window close. The cases for F3 need the File menu. An old answer cannot affect a replacement draft. The frame can continue while a save waits for the workspace lock. |
| `caliper_app_restore` | A second app process opens the project. The client checks the unsaved edits and both history stacks through undo and redo. |
| `caliper_app_launch_agent, caliper_app_launch_reply` | A launch from the origin `mcp` or `agent`, through `POST /v0/instruments/{id}/launch` and `app.launch`. A launch over unsaved changes returns `PENDING_APPROVAL`. The test checks both MCP tokens and retrieves the decision with the private connection token. |
| `caliper_widget_surface, caliper_widget_surface_gpu, caliper_widget_surface_agent, caliper_widget_app` | The inline surface of Caliper AI (`src/app/builder/inline_chat_surface.h`), headless, offscreen, with the real `caliper-agent` on a scripted model, and in the hidden app. The app checks the preview commit, key isolation and exit at the prompt or preview. It also checks the tag of each cause that keeps the agent from its start. The agent entry skips without `CALIPER_BUILDER_TEST_PYTHON`. |
| `caliper_agent_settings_app` | A change of model revokes the agent’s access in inline chat. The next prompt starts a new agent. This entry needs `CALIPER_BUILDER_TEST_PYTHON`. |
| `caliper_chat_tests, caliper_side_chat, caliper_side_chat_gpu, caliper_chat_pane, caliper_side_chat_app` | The chat suite checks the names of the chat states without a chat. The side chat suites check agent calls, approvals and access to the API. The hidden app checks the journal, undo, permission files and live sources while the frame thread draws. It also checks the cause that the conversation gives when the app cannot write the API file of the agent. |
| `caliper_builder_pane, caliper_builder_pane_gpu, caliper_builder_app` | The builder pane runs headless and offscreen with `caliper-builder-shot`. The hidden app checks project changes, browser access and API commands during draw. |
| `caliper_approval_cards, caliper_approval_cards_app` | The approval cards (`src/app/builder/approval_cards.h`): Approve, Deny (`command.denied`), cancellation, conflict and destructive commands, then the same through the real `caliper-mcp` and `CALIPER_TEST_APPROVALS`. |

In `caliper_app_live_entropy`, a client checks the tensor shapes and reopens a saved instrument after another instrument starts. The client decodes the PNG files from `capture.frame` and `panel.render`. In `caliper_app_live_capture`, the capture for a script must show both views and leave the bars out. The case `caliper_app_live_second_stream` checks both replacement and refusal. After a refusal the catalog must still identify the first stream.

## Overhead Targets

A measured overhead share or throughput is a reported measurement, and no test passes or fails on it. The test prints the value with its target in one line, such as `overhead share 0.0187 (target 0.02): digit_bars`, and adds a line that starts with `warning:` on a miss (`sdk/python/tests/overhead_targets.py`). A test fails only when the measurement is missing or not valid. The two targets are product budgets from [GPU Programs](../agents/gpu-programs.md): an overhead share of 0.02 of the training step while views attach, and a throughput of 95 % for a watched run. A slow computer thus never fails a test.

## Instrument Acceptance

The ctest entry `caliper_instrument_acceptance` (`tests/acceptance/instruments/driver.py`) is the instrument acceptance test. It runs `sdk/python/caliper/examples/mnist.py` with `--mode app` and `--print-lr`, where `caliper.watch` publishes the model graph and optimizer learning rate. It starts the hidden app on the stream of the script and `caliper-mcp` as a child, and it sends `tests/acceptance/instruments/transcript.jsonl` through Caliper MCP tools. The agent creates a blueprint, a scene panel bound to `live:model` and a slider bound to `param:lr`, and it changes `lr` after an approval card. The test then waits for the line of the script that shows the new rate at its next step. Last, a call of `events_wait` for picks must be held, and it must return the pick on `fc1` with the panel id, the entity and the item index.

The driver waits for output lines, events and published state. It needs PyTorch, torchvision and the native sender `caliper._netio`. The tool `tools/package/build_netio.py` builds the sender in `sdk/python/caliper/`. The driver puts `sdk/python` on `PYTHONPATH`.

The hidden app takes the input of the test through `CALIPER_TEST_UI` and the decisions on cards through `CALIPER_TEST_APPROVALS`. The app reads both only with `--hidden`. The table lists the steps that the blueprint page adds to `CALIPER_TEST_UI`.

<!-- by hand: The step names and arguments come from the blueprint comment at line 35 of src/runtime/live/live_ui_driver.h. -->
| Step | Meaning |
|---|---|
| `panel <id>` | wait until the open blueprint's scene panel &lt;id&gt; draws its live scene |
| `pick_panel <id> <fx> <fy>` | a pick at the fraction (fx, fy) of the scene panel's content (BlueprintPage::pick_scene), once the panel draws its live scene |
| `held [<kind>]` | wait until a call of events.wait waits on the event ring (a long poll), with a kind one whose filter takes events of that kind |
| `drag_panel <id> <fx0> <fy0> <fx1> <fy1> <frames> [left|right|middle] [stale]` | once the panel draws its scene, a drag with that button (left without one) across its content from (fx0, fy0) to (fx1, fy1), fractions of it, one move each frame for &lt;frames&gt; frames; each frame logs the time since the frame before and what the panel drew: "drag &lt;k&gt; ms &lt;time&gt; &lt;the probe of scene_probe&gt;". With `stale`, as a window that got no cursor moves before the press: the pointer was last seen at (fx1, fy1), and the press at (fx0, fy0) comes through the platform's callback (platform_button) |

For example, `pick_panel <id> 0.5 0.5` requests a pick at the center of the scene panel's content.

The `macos-release` job supplies the interpreter through `CALIPER_ACCEPTANCE_PYTHON`. It builds the WGSL compiler and `caliper._producer` for the GPU programs. [CI](ci.md) describes the reports for each entry.

## Hosted Runs Acceptance

The ctest entry `caliper_hosted_runs_acceptance` (`tests/acceptance/hosted_runs/driver.py`) is the hosted runs acceptance test. It starts the hidden app with no script and `caliper-mcp` as a child. The driver copies `sdk/python/caliper/examples/mnist.py` and `tests/acceptance/hosted_runs/infer.py` into a throwaway workspace and sends `tests/acceptance/hosted_runs/transcript.jsonl` through Caliper MCP tools. The model runner of the app starts and stops the scripts as managed runs. The test also verifies that `run_fork` refuses with `run.fork_unavailable`.

The test waits for events and published state. It uses the `hosted_runs` and `acceptance` labels. The training and inference scripts use the same device selector.

The inference script runs until the driver sends `run_stop`. Each forward pass gives the managed run a checkpoint. The driver waits for the step to increase before it requests a stop. Then it checks that the process exits and leaves no child processes.

## GPU Programs Acceptance

The ctest entry `caliper_gpu_programs_acceptance` (`tests/acceptance/gpu_programs/driver.py`) is the GPU programs acceptance test. It starts the hidden app with no script and `caliper-mcp` as a child, and it runs `sdk/python/caliper/examples/mnist.py` as a managed run. The WGSL sources of the programs are the files `grid.wgsl`, `heat.wgsl`, `writer.wgsl` and `slow.wgsl` in `tests/acceptance/gpu_programs/`. The piece `grid_material` that the agent writes is the manifest `material_piece.json` with the files `material_derive.wgsl` and `material_draw.wgsl`. The file `tests/acceptance/gpu_programs/transcript.jsonl` sends the steps through Caliper MCP tools.

The agent adds a geometry program over the weight `fc1.weight` and a pixels program over `fc2.weight`. Then it writes the piece `grid_material`, whose derive half places a point for each of the first 512 values of `fc1.weight` where the geometry program places it, and whose draw half colors each point from orange to yellow by its value. Its first version has a typo in its draw half: `piece.update` must refuse it with `program.compile_failed` and a message that names `draw.wgsl`. The corrected version goes into the workspace, and `program.create` places it in the scene panel with `fc1.weight` bound. Both halves must compile, the derive half must run in the script and the draw half must draw a resource version. Both must stay inside their budgets: the instance must still run, with a cadence `every` of at least 1 and the memory of each half within its limit. The driver takes a capture of the empty scene, one with the geometry, one with the image panel and one with the piece, and it compares them by counts of pixels, not by eye. The geometry must change at least 300 pixels of the empty scene. The piece must give at least 50 yellow pixels in the lower left quarter of the frame, and at least ten times the count of the capture before it. A program that declares the model tensor writable must fail with `program.writes_input` and must not appear in `program.status`. A program over its `time_ms` must give a `program` event of change `warned` with the code `program.slow_pass`. It must continue to run and draw with an `every` above its `every_min`, while the step of the run keeps growing. Later, an image panel shows the view of the program `slow`, and the capture `slow-badge` shows the Slow badge with the median pass time of the program on that panel. `program.status` must report a cadence `every` of at least 1, a last pass time and the memory in use. Then the test waits until the geometry program has a new measurement of its `overhead_share` from the passes after this step. A share above its target of 0.04, the budget of the cadence, gives a warning. A share that is missing or invalid fails. The test does not assert a value of N.

The driver ablates `fc1` directly through Caliper MCP with `intervene_set` and clears the ablation with `intervene_clear`. The mean of five losses during the ablation must exceed three times the mean before the ablation. After the driver clears the ablation, the mean must fall below half of the mean during the ablation. The driver takes the SHA-256 of the app, of `caliper-mcp`, and of each file of Caliper Py before and after, and the lists must be equal. Last, no process that the driver started may be alive, by its pid. The test waits on events and published state, never for a fixed time.

The driver stops the run with `run_stop`, and the length of the run must not decide the result. Thus the driver computes this length from the steps of the transcript. It counts each pass that a step waits for as the largest `every` of a program (`limit.program_every_max` in `registry/limits.toml`), and it adds the training steps of the other waits. When a new kind of step waits for a pass or for training steps, add it to `steps_of_waits` in the driver. The driver and the CTest entry have no time limit. A wait that never gets its fact writes a notice with its state. If the wait needs a further training step, it fails at the end of the run with a text that names the finished run.

The entry has the labels `gpu_programs` and `acceptance`. It needs NumPy, the native sender, `caliper._producer` and the WGSL compiler library. Set `CALIPER_BUILD_PYTHON=ON` to build the producer module. Set `CALIPER_WGSL_FROM_SOURCE=ON` to build the compiler library with Rust.

## Programmable Graphics Tests

Pieces have tests at several levels. Each refusal that [Pieces](../agents/pieces.md#refusals) lists has a case at the level of the runtime that gives it.

<!-- by hand: src/core/CMakeLists.txt constructs module test names. CMakeLists.txt, tests/CMakeLists.txt and tests/runtime.cmake register the graphics tests. -->
| Level | Entry | Coverage |
|---|---|---|
| Builder | `builder_programs, builder_blueprint, builder_commands, builder_session, builder_mcp, caliper_piece_commands_tests` | The names, files, imports, hash and layouts of a piece, the manifest checks with one case for each code, the composers of both halves, the codec and validator of the blueprint, the piece commands with their pins and undo steps, the command table, and the resources of `caliper://library/` (`src/compute/programs/tests/`, `tests/commands/test_piece_commands.cpp`) |
| Draw runtime | `caliper_gfx_draw_tests` | In `src/runtime/draw/tests/`, `test_draw_passes.cpp` checks pass order and resource versions on the recording backend. `test_draw_programs.cpp` checks program validation and memory use. `test_draw_completion.cpp` checks frame budgets, warnings and stops. `test_draw_selection.cpp`, `test_draw_text.cpp` and `test_key_mask.cpp` cover picks, labels and key masks. `test_draw_host.cpp` checks when a program can draw. `test_draw_runtime.cpp` checks panel feeds, camera conflicts and resource lifetime. |
| Metal rows | `caliper_gfx_tests` | The cases named `gfx/Metal pieces` (`tests/interface/gfx/platform/gfx_pieces_mac.cpp`). The field draws as the CPU reference of its fragment, the arcs draw instanced and additive with an ID for each arc and the bloom of their glow, a slow pass warns on its program while both programs of the view keep drawing, a compute pass of the draw half feeds an instanced draw with state, reset and depth, and the scene view draws its programs after its scene. The case of the slow pass draws until the warning arrives, because a real GPU can report a time within the budget for one frame. `test_draw_completion.cpp` checks the count of frames with given times |
| Derive half | `caliper_producer_tests, caliper_producer_gpu_tests` | The derive half in the producer runtime on Metal: passes in order with the contents kept, clears and counters, read-only tensors, bounds, sizes, slow passes, long passes waited to GPU completion, failed command buffers, device loss, a rebind and a texture |
| Library piece | `caliper_points_match` | The piece `points@1` against saved Metal images and original pick identities, including the live points view depth cues (`tests/interface/points_match/`) |
| Host | `caliper_blueprint_runtime, caliper_blueprint_runtime_gpu` | The `programs` cases: the item map gives the fields and the index of an item and refuses an item past the count, the text table gives a label at each valid anchor, and a piece in a scene panel is picked at its pixel, writes a select state and places its labels |
| Python | `sdk/python/tests/test_programs_pieces.py` | The facade of the script: an instance installs, the derive half runs and publishes RESOURCE, a draw half relays to a viewer, the backlog of RESOURCE frames stays bounded, a viewer gets the first chunk of a pass with the pass or skips the pass, a version above 8 MiB goes in parts that come back whole, each part only while the viewer's queue has room, a piece that publishes 64 MiB at every pass keeps its overhead share, and a pass above 128 MiB per buffer, 256 MiB per texture or 512 MiB in total stops the program with `program.resource_too_large` |

The wire frames have golden files and codec tests in all three languages, as [Wire Golden Frames](#wire-golden-frames) describes. The folder `tests/support/fixtures/wire_v3/v3_2` holds the frames of PROGRAM for an instance of a piece and of RESOURCE, and the invalid frames that each codec refuses.

### Piece Path

The ctest entry `caliper_piece_path_acceptance` (`tests/acceptance/piece_path/driver.py`) follows one piece through the whole path. It starts the hidden app with no script and `caliper-mcp` as a child, and the model runner starts `sdk/python/caliper/examples/mnist.py` in a throwaway workspace. The driver writes the workspace piece `row_norms` with `piece_update`. Its derive half reads the weight `fc1.weight` and writes the norm of each row, and its draw half draws one bar for each row with an ID. The driver then creates an instance of it in a scene panel with `program_create`.

The driver waits for the event `compiled` of both halves and checks each step by state, not by eye:

- The status of the instance has the kind `piece`, and the hash that the script runs equals the hash of the pin.
- `program_read` gives the elements of the newest version, and each element has its row index and the norm of that row. A later version and the step history hold at least two versions, and a read at an older step gives the version that was newest then.
- The `draw` object of the status is `running` with a `resource_step`, and the panel gains at least 2,000 blue pixels against a capture of the empty panel.
- `selection_set` with `program` and `item` gives the fields of row 5 and a `pick` event. The linked selection then marks the bar, which adds magenta pixels.

The driver writes `empty`, `drawn` and `picked` to `tests/piece-path-captures` in the build folder. The entry has the labels `pieces` and `acceptance`. It needs the same modules as the [GPU programs test](#gpu-programs-acceptance).

### Programmable Graphics Acceptance

The ctest entry `caliper_programmable_graphics_acceptance` (`tests/acceptance/programmable_graphics/driver.py`) is the acceptance test of programmable graphics. It starts the hidden app with no script and `caliper-mcp` as a child, and the model runner starts `sdk/python/caliper/examples/mnist.py` as a managed run. The driver sends the tool calls of an agent that has only Caliper MCP tools, builds the MNIST probe instrument from the pieces of `tests/acceptance/programmable_graphics/pieces`, and writes the calls it sent as `transcript.jsonl` into its work folder.

1. It hashes the app, `caliper-mcp`, and Caliper Py.
2. It opens a blueprint file of a foreign colleague with an inline piece. The program of that piece has the state `review`.
3. It starts the run and pauses it while the agent builds. `piece_list` of the library holds `points@1` and the four library modules, and `piece_show` of `points` has a draw file.
4. `piece_check` accepts both `digit_ring` and `confusion_grid`, and `piece_update` writes them as version 1.
5. The agent creates the scene panels `digits` and `matrix`, the programs `digit_bars` and `confusion_view`, the loss and accuracy curves, the chart `class_scores` of the per-digit series and a button that pauses the run, and sets the layout with `layout_set`. The blueprint holds no entity. Before the run resumes, both halves of both programs give the event `compiled`.
6. `program_read` of `digit_bars` gives the ten digit metrics. Captures of `digits` and `matrix` differ from their empty captures in at least 2,000 pixels.
7. As training progresses, probe accuracy rises well above uniform chance while the loss falls, and `cursor_set` scrubs between the first kept step and the live step.
8. `selection_set` on a digit column gives the event `pick` with `digit`, `total`, `correct`, `errors` and `accuracy`. The state `digit` equals the picked digit, and the capture of `matrix` changes.
9. After accuracy settles, the driver pauses the run and ablates `fc1` with `intervene_set`. Advancing single steps drops probe accuracy near random chance, and clearing the intervention restores accuracy.
10. `run_fork` refuses with `run.fork_unavailable`, shows no card, and starts no child run.
11. A slow copy of `digit_ring` whose fragment pass loops (`burn_fs`) states a `draw.frame_ms` of 0.1 ms, the least that a piece can state. It is written as a piece and placed in a panel of its own. The event `warned` names the program, and its warning has the code `program.draw_over_time`. The place of the warning is a draw pass, or `draw` on a GPU that needs more than 250 ms for a frame. Both programs keep drawing, and the step of the run still rises.
12. The `overhead_share` of each derive half is printed with its target of 0.02. A share above 0.02 gives a warning, and only an absent or invalid share fails.
13. After the run stops, no process that the test started is alive, and the SHA-256 of the files has not changed.

The driver waits for events and published state. The entry has the labels `programmable_graphics` and `acceptance`. It needs torchvision, the native sender and the producer module. The captures go to `tests/programmable_graphics-captures` in the build folder.

### Draw Parity

The folder `tests/interface/draw_parity/` compares Caliper App and Caliper Web on the same frame. A fixture holds two instances, `attention_field` and `ring_arcs`, as PROGRAM frames and one RESOURCE frame for each, thus no training runs. `caliper_draw_parity_tests` checks what needs no GPU: the frames, the decode with the hash of the pin, the packed params, the refusals of the module, and an install of each program on the recording backend. `caliper_draw_parity_app` draws the fixture with the draw runtime of the app on Metal into a folder of the build. It exits with 77 and prints the reason when no Metal device exists.

The browser side is `web/test/draw_parity.spec.ts`. It draws the same frames with the [test build](#webassembly-views) of the WebAssembly module in headless Chromium. Both sides run the same draw runtime, `caliper_draw::DrawRuntime`, on the same data. Thus each program of the browser must give the same count of draw records and the same sum of instances as the app. The app writes these counts into `app/counts.json`. If the app drew and this file is missing, the test fails.

The test then compares the color and the ID targets with the files of the app. An interior pixel has one ID in its 3 by 3 neighborhood in both images. It must have the same ID and the same color in both images. The color rule accepts two pixels when their CIELAB difference ΔE*ab is at most 2.3 and their alpha is equal. `web/test/color.ts` converts sRGB to CIELAB with the sample code of the W3C CSS Color Module Level 4. The reference white is the D65 white of sRGB for both colors.

The value 2.3 is the just noticeable difference of ΔE*ab in Section 6.2 of a survey by Mokrzycki and Tatol. The survey is "Colour difference ΔE - A survey", Machine Graphics and Vision 20(4), 2011. It attributes the value to Nickerson and gives no measurement of its own. On a correct tree, the largest ΔE*ab of an interior pixel outside the bloom is 1.548 on SwiftShader and 0.751 on WebGPU. A difference of one level in each channel never gives more than 1.932.

The bloom of the glow target is a special case. The arcs go into the glow target at half size, and one renderer can cover a texel that the other renderer does not cover. The bloom then spreads that texel over its neighborhood. Thus an interior pixel in the bloom of the app with a ΔE*ab above 2.3 counts as an edge pixel of the glow target. On SwiftShader, 392 of the 45,283 bloom pixels of `tower_arcs` are above 2.3, up to 24.9. WebGPU shows no difference in the bloom, and the draw counts check the passes of the bloom exactly.

An edge pixel may differ. The test counts the edge pixels that differ and take neither side, together with the bloom pixels above 2.3. It reports their share of the image, but it does not check it. The test prints the count of pixels off the background and the count of pixels with the ID of the program. It prints the counts of the app in `app/report.txt` beside them, but it does not check them.

A second case sends the draw halves over a connection as PROGRAM and RESOURCE. The scene view `tower` of the module must draw each program of its panel with the counts of the app. It must also refuse the bad programs. The test prints the count of pixels in the colors of the arcs. It checks only that this count is above 0, which means that the arcs are visible. Without the app side, each program of the panel must give more than 0 draw records, because no count of the app exists.

A third case compares the scene fixtures that `caliper_scene_parity_app` draws with the library pieces. The fixtures are the lines of `scene/report.txt`, and each line must start with `drawn`. The same color and ID rules apply, and a pixel without the ID of a piece is an edge pixel. A pick at each point of the app must give the hit of the app. The number of picks is the exact number in the files of the app. The test reports the largest gap of a picked position and the largest difference of the pixels with the ID of a piece, but it does not check them.

Each test records its figures in the file `parity-metrics-<test>-<project>.json`, in the shots folder and in `CALIPER_DRAW_PARITY_CAPTURES` when it is set. The test also attaches the figures as `parity-metrics` and prints them in one line that starts with `metrics`. The file holds the counts that the test checks and the values that it only reports. These values are the shares of edge pixels, the ID cover gap, the gap of a picked position and a histogram of ΔE*ab. In CI, the job summary shows the `metrics` lines, and the artifact `macos-parity-metrics` holds the files.

The test runs in the `macos-long` job with the browser on SwiftShader. It waits on a written frame and never on a fixed time.

### Instrument Page Parity

`web/test/session_page_parity.spec.ts` compares the MNIST probe dashboard with the native app. The recording in `tests/interface/draw_parity/dashboard` supplies the data and `tests/interface/draw_parity/pieces` supplies the workspace pieces. CTest runs `caliper_draw_parity_dashboard_app` to draw the fixtures on Metal. It saves the active and paused dashboard and the covered instrument. Each capture has the `page.snapshot` answer that supplies its data.

The browser applies each snapshot to the WebAssembly module. For the active dashboard, it copies the canvas during the same task as the module's draw. Each program must run at the recorded step with the same draw and instance counts as the native app. Each program's frame count must increase by the number of module frames since the last diagnostic update. The test also compares layout rectangles, tab labels, and the text and bounds of scene labels.

`web/test/session_ui_parity.spec.ts` compares captured UI pieces with `caliper_ui_parity_app`. It replays the recorded clicks, wheel input, and drag on the browser canvas. It compares healthy, interaction and vector panels before and after input. It also compares the error card and its reported error. The comparisons check the widget bounds and local states from the native report.

Both comparisons apply the same color and alpha rule to interior pixels in each region. Both hosts draw text with ImGui, and the tests include text pixels. The tests report edge differences and the share of identical pixels. The `macos-long` job keeps these metrics and the failure captures.

### Dashboard Viewer Acceptance

`caliper_dashboard_viewer_acceptance` opens the app's Viewer link in headless Chromium. The hidden app manages a live run of `sdk/python/caliper/examples/mnist.py` on the selected GPU. The dashboard uses the workspace piece `digit_ring` in one scene panel and the inline piece `confusion_grid` in the other.

The test runs both browser projects, `webgpu` and `swiftshader`. In each project, both programs must run, and each panel must contain at least 500 pixels that differ from its background. The test counts those pixels in the same task as the module frame. After the app opens another blueprint, the test checks the saved dashboard's banner and panel states.

The driver (`tests/acceptance/programmable_graphics/viewer_driver.py`) needs the app, Caliper MCP, NumPy, PyTorch, torchvision and the native sender and producer modules. It also needs Node, the web packages, headless Chromium and the WebAssembly views in `sdk/python/caliper/_web/`.

The [local real-model gate](#local-real-model-gate) gives the GPU requirements for both browser entries. Use this command for the dashboard viewer.

<!-- recipe -->
```sh
CALIPER_REQUIRE_GPU=1 ctest --test-dir cmake-build-release \
  -R '^caliper_dashboard_viewer_acceptance$' --no-tests=error --output-on-failure -V
```

### Browser Session Acceptance

`caliper_browser_session_acceptance` uses the dashboard viewer driver with `--session`. It starts the hidden app and a live MNIST run on the selected GPU. It uses the app Open in Browser action for each Chromium project, `webgpu` and `swiftshader`. `CALIPER_TEST_OPEN_URL` supplies each link to the driver.

The test checks one successful launch code exchange and removal of the token and the instrument id from the page address. It checks successful `page.snapshot` reads from origin `ui`. It requires the page to send no other command. Each project must draw both programs and show at least 500 non-background pixels in each scene panel.

The final project presses another tab of the page. The test requires the cover until the instrument is complete and another successful snapshot in the same session. It also requires that the app window shows the same tab. Then the app window presses its first tab, and the page must follow. The driver and browser verifier are `tests/acceptance/programmable_graphics/viewer_driver.py` and `tests/acceptance/programmable_graphics/viewer_page.mjs`.

The entry has the same prerequisites as [Dashboard Viewer Acceptance](#dashboard-viewer-acceptance). It has the labels `programmable_graphics` and `acceptance`. It uses the `gpu` and `mnist` resource locks and sets `TIMEOUT 0`.

```sh
CALIPER_REQUIRE_GPU=1 ctest --test-dir cmake-build-release \
  -R '^caliper_browser_session_acceptance$' --no-tests=error --output-on-failure -V
```

### Browser Run Again Acceptance

`caliper_browser_run_again_acceptance` (`tests/acceptance/demo_run_again.py --browser`) uses the MNIST demo of the app and the page of **Open in browser**. The page stays open while the app starts a second run with **Run Again**. The page keeps its cover until the first complete frame of that run. In each frame of the run, the step in the run bar of the page is not below the newest kept step. Each answer to the page with newer data also has a newer version of the tab, and the age of a panel belongs to a step that the panel shows. The trail of the probe ends at the step of its logits.

Then the test presses each tab of the page, and the app window must open its instrument. After that, the app window opens each instrument, and the page must follow. For each instrument, both windows must have the same run, step and range of kept steps. At the end, the test presses **Run Again** in the page and approves the card there. The card must name the Python of the app, and the third run must have the arguments of the second one. Then the test presses **Stop** in the page, and the script must end by itself.

At the end, the test draws a 7 with the mouse on the pad of Stroke Evidence in the page. The app window paints the stroke, and the model evaluates it. The test reads this evaluation from the app window, and the page must show the same evaluation. `web/test/session_page_pen.spec.ts` checks the pad of the page in detail, without an app.

## Instrument Building Acceptance

The ctest entry `caliper_instrument_building_acceptance` (`tests/acceptance/instrument_building/driver.py`) is the acceptance test of instrument building. It starts the hidden app with no script and `caliper-mcp` as a child, and it runs `sdk/python/caliper/examples/mnist.py` with `--watch-activations` as a managed run started by `run_start`. The driver builds an instrument on that run with Caliper MCP tools only. It approves the cards through `CALIPER_TEST_APPROVALS` and moves the learning rate slider through `CALIPER_TEST_BLUEPRINT_UI`, which waits for files that the driver writes.

The driver checks each part by state, events and panel data, not by eye:

- A scene panel holds a terrain from the `surface` operator over `live:fc1.act`. The row count in `panel_data` increases as the model trains. The command `panel_render` draws the terrain and the loss line offscreen with the native graphics backend.
- The entry of `live:fc1.act` in `catalog_list` has the warning of the shared cadence, which says how many steps apart the view updates and why.
- A pick on the terrain through `selection_set` gives a `pick` event with fields and writes the state `unit`. The version and the values of the heatmap that reads the state through a reference change.
- A narrower `window` range state leaves terrain rows whose `x` values stay inside the window.
- The transport holds the cursor at an earlier kept step of the activation source, which the terrain's rows show. The heatmap and the terrain state that step, and the series panels hold no later step. One step back, the cursor can stand at a step that only the loss keeps, and the heatmap and the terrain then show their newest value at or before it. Then the cursor is live again.
- Updating state `measure` changes the values of the heatmap, and updating state `palette` changes at least 500 pixels of a render of the terrain at a held step.
- The bound text renders in a text panel. A text panel gives the bound value and not the formatted string. Thus the driver checks the three inputs: the step of the cursor, the unit and the value at that step.
- The blueprint holds a threshold line and a marker in a series panel, a band and a marker, and a layout that uses shares and a minimum. The data of a panel gives no rectangles of placed labels, so the driver checks that the annotations exist and that the threshold changes a render. It does not check that labels avoid each other.
- A person's drag changes `lr` in the run, and `intervene_set` and `intervene_clear` ablate `fc1` and release it.
- A source from `live:fc2.act` with a `surface` step runs as the program `operator.head_surface.0` in the script, draws as an entity and is removed again.

The driver reads the step of each terrain row from its `x` value. The shared cadence can change the gap between steps. The second render needs a new row and at least six distinct steps. The narrow window removes the first and last steps. The cursor hold and the step back each remove one more row. Two rows remain for the surface.

The driver reports the time from the first tool call to the first render with terrain rows. It compares SHA-256 values for the app, `caliper-mcp`, and each file of Caliper Py before and after the test. It also checks that each child process exits.

The entry has the labels `instrument_building` and `acceptance`. It needs PyTorch, torchvision, NumPy, the native sender `caliper._netio` and the producer module `caliper._producer`.

## Interpretability Suites

The interpretability suites in `tests/commands/interp/` use deterministic fixtures with no downloads. They cover model probes, transcoder dictionaries, publication leases, text parameters, and the interpretation service. If the process exceeds its memory budget, the hosted loader must stop before the backend can allocate weights.

Use this command for the offline suite. When MPS is available, `test_backend.py` also runs its small model fixture on MPS.

<!-- recipe -->
```bash
PYTHONPATH=sdk/python CALIPER_AGENT_OFFLINE=1 CALIPER_TEST_RUN=1 HF_HUB_OFFLINE=1 \
  pytest -q tests/commands/interp -m "not local_model and not gpu" --strict-markers
```

Two integration suites in `tests/commands/interp/` also run in the macOS `Build` workflow after native binaries compile. `tests/commands/interp/test_native_capability.py` checks `caliper._netio` interpretation capability negotiation, and `tests/commands/interp/test_command_sidecar.py` drives `caliper-interpret-command-host` (`tests/commands/interp/command_host.cpp`) and `caliper-mcp` over the live command sidecar.

The piece suites in `tests/interface/interp_pieces/` verify `attribution_graph@1`, `token_strip@1`, `logit_bars@1`, and `heat_grid@1`. `caliper_interp_piece_contracts` and `caliper_interp_hover_tests` run on the CPU without a GPU. `caliper_interp_piece_gpu` renders those pieces on Metal, exits with code 77 when no Metal device exists, and feeds `web/test/interp_pieces.spec.ts` for browser parity checks.

The instrument page cases in `web/test/interp_pieces.spec.ts` open snapshots from the native GPU tool. The layout cases check labels before and after a viewport resize. The hover case finds the feature discs by color and compares their count with the fixture in `hover.json`. The fixture gives one disc for each node of kind 1, except the selected node, which has a lighter color. The test moves over two discs and clicks one to check the hover label, local pick, and selected state. It checks that the browser sends only reads.

The runner subprocess suite `src/core/runner/tests/test_inference_entry.py` checks `caliper.interp._entry` prompt isolation, parameter precedence, and invalid launch flag refusal on the CPU.

## Device Adapter Conformance

Run `ctest --test-dir cmake-build-release -L "^device$" --no-tests=error --output-on-failure` after you build `caliper_device_tests`. CMake adds a case for each adapter in the build. The suite checks the probe, tensor offset, copy policy and read order. It also checks anonymous storage and the identity of a buffer device. Registered storage must accept a tensor only while the device maps its memory. An adapter without registered storage must report that refusal. The Mac runs the same suite for Metal. The GPU skip rule applies if the runner has no device for an adapter. The DGX Spark submits a device copy on a separate CUDA stream. The test checks the bytes after the completion event. The claim must survive the completion event until the reader releases it. The suite checks that a failed file reservation cannot create a named segment. On Linux, `caliper_device_refusal_tests` replaces the CUDA driver with a stand-in that refuses the primary context. It checks that the reason names the driver call and its result, and it needs no device. `caliper_device_cuda_tests` checks the tensor views and the kernels of the CUDA adapter. Its device cases need `CALIPER_TEST_VULKAN_CUDA=ON`. A producer and a reader exchange data through a named segment. They wait for publication and the reply through pipes.

A separate build adds one adapter folder and one registry row for a private device kind. The production generator supplies its enum, device table and folder list. Both builds use the same lookup and conformance code. A request without a device kind must fail when two adapters match. The same checks prove that the `host` adapter retains an alias and the test adapter keeps a copy.

## GPU Tests

On Linux, a context refusal report includes `MemAvailable`, `MemFree` and `Cached` from `/proc/meminfo`.
The test also requests the process IDs and memory use of compute clients from `nvidia-smi`.
The test collects these values when it reports the refusal. They do not change the test result.

The cadence tests in `sdk/python/tests/test_programs.py` and `sdk/python/tests/test_programs_pieces.py` wait for the pass count and the first cost or overhead sample. Completion marks can coincide. Then the cadence needs another cycle to measure the step time. The test for a split resource also waits for the last part before it checks the data.

The slow pass test uses the reported costs from the [GPU Programs](../agents/gpu-programs.md) example. A median of 9 ms against a request of 4 ms reduces the rate. The GPU still runs the program and the test checks each publication.

A suite that needs a GPU must not report success when it finds no device. `tests/support/gpu_skip.h` defines the skip convention shared by the graphics, embedding, live, Blueprint runtime, torch, match, and interpretability GPU suites, including `caliper_gfx_tests`, `caliper_producer_gpu_tests`, `caliper_embed_tests_gpu`, `caliper_torch_tests`, `caliper_live_tests`, and `caliper_live_views_tests`.

A test case that finds no device skips, prints the reason, and increments the skip count. When the executable finishes, it prints a summary line:

<!-- output: A GPU test executable such as caliper_gfx_tests, through CALIPER_GPU_TEST_MAIN. -->
```text
[caliper-tests] skipped 49 of 49 test cases: 49 no GPU, 0 not applicable on this platform -> exit 77 (ctest: Skipped)
```

When a suite skips at least one case for lack of a GPU and has no failures, it exits with code 77. `tests/CMakeLists.txt` registers 77 as `SKIP_RETURN_CODE`, so CTest marks the suite `***Skipped` instead of `Passed` while keeping its own exit code at 0. Cases that never apply on the current platform, such as CUDA cases on macOS, count as not applicable and leave the suite `Passed`. Run CTest with `--verbose` to view summaries of passing suites.

On macOS, each CTest entry that can open a device holds the CTest lock `gpu` (`RESOURCE_LOCK gpu`), and each case that needs the device counts a missing one through `gpu_skip.h`. The lock keeps two such entries apart, and it also tells which entries to leave out while another program needs the GPU.

Use the macros in `tests/support/gpu_skip.h` when you add a device test:

- `CALIPER_SKIP_NO_GPU(why)`: Counts the skip, prints the reason, and returns. Fails the test when `CALIPER_REQUIRE_GPU=1`.
- `CALIPER_SKIP_NOT_APPLICABLE(why)`: Counts a platform-inapplicable case and returns without a change to the exit code.
- `CALIPER_NOTE_NO_GPU(why)`: Counts the skip and prints the reason without an early return, for cases that must clean up first.

End every GPU test binary with `CALIPER_GPU_TEST_MAIN()` instead of `DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN`. A bare `MESSAGE` followed by `return` reports the suite as passed even when zero assertions ran. Set `CALIPER_REQUIRE_GPU=1` on machines or CI lanes that must provide a GPU. Set `CALIPER_TEST_FORCE_NO_GPU=1` to exercise the skip path locally on a GPU machine.

## Test Hooks

Both scripted drivers accept `press <control>`. For example, `press bar:save` activates Save when the page draws it in the enabled state.
The control handles the press in that draw.
The step uses no rectangle or pointer event. For a text field, use `press <field>` before `type <text>`. Use `key <chord>` for a keyboard shortcut.
The launch of the MNIST demo starts no run. `press page:run` starts it, and the same name gives the control after a run ends, when its label is **Run Again**. `press page:stop` stops a live run.
If the app refuses a scripted MNIST launch or run, the blueprint driver stops with `MNIST launch refused`.

A `press` step waits while the app has open work, and it stops the script when the app is at rest without the control. The rule is `ControlPress::answer()` in `src/runtime/ui/control_press.h`, and both drivers use it. The app is at rest when all of these facts are true after a draw:

- The app has no open work.
- ImGui holds no input of the script and no popup that it did not draw yet.
- The draw shows the same page, controls and work as the draw before it.

The rule reads no clock and counts no frames. A panel piece draws on a worker, and the worker reports the controls of each frame that it publishes. Thus a panel is open work for a control with the prefix `ui:`, until two of its frames in sequence have the same controls. Both frames must start after the end of the other open work. A stopped panel and a panel with an error are not open work.

The error names the step and the control. If the page does not have the control, the error also names the controls of the page. If the page draws the control, the error says what holds it back: it is disabled, outside the visible area or behind another window.

`open_work()` in `src/app/builder/open_work.h` lists the open work. When the open work of a waiting step changes, the log names the step and the work, for example `press page:run: waits for the open of an instrument`.

<!-- by hand: The function open_work in src/app/builder/open_work.h collects the conditions from AppWork, AppSession, JobsTray and the blueprint page. -->
| Open Work | Owner |
|---|---|
| The job, with its label | The Jobs tray, which shows the jobs of the app and of the session |
| A command job, a queued command | The command jobs and the command queue of the session |
| The command script | `AppSession`, for the script in `CALIPER_COMMAND_SCRIPT` |
| A page change | `CaliperApp`, which leaves a page after the frame |
| The layout of the page | The page and its Jobs tray |
| The open of the workspace, of a project, of an instrument or of a stream | `AppSession` and `CaliperApp` |
| The preparation of the files of a demo, as the open of a project, while no save question is open | `CaliperApp` |
| The list of recent projects | The worker that writes the list |
| The start of a run | `CaliperApp`, from the press of Run until the run is attached or ends |
| The stop of a run | The runner, from the press of Stop until the process of the run ends |
| A request of the agent settings, a setup action | `AgentSettings` |
| The check of the Python of a demo | `DemoFeatureProbe` |
| The page cover | The blueprint runtime. It holds only a control that the page draws |
| The panel, with its name | The worker of the panel, for a control with the prefix `ui:` |

Add each new kind of work that can change the controls of a page to this list and to `open_work()`. Without it, a step can stop too early.
A live stream, a training run, an agent and an open approval are not open work, because only something outside the app ends them. If a control comes with such an event, wait for the event before the `press` step.
App work that never ends keeps the step open. The log then names that work.

Separate steps with `;`. Wait for a published state, such as `page blueprint`, `pane focus rows` or `state paused`.
Use `catalog <id>` to wait for a live source in the session catalog.
An agent, a run or another process can supply the target of a step. The drivers wait for that target without a time or frame limit.
They log each reason for the wait once per step. A missing or invalid required word stops the script before the wait.
The blueprint driver still accepts `patience event` in older scripts. This step has no effect.
The `chat` steps require the Builder. Without it, the driver reports that the app has no side chat.
Each driver reads the state from the last complete draw because a command can end before the next input pass.
Keep pointer steps such as `click`, `menu`, `drag` and `select` in interface tests of input.
A pointer step can depend on layout because the Jobs tray can move a target between draws.

In the blueprint driver, the pointer of a `drag` step follows its target, because a command of another client can move a panel or a pin during the drag.
The step reads the place of the target in each frame, releases the button there and logs the point. If the target disappears after the press, the script stops.
Do not use a target that moves with the pointer, because the step then does not end. A point of the dragged item itself is allowed, because the step keeps its place from the press.

A test that starts the app reads the end of a step from the output of the app. Both drivers print a line with the prefix `[ui]` after each step. If the script stops, the last line starts with `[ui] stopped`. The app also prints a line after it writes each of these files:

- The API file: `[api] Instruments in a browser: ` on standard output.
- The results of `CALIPER_COMMAND_SCRIPT`: `[session] script done: ` on standard error.
- The link of Open in browser in `CALIPER_TEST_OPEN_URL`: `[ui] pressed page:browser` on standard error.

Wait for the line, and then read the file. The pipe keeps each line from the start of the app. A file watch can start after the write, and then the test waits without an end.

In the live driver, `click`, `set` and `toggle` wait for an enabled control on the run bar. For example, Pause needs a checkpoint. If the source refuses control, the script stops with the reason from the tooltip. The draw that takes the last input decides the result because the control can change after the pointer moves.

Use `disabled <control>` to check an expected refusal. For example, `disabled pause` checks Pause after the bar receives the controls. If the control is disabled, the driver logs the reason and continues. If the control is enabled or absent, the script stops with an error.

Several test-only environment variables control scripted UI input, approval decisions, Python checks, and frame logging. The user page [Folders and Environment](../reference/folders-and-environment.md) omits these hooks:

- `CALIPER_TEST_UI` and `CALIPER_TEST_BLUEPRINT_UI` accept scripted interaction grammars defined in `src/runtime/live/live_ui_driver.h` and `src/app/builder/blueprint_ui_driver.h`. `CALIPER_TEST_BLUEPRINT_UI_SHOTS` saves captures from scripted blueprint UI steps (`src/app/builder/blueprint_ui_driver.h`).
- `CALIPER_TEST_APPROVALS` reads decision lines (`approve`, `deny`, `session`, and `always`) defined in `src/app/builder/approval_cards.h`.
- `CALIPER_TEST_OPEN_URL` intercepts browser opens in app tests (`src/app/application/api.cpp`), and `CALIPER_AGENT_TEST_SCRIPT` supplies scripted agent turns (`src/app/builder/agent_settings.h`).
- Python suites read `CALIPER_TEST_NO_WINDOW`, `CALIPER_REQUIRE_WEB_VIEWS`, `CALIPER_PY_LIVE_APPLY`, and `CALIPER_THROWING_WHERE`.
- `CALIPER_FRAME_LOG=<file>` records per-frame telemetry from a visible or hidden app (`src/app/shell/frame_log.h`). It writes a header row and appends one tab-separated row per frame with frame number, timestamp, frame and work durations, waits, focus, input events, pointer state, and active scene camera drag state. Logging stops after 20,000 lines and performs zero work when unset. The `occluded` column uses 1 for a window with no visible part, 0 for a visible part and −1 for unknown coverage. Linux reports 1 when GLFW reports a hidden or iconified window. It leaves coverage unknown for a mapped window because GLFW supplies no cover state.
- `tools/package/fetch_wasm.py` reads `GITHUB_TOKEN` or `GH_TOKEN` to download CI artifacts.

The frame log includes a `sources` column with JSON for each UI panel. It reports the displayed step, scene resource step, cursor step, live mode, and the loading, empty, partial, and held-frame flags. The flag `held` is true when the panel kept its last body and published no new one. The flag `marked_other_step` is true when the panel marks its frame as one of another step than the step of the cursor. The cursor value follows the frame commit, thus a UI cursor write can advance it before the next displayed frame. These values distinguish an upload wait from a slow complete frame.

### Load Stage Log

Set `CALIPER_LOAD_LOG` to a file beside the frame log. The app and its local Python run append to this file.
An unset variable disables the clocks and file writes. Use a new file for each app session.

Each line contains seven tab-separated fields. They are the stage name, item, start time, end time, model step, process ID, and thread ID.
Both times use nanoseconds from the same machine's monotonic clock. A step of `-1` means the stage has no step.
The item identifies an instrument, piece, panel, or source. Stages can overlap.

The table describes the log entries that `tools/bench/bench_load.py` uses for its tab switch report.
Each `view.*` entry marks a change in the state of the visible panels.
The benchmark calculates `viewer.rebuild` and `run.wait` from the log. Only the report contains these two intervals.

<!-- BEGIN checked load_stages intervals -->
| Stage | Interval |
|---|---|
| `instrument.open` | The instrument command on the session thread |
| `instrument.read` | Workspace file read |
| `instrument.parse` | Manifest or blueprint parse |
| `instrument.validate` | Blueprint validation |
| `viewer.show` | Runtime replacement |
| `viewer.draw` | First panel draw after an open |
| `viewer.rebuild` | The benchmark combines the first open, runtime replacement and panel draw. It counts each overlap once. |
| `luau.check` | Strict check for one piece |
| `luau.compile` | Bytecode compile for one piece |
| `shader.create` | Creation of the native shader library |
| `pipeline.create` | Creation of a render pipeline on a cache miss or creation of a compute pipeline |
| `gpu.upload` | Preparation and upload of source data to GPU buffers or textures, and ImGui texture uploads |
| `gpu.upload_wait` | Wait for the uploads of a pending frame |
| `source.transfer` | From the local producer snapshot stamp to receipt in the viewer slot |
| `gate.decision` | The panel checks its required sources at the cursor |
| `view.loading` | The view starts to wait for data |
| `view.unavailable` | The view reports unavailable data |
| `view.ready` | The visible panels become ready |
| `view.error` | The view shows an error card |
| `view.empty` | The view has no visible panel |
| `first.frame` | From runtime replacement to submission of the first complete frame |
| `run.install` | Installation or replacement of a program or piece on the producer |
| `run.compile` | Shader preparation and device compile |
| `run.warmup` | From program creation to the end of warm-up |
| `run.first_publish` | From program creation to the first accepted output |
| `run.inventory` | The installed program IDs after an installation or removal |
| `run.wait` | Time from the instrument open or tab switch until all required programs publish their first output. The time is zero if the tab needs no new output. |
<!-- END checked load_stages intervals -->

The log also records `run.step` at each producer checkpoint with the pass count of each active program.
The tab switch report omits this stage.

A paused run can bypass warm-up. A retained source can reach the view without a new publication.
Only compare transfer times when the producer and viewer use the same clock.

## Test Runs

The three native presets build tests. The two release presets also supply CTest commands. Use the build directory for a Debug test.

<!-- recipe -->
```bash
cmake --preset release
cmake --build --preset release
ctest --preset release
```

A CTest label selects a specific group:

- `gfx`: `caliper_gfx_tests`, `caliper_gfx_views_tests`, `caliper_shader_tests`, `caliper_wgsl_metal`, and match suites.
- `torch`: `caliper_torch_tests`.
- `cli`: Command-line tests.
- `shot`: `caliper shot` runs.
- `sdk` and `embed`: Package install probes.
- `boundary`: `caliper_host_names_no_instrument`, `caliper_theme_colors`, `caliper_theme_colors_script`, `caliper_device_names` and `caliper_device_names_script`.
- `builder`: Builder module suites and app-session tests.
- `interp`: Interpretability piece contract, layout, hover, and GPU tests.
- `wgsl`: Runtime WGSL compiler C tests (`caliper_wgsl_tests`), and on Linux the CUDA kernels on the processor (`caliper_wgsl_host`) and on the GPU (`caliper_wgsl_devices`).

For example, `ctest --test-dir cmake-build-release -L gfx` runs only the graphics suites. To test external instrument builds against an installed Caliper SDK, run `tools/package/build_instruments_against_sdk.sh <core build folder> <work folder> [instrument folder...]`. To check on macOS that Windows translation units include no macOS-only or POSIX-only headers, run `python3 tools/boundaries/check_windows_includes.py --build cmake-build-release`. CI runs the full matrix on macOS and Windows. See [CI](ci.md).

## Kernel Tests on the Processor

`caliper_wgsl_host` proves the CUDA output of the WGSL library without a GPU. The script `tests/commands/wgsl_host/host.py` translates each compute program of `programs.toml`. It compiles the texts for the processor with the address sanitizer and the undefined-behavior sanitizer. The prelude has no condition on the compiler, and the header `tests/commands/wgsl_host/host_cuda.h` supplies its CUDA names on the processor. One thread stands for each invocation, and each buffer ends where memory without access starts. The test has four parts:

- **Text:** the generated part of each kernel holds only the functions, types and names of the prelude interface. A pointer, a cast or an intrinsic function fails the test.
- **Defined results:** `expected.json` holds the words that `defined.wgsl`, `bounds.wgsl` and `row_norms.wgsl` must write. Each value comes from the rules of WGSL and not from a run. A number with a decimal point is one `f32`, and the result must have its bits. Three numbers are the smallest, the expected and the largest `f32` that WGSL permits for the operation. The script `tests/commands/wgsl_host/expected_f32.py` calculates them with mpmath from [Floating Point Accuracy](https://www.w3.org/TR/WGSL/#floating-point-accuracy) in the WGSL specification. When you change an `f32` case, change the script and run it. The test `tests/commands/tools/test_wgsl_devices.py` fails if `expected.json` differs from the calculation.
- **Runs:** each program runs with three sets of inputs. One set has only very short buffers. A report of a sanitizer or a changed input fails the test.
- **Control:** the same texts run without the bounds check. A sanitizer must report each program in the list `controls` of `expected.json`. If one of them gives no report, the inputs no longer reach beyond its buffers, and the clean run proves nothing.

When you add a program, add it to `programs.toml`. The test writes the programs with a report to `reports.json` in its output folder. If the new program is there, add it to `controls`.

## Kernel Comparison on the GPU

`caliper_wgsl_metal` runs the cases of `tests/commands/wgsl_host/expected.json` on Metal, through the graphics layer that the app uses. It uses the same WGSL sources, input words, workgroup counts and result checks as the CUDA suite. The Mac and Linux read the same file. Neither device supplies the expected values for the other.

Two programs of that file run only on Linux. WGSL leaves the words of `defined.not_a_number` open, because the conversion of a NaN to an integer gives an indeterminate value. The program `defined.wrong_on_metal` holds the operations that Metal gets wrong, and its comment gives the reason for each one. When a new version of Naga or of macOS corrects an operation, move it to a program that Metal runs.

The Linux suite also generates one program for each ordered pair of six integer operators. It prints the seed for repeat runs. Each program runs on the processor with the sanitizers, on CUDA and on Vulkan. All bits of the three results must agree.

`caliper_wgsl_devices` runs the same programs and inputs on a GPU, once as CUDA kernels and once through Vulkan. The script is `tests/commands/wgsl_host/devices.py`, and the program `devices.cpp` in the same folder uses the graphics layer for both backends. The program writes a pattern to 64 bytes behind each buffer and checks it after each run. Both backends must also give the results of `expected.json`, and the kernels must not change an input.

The comparison between the two backends has one rule for all programs. Integers must have equal bytes. The script reads the type of each word from the SPIR-V of the program, and the list `F32_BITS` names the buffers that hold the bits of an `f32` in integer words. Numbers of the type `f32` follow the accuracy that WGSL permits:

- Two values can differ by five units in the last place, because WGSL permits an error of 2.5 units in each division.
- Two values can differ by 2^-11, the permitted error of `sin` and `cos`.
- A value below the normal range is equal to zero. A program can test such a value, and then both results are correct. Thus the inputs hold no `f32` below the normal range.
- Two NaN values are equal.

The items of a program with `atomicAdd` are a set, because that function gives their places in any order. Five kernels of the set have no Vulkan result. The compiler of the NVIDIA driver ends the process on `surface-derive`, and the SPIR-V writer refuses `bounds.atomic_output` and `bounds.atomic_exchange`. The program `defined.groups` has 128 threads on its third axis, and Vulkan on this GPU permits 64. WGSL leaves the words of `defined.not_a_number` open. The test compares these five kernels with their host form, which is the same text on the processor, by the same rule.

## Chat Captures

`caliper-chat-shot` is a development tool, and the install does not include it. It draws an instrument with the blueprint runtime beside the side chat on the offscreen canvas. It writes a PNG at each state of a scripted conversation with a stub agent.

```bash
caliper-chat-shot --workspace <dir> --agent <stub agent> --out-dir <dir> [--size WxH] [--prefix NAME]
                  [--frames N] [--review on|off] [--mcp PATH] [--inputs DIR]
```

In an empty workspace, the tool builds the instrument from `run42_metrics.parquet` and `attn.safetensors` in `--inputs`. Without `--inputs`, it writes `data/run42_metrics.csv` and `data/attn.safetensors` itself. It starts Caliper API on `127.0.0.1` and runs the agent as a custom command with the name "Stub agent".

The states are `1-empty`, `2-turn`, `3-permission` (`3-approval` with `--review on`), `4-done`, `5-exited` and `6-no-agent`. Each state goes to `<prefix>-<state>-<W>x<H>.png`. The tool prints one JSON object with the files, the conversation items, the panels of the open blueprint and the result of a check for the agent's `panel.create` in the journal.

## Windows Coverage

The socket tests of the WebSocket layer, the hub, and Caliper API do not run in the Windows CI lane. The network source that `--url` attaches through exists on macOS and on Linux builds with Vulkan, not on Windows. The code of `serve`, `build`, `--api` and `--url` compiles on Windows, but no test runs it there.

## Wire Golden Frames

The script `generate.py` in `tests/support/fixtures/wire_v3` writes the golden frames of that folder with `sdk/python/caliper/_wire.py`. The test `sdk/python/tests/test_wire.py` makes sure that the writer gives the same bytes again.

The [metadata schemas](code-conventions.md#generated-files-and-manual-mirrors) describe JSON fields. The frame format specifies the binary sections. The test `sdk/python/tests/test_wire_metadata.py` compares the output of the Caliper Py encoder with the schemas in its package. It uses the golden frames and additional examples for optional fields. It checks the keys of each message and rejects undeclared keys in the output. An incoming frame from a newer peer can contain extra keys.
