# CI

Caliper uses GitHub Actions to check code, documentation and packages. The table lists each workflow and its main inputs. The workflow files give the full path filters.

## Workflows

The merge queue tests a commit before it reaches `main`. Interpretability, Shaders and WGSL Library also run in the queue. Each uses its push paths to select the tests of a merge group. A push that lacks a passed merge group is a fallback push. Only a fallback push repeats the merge checks. [Cache Transfer](#cache-transfer) describes the work on a verified push.

Build checks the disk image on each push that starts it, even after a successful merge group. Deploy Pages keeps its own triggers and deployment checks.

<!-- BEGIN checked build workflows -->
| Workflow | File | Triggers | Scope |
|---|---|---|---|
| `Boundaries` | `.github/workflows/boundaries.yml` | Pull requests, merge groups and pushes to `main` | Checks [source boundaries](#source-boundaries), [test design](testing.md#design-checks) and [unused code](#unused-code). |
| `Build` | `.github/workflows/build.yml` | Pull requests, merge groups, pushes to `main` outside docs-only paths, and manual runs | Builds and tests Caliper App, Caliper Py, builder, and Caliper SDK targets on macOS and Windows. The [Linux jobs](#linux-jobs) check the isolated sender, the CPU build and Caliper Py. The [reach job](#reach-of-checks) joins the test inventories of the jobs. |
| `Docs` | `.github/workflows/docs.yml` | Pull requests, merge groups and manual runs | Runs heading, generated-reference, stale-reference, unit-test, and strict MkDocs checks without publication. The check `docs` gives the result, also for a change that touches [no docs input](#documentation-checks). |
| `Identity` | `.github/workflows/identity.yml` | Pull requests, merge groups and pushes to `main` | Checks commit identities, public output for contributor data and the use of retired words. |
| `Interpretability` | `.github/workflows/interp.yml` | Pull requests, merge groups and pushes to `main` that change `sdk/python/`, `tools/interp/`, `tests/commands/interp/`, library pieces, or `pyproject.toml`, plus manual runs | Runs offline CPU interpretability fixtures on `macos-15` and `windows-latest`. |
| `Layout` | `.github/workflows/layout.yml` | Pull requests, merge groups and pushes to `main` | Checks layer folders and test locations in the checkout. |
| `Linux Wheel` | `.github/workflows/linux-wheel.yml` | Published releases and manual runs | Builds a Caliper Py wheel on Linux arm64. A clean container imports all three native modules and runs MNIST on the CPU. The run keeps the wheel as an artifact. |
| `Deploy Pages` | `.github/workflows/pages.yml` | Pushes to `main` that change `site/`, `docs/`, or embedded sources, plus manual runs | Requires the static replay module and the generated pages. On `main` it deploys `site/` and `build/wiki-site/` to GitHub Pages. |
| `Release` | `.github/workflows/release.yml` | Tag pushes matching `v*` and manual runs | Builds the full [Mac package](#mac-package-checks) with the disk image on `macos-15`. Checks both installation routes before it creates or updates a draft release. |
| `Sanitizers` | `.github/workflows/sanitizers.yml` | Pull requests, merge groups, pushes to `main` outside docs-only paths, and manual runs | Runs `scope` on every pull request, skips native jobs for docs-only changes, and checks headless suites on Linux and platform suites on macOS. A pull request runs the Linux suites only ([Sanitizer Workflow](#sanitizer-workflow)). |
| `Shaders` | `.github/workflows/shaders.yml` | Pull requests, merge groups and pushes to `main` that change `src/gpu/shaders/`, `src/compute/gfx/gfx.h`, `tools/shaders/`, `src/compute/wgsl/src/pack.rs` or the generator test, plus manual runs | Uses the hosted Ubuntu toolchain and pinned Naga, runs `tools/shaders/generate.py --check`, tests the generator, validates SPIR-V, and checks C++17 headers ([Graphics and Pieces](graphics-and-pieces.md#translator)). |
| `Site` | `.github/workflows/site.yml` | Pull requests that change `site/`, `examples/`, `registry/`, or the site check scripts, plus manual runs | Builds the examples page and opens the landing page in headless Chrome. |
| `Browser views` | `.github/workflows/web.yml` | Each pull request and merge group with a change outside docs and the site, pushes to `main` that change `sdk/js/`, `web/`, WebAssembly sources, or packaging scripts, and manual runs | Builds WebAssembly views for Caliper JS at pinned Emscripten, runs Playwright suites in Chromium, uploads `caliper-views`, and builds the wheel in the queue, on a fallback push or on request. |
| `WGSL Library` | `.github/workflows/wgsl.yml` | Pull requests, merge groups and pushes to `main` that change `src/compute/wgsl/`, `cmake/CaliperWgsl.cmake`, `src/compute/programs/tests/`, or generated shaders, plus manual runs | Builds prebuilt `caliper_wgsl` archives on macOS and Windows, runs Rust and C tests, uploads archives, and publishes a release when requested on `main`. |
<!-- END checked build workflows -->

A new revision cancels earlier checks of the same pull request except in Layout. Independent manual and push runs keep separate results. Deploy Pages cancels a previous deployment when a new run starts. Release serializes uploads for each tag.

## Workflow Selection and Merging

GitHub reads action revisions, runner images and event filters before it starts a job. The Docs check compares these inputs in `tests/commands/tools/test_workflow_inputs.py`. A failure names the file that declares the input.

The Build workflow declares the review events for jobs that skip drafts and the push exclusions for native builds. It also declares the checkout, download and setup revisions, the Node version and the Torch version for acceptance. The `main-cache` and `upload-report` actions declare their respective revisions. The Python version comes from `project.requires-python` in `pyproject.toml`.

The `RUNNERS` map in `tools/ci/queue_run.py` selects the image for each platform. A cache transfer needs the same archive format on the original runner and the queue runner.

GitHub checks identity, layout, boundaries, unused code, native scope and docs scope on every pull request. A reference page can change a boundary rule. Path filters select other workflows. A change to `site/` selects Site and the checks of Docs because links cross both sites.

All pull requests share the hosted runners. On a draft, Build, Sanitizers, Caliper JS, WGSL Library and Interpretability skip native jobs on macOS and Windows. Build and Sanitizers run their Linux jobs on drafts with native changes. Boundaries and Docs also check each draft revision. When a draft becomes ready, the event `ready_for_review` starts the workflows on the same revision. The `linux` job then runs again, because the `reach` job needs inventories from the same run. A merge group checks the combined revision.

Build, Sanitizers and the Caliper JS workflow use the `native-scope` action for pull requests and merge groups. The push filters still select fallback jobs. The `unused-scope` job of Boundaries calls the same checker directly on reviews, merge groups and fallback pushes.

Interpretability, Shaders and WGSL Library use the push paths of each workflow for the merge group. GitHub has no path filter for `merge_group`. Thus the scope job compares the group base with the combined tree. The comparison includes both paths of a rename. Docs uses the same comparison for merge groups and for pull requests. The wheel job takes the views from its own run after the browser checks pass.

GitHub applies the skip of a job to its whole chain of dependents, even if a job between them runs. Thus each job farther down the chain needs a condition with a status function, for example `!cancelled()`. Without it the job skips, and the run reports no failure. `tests/commands/tools/test_workflow_conditions.py` checks this rule in each workflow.

Each native scope check locates `sanitizer_expectations.py` under `tools/` in the event base and reads that revision. Thus a proposed checker cannot select its own jobs. The checker compares the base with the checkout through `--check-pr-paths "$BASE_SHA" HEAD`. A failed Git comparison selects the native jobs. A missing base, a missing script or an invalid result fails the scope check. Only an explicit `native=false` result exempts a change.

A change of only documentation, `tools/docs/` and the tests of the docs tools skips the native jobs. The required check `docs` runs these files, and no native job runs them.

The read-only `identity` job uses full history to check each commit between the event base and head. It applies the [identity rule](code-conventions.md#commits-and-pull-requests) to the original author and committer addresses without mailmap aliases. It rejects addresses outside its allow list.

The `identity` job runs `tools/registry/registry.py --check-retired` before the site and documentation builds. The base is the pull request base, the merge group base or the commit before the push. The check compares the count for each word under rename at that base and in the checkout. A higher count or a missing base commit fails the check. [Naming](code-conventions.md#naming) in Code Conventions gives the rule.

The base revision supplies the documentation dependencies. The job rejects absolute contributor home paths in commit messages, tracked text, the built site and the built docs. It checks each path on the line. The job fails if it cannot read the range, build the pages or check the output.

The check accepts an exact placeholder anywhere in a sentence. A longer word can identify a different account. In macOS and Linux examples, whitespace ends the account word. A slash in a later word can belong to a relative path.

Windows profile names can contain spaces, and Windows accepts both slashes and backslashes. A profile path can thus look like a placeholder followed by a relative path. The check accepts this ambiguous case if the first word matches the placeholder exactly. It rejects other profile names even if they contain spaces.

A home path error gives the file name and path relative to the checkout or the specified output folder. For a commit message, the error gives the full commit ID. Line numbers start at one and include blank lines. The job omits the matched text and masks private path components. It escapes special characters in file names because the runner can read them as commands.

Branch protection on `main` requires the ten checks `macos`, `asan`, `tsan`, `windows`, `linux`, `identity`, `boundaries`, `layout`, `views` and `docs`. The check `views` is required since December 26, 2026. Before that date, a failed `views` job of a merge group did not stop the merge, because the merge queue reads only the required checks. GitHub counts a job that skips a documentation change as successful. It also counts a job that a draft skips as successful. Thus the required checks `macos`, `asan` and `tsan` get no result on a draft, and a pull request cannot merge before the checks of the ready revision end. The native checks fail if the scope check fails. A cancelled run has no result to combine. A pull request merges through the merge queue only after every other check that ran on it passes. The bypass list of the ruleset is empty, thus branch protection also applies to administrators. [Commits and Pull Requests](code-conventions.md#commits-and-pull-requests) gives the merge rule.

## Layout Checks

The Layout workflow checks all tracked paths because a test can occur in any folder. A documentation change can also change the [Layers](system-architecture.md#layers) table. The workflow uses the merge checkout for pull requests and merge groups. Run the same commands from the repository root.

<!-- recipe -->
```sh
python3 -m unittest tests/commands/tools/test_check_layout.py -v
python3 tools/boundaries/check_layout.py layers
python3 tools/boundaries/check_layout.py tests
```

The first layout check reports each missing or extra layer folder under `src/`. It needs the tracked table in System Architecture. The second check applies [Test Structure](testing.md#test-structure) to the test files. An empty test inventory fails the comparison.

## Merge Run Workflows

[Merge Run](testing.md#merge-run) in Testing gives the tests that run and the jobs that run them. A pull request, a merge group and a fallback push to `main` use the same required checks of Build. A merge group and a fallback push start each job of Sanitizers, and a pull request starts its Linux jobs only. No workflow runs tests on a schedule. The four jobs of the required Mac check run in parallel. The [disk image job](#mac-package-checks) runs separately.

[Time Limits](#time-limits) gives the rule for the time limits of jobs and steps.

Hosted macOS runners lack a GPU for PyTorch. The acceptance action accepts only the [no-GPU report](testing.md#local-real-model-gate). The three native builds and the Mac sanitizer jobs collect JUnit files for `tools/ci/ctest_summary.py`. The script writes the passed, failed, and `NOT RUN ON THIS RUNNER` table to the CI log and the job summary. It lists each skipped test with its reason and emits one `notice` annotation with those names and reasons. A skipped test never counts as passed there, because the `ctest` line counts skipped tests as passed.

The [local real-model gate](testing.md#local-real-model-gate) of Testing runs outside hosted CI, and Testing gives its rules.

The `macos-long` job uploads the parity metrics. On failure it also uploads the available captures.

A failed upload can fail a required check when a package, the site or the check needs the artifact.
The wheel and Deploy Pages need the WebAssembly files from `views`. The `boundaries` job needs each platform list from `sources`.
The action `.github/actions/upload-report` gives a warning for other reports and keeps the result of the tests.
The `reach` job fails if an inventory is absent and names that inventory.

## Reach of Checks

The [bound tables](code-conventions.md#bound-tables) show the preset and test selections. The Docs check compares each row with the declarations. A selection does not prove a pass. The Build summary gives the results for the current revision.

### Preset Selection

The reader takes the preset names from `CMakePresets.json` and the job names from the workflow files. Each command selects its own preset type. A preset also selects its parents because it uses their settings. The check fails if no job selects a preset.

<!-- BEGIN generated reach presets -->
| CMake Preset | Job, Lane or Local Gate |
|---|---|
| `build preset debug` | Build / macos-debug |
| `build preset release` | Build / macos-long, Build / macos-release, Build / windows |
| `build preset release-notorch` | Build / sender, WGSL Library / build |
| `configure preset debug` | Build / macos-debug |
| `configure preset native` | Boundaries / sources, Build / linux, Build / macos-debug, Build / macos-long, Build / macos-release, Build / sender, Build / windows, WGSL Library / build |
| `configure preset release` | Boundaries / sources, Build / linux, Build / macos-long, Build / macos-release, Build / sender, Build / windows, WGSL Library / build |
| `configure preset release-notorch` | Boundaries / sources, Build / linux, Build / sender, WGSL Library / build |
| `test preset diagnostics` | Build / macos-long, Build / macos-release, Build / sender, Build / windows, WGSL Library / build |
| `test preset release` | Build / macos-long, Build / macos-release, Build / windows |
| `test preset release-notorch` | Build / sender, WGSL Library / build |
<!-- END generated reach presets -->

### Test Selection

[CTest Selection](testing.md#ctest-selection) lists the registrations and the commands that update the lists. The Linux jobs compare the lists with the configured trees before the report. Each new registration needs a row. Update the list and its table in the same change.

The jobs `macos-release`, `macos-long`, `windows`, `linux` and `sender` run `tools/ci/check_reach.py record` with their build folders. Each job saves the CTest registrations, compilation units and JUnit results. It also saves them for each example that the job builds against the installed SDK. The report joins these inventories because the platforms register different tests. A hardware skip requires a local GPU check. A missing software dependency fails the job.

The `macos-release` job asks pytest and Playwright for their cases. It reads the unittest cases without imports because some tools need packages from other jobs. It also checks the browser projects, Node inputs, WebAssembly scripts, Rust tests and commands in local actions.

Download the `inventory-*` artifacts of one run into one folder. Install the [documentation dependencies](setup-and-build.md#reference-generation-and-documentation-preview). Run `python tools/ci/check_reach.py report FOLDER` at the same revision. The report lists each preset or test with no job or local gate as `Unreached` and fails.

## Time Limits

A workflow sets no time limit on a job or step. CTest entries use `TIMEOUT 0`. A test waits for its completion event. Runner load and cache state affect duration and cannot prove failure.

The hosted service and the merge queue each impose a limit of 360 minutes. A tool that measures performance can specify a sample duration. Sample duration does not determine success or failure.

A person or an agent can cancel a run whose log shows no progress. A cancellation is a decision with that evidence, and the test that did not end is a defect with its own pull request, as [Limits, Behaviors and Permissions](code-conventions.md#limits-behaviors-and-permissions) states.

## Platforms

The `macos-dependencies` action installs Ninja for the CMake presets. Jobs that prepare Python environments also request uv. The `linux-dependencies` action supplies the same display headers to the native builds and the target check. The target check needs no Cargo download. For a full build, the action fetches the locked crates and reports when Cargo can work offline.

The `compiler-cache` action supplies the compiler launcher and the CMake options for the languages of each platform. The wheel and direct builds use these options. The test interpreters use `tools/ci/checkout_import.py` to import the same checkout.

Before each target check, `tools/ci/check_cmake_membership.py --query` requests the codemodel that `--build` reads after configuration.

<!-- by hand: This comparison explains the tools and graphics support of the build environments. -->
| Platform | Runner | LibTorch | Graphics and GPU | Builder |
|---|---|---|---|---|
| macOS | `macos-15` (Apple Silicon) | Prebuilt `arm64` archive | Metal backend. MPS cases also need PyTorch MPS. | Enabled (`CALIPER_WITH_BUILDER=ON`) with C++ and Python suites |
| Windows | `windows-latest` (MSVC) | Prebuilt CPU archive | Vulkan through `volk` with fetched `Vulkan-Headers`, and `glslang` in-tree. `USE_CUDA` turns off without a toolkit | Disabled by default (`CALIPER_WITH_BUILDER=OFF`) |
| Linux | `ubuntu-24.04-arm` | None (`release-notorch`) | CPU tests run without GPU hardware. | Enabled (`CALIPER_WITH_BUILDER=ON`) with builder suites |

The Windows job builds `caliper_agent_platform_tests` without the builder. It checks that the process, pipe and key store services return the specified errors. With the builder enabled, the ACP and agent suites run those cases.

On macOS, `tools/ci/check_macos_min.py` fails unless `caliper`, `caliper-viewer`, `libcaliper_cpp.dylib`, `libcaliper_producer.dylib`, `libcaliper_embed.dylib`, and binaries built with Caliper SDK target macOS 14.0. The `Browser views` wheel job checks the wheel platform tag and bundled binaries in the same way. On Windows, `tests/CMakeLists.txt` copies LibTorch DLLs beside test binaries because Windows has no rpath.

The `macos-release` and `windows` jobs in `.github/workflows/build.yml` use these core steps.

1. Check out the repository and run `./init-submodules.sh`, which clears `third_party/` and build directories before submodule setup.
2. Restore the shared LibTorch cache at `~/.cache/caliper/libtorch` and initialize `sccache`.
3. Configure with `cmake --preset release`, `sccache` launchers, and external probe directories (`CALIPER_SDK_PROBE_DIR`, `CALIPER_EMBED_PROBE_DIR`, `CALIPER_CPP_PROBE_DIR`).
4. Build with `cmake --build --preset release`. The core build compiles no instruments.
5. Run CTest with `-LE '^(long|manual)$'`.
6. Upload `Testing/Temporary/LastTest.log` on failure.
7. Run the `sdk-instruments` action. It installs Caliper SDK and builds `examples/hello_world`. If the SDK includes LibTorch and the MNIST project exists, it also builds `examples/mnist`. The same script uses `caliper new demo-starter` and checks the new instrument against the installed SDK. The job requires its fixture test.

The `macos-debug` job builds the full `debug` preset because the default Arrow configuration treats warnings as errors in Debug. Caliper sets `BUILD_WARNING_LEVEL=PRODUCTION` only when CMake configures Arrow. The tests use the release build, thus the debug job runs no test and runs beside the `macos-release` job. Windows and macOS test the same merge commit.

The `macos-long` job runs the CTest entries with the label `long` and the browser cases with the tag `@long`. It has the configure step and the release build of `macos-release`. Thus it reads the same compiler archive, and it saves none. One CTest step runs the entries with `-L '^long$'`. The pixel comparison step then runs `caliper_draw_parity_dashboard_app` and `caliper_ui_parity_app`, because the browser cases read their output. Two more steps run the browser cases that need only the module. The first step uses SwiftShader, and the second step uses the GPU of the machine.

Each Playwright command fails if no case ran successfully (`web/check-results.mjs`). The job `views` runs cases without the tag in each of its three projects. Each command of `macos-long` names files with a tagged case, and earlier steps of the same job supply the inputs of that case. Thus no command has a selection in which each case skips.

The required check `macos` runs no build. It reads the results of `macos-release`, `macos-debug`, `macos-long` and `macos-package`, and it passes if the four jobs pass. It also passes if the scope job excludes the change and the four jobs skip. A canceled run gives no result.

The `macos-release` job adds Python, builder, and interpretability checks:

- Creates a Python 3.12 environment with `torch==2.15.0`, `torchvision`, interpretability packages (`transformers`, `transformer-lens`, `sae-lens`, `nnsight`, `circuit-tracer`), the `test` and `examples` extras in `pyproject.toml`, and `caliper._netio` (`tools/package/build_netio.py`). Configure passes this interpreter as `CALIPER_ACCEPTANCE_PYTHON` and `CALIPER_BUILDER_TEST_PYTHON`.
- Uses the preset setting `CALIPER_WGSL_FROM_SOURCE=ON` to compile the runtime WGSL library with Cargo.
- Builds `_producer`, `_native`, and `_live` in `cmake-build-python` against `libcaliper_wgsl.a` and copies them into `sdk/python/caliper/`.
- Runs `builder_agent_py` in its own CTest step. A skip fails the step.
- Runs the individual acceptance suites for MNIST and programmable graphics. The action reports each missing GPU in a notice. A missing dependency or an incorrect renderer fails the step.
- Runs the [Caliper Py selection](testing.md#merge-run) with the Mac extensions and Caliper Viewer.
- Checks the canonical MNIST example with `python -m caliper.examples.mnist --mode none --steps 20`.
- Runs `tests/commands/interp/test_native_capability.py` and `tests/commands/interp/test_command_sidecar.py` against `caliper-interpret-command-host` and Caliper MCP (`caliper-mcp`).

On a pull request, `Browser Fixtures and Module` can use the three Release WebAssembly files from `Browser views`. Build selects the artifact for the exact merge commit, runner OS, architecture and Emscripten version. It verifies the files and their checksums. If the files are unavailable or invalid, Build uses the pinned Emscripten version to build them. The `acceptance` action runs `caliper_dashboard_viewer_acceptance`, `caliper_browser_session_acceptance` and `caliper_browser_run_again_acceptance` by name. It runs after the build, Python modules and browser fixtures succeed. The same action checks the other native suites after the Python modules build. It reuses the test Python, MNIST cache, web packages, and headless Chromium. The preceding staging step copies the WebAssembly files from the fixture output folder into `sdk/python/caliper/_web/`.

The [Viewer test](testing.md#dashboard-viewer-acceptance) and [Browser Session Acceptance](testing.md#browser-session-acceptance) run the MNIST example on the selected GPU. The general CTest selection excludes both entries. The acceptance action requires a pass or the no-GPU report for each entry. A nonzero CTest exit fails the step.

Hosted runners do not guarantee a GPU. GPU suites (`gfx`, `embed`, `torch`, `live`) exit with code 77 and report as skipped without a Metal or Vulkan device. On Windows, Caliper has no fallback renderer, so `caliper_gfx_tests`, `caliper_embed_tests_gpu`, `caliper_cli_shot_temp`, `caliper_cli_shot_data_dir`, and the offscreen run of `caliper_embed_install` skip with explicit reasons. The refusal suites (`caliper_cli_app_no_renderer`, `caliper_cli_shot_no_renderer`, `caliper_cli_app_renderer_gl`, `caliper_cli_shot_renderer_gl`, and `embed/refusal`) need no GPU and pass in `macos-release` and `windows`. Set `CALIPER_REQUIRE_GPU=1` on a dedicated GPU lane to make skips fail.

To reproduce a lane locally, run the same configure, build, and test commands. [Setup and Build](setup-and-build.md) covers prerequisites and toolchains.

### Mac Package Checks

The `package-macos` action runs `tools/package/package_macos.py` on Apple Silicon. The required job `macos-package` sets `disk-image` to `false`. The action then passes `--without-disk-image` to the package script and to `tests/install/acceptance_packaged_install.py`.

The script signs and verifies the staged app and the Caliper C++ libraries. It checks the minimum macOS version and writes the app archive, C++ archive, Caliper Py wheel, installer and `SHA256SUMS`. The [installation checks](testing.md#package-and-boundary-tests) verify the checksums and test the archive in a clean prefix.

The `macos-image` job runs on manual starts of Build and on pushes to `main` that start Build. It runs even when the merge group passed. Pull requests and merge groups omit this job. The required check `macos` does not wait for it.

Both `macos-image` and Release use the full action. It also creates, signs and verifies `Caliper-macos-arm64.dmg`, includes its checksum and tests installation from the mounted image. Only Release supplies the tested assets to the upload job. That job can update a draft and refuses to change a published release.

The script sends each line of disk image output to the job log as it arrives. This includes output from `hdiutil create`, `xattr -cr`, `codesign --sign`, `codesign --verify` and `hdiutil verify`. If a command fails, the script also records the command and its output in `dist/disk-image.log`. Both `hdiutil` commands use `-verbose` because a second attempt cannot show the original failure.

Only `macos-image` starts `sudo fs_usage -w -f filesys` before `hdiutil create`. It stops the trace after `hdiutil verify` or when a command fails. A process can close a file before the failure report starts. Thus the job log shows file access events for the output image and its volume as they arrive. Each event identifies the process and thread.

On failure, `hdiutil info -plist` supplies the mount and device. The `lsof` report identifies visible processes that still hold the image or files on the volume open. The image job excludes other attachments and records only process IDs and names from `lsof`. The script returns the exit code of the failed command, and the action uploads the log as the `macos-package-image` artifact.

## Linux Jobs

The Build workflow runs `sender` before `linux` for native changes. The `sender` job checks out only `protocol` and `compute` under `src/`. It builds Caliper SDK tests, Caliper C++ and the Caliper Py extensions. CTest checks the native targets. Python imports each extension to check symbol resolution.

The `linux` job uses the `release-notorch` preset on the hosted aarch64 runner (`ubuntu-24.04-arm`). It builds Caliper App and the selected test binaries. CTest runs the CLI, platform and machine budget suites because only Linux builds their setup, sensor and pressure fixtures. The offline CLI demos use the version of `uv` from `tools/package/install.sh` to create local environments. The other CPU tests cover metrics, subprocesses, wire fixtures, controls, the secret service, thread stacks, command-line errors and the start of the app with no display.

The required `linux` job also runs the [Caliper Py selection](testing.md#merge-run). The `test-python` action uses the Torch version from Build and a separate cache for each runner OS and architecture. The job builds `_live`, `_netio` and `_producer` with this interpreter because `sender` uses a separate checkout. The tests use the local `caliper` executable for the hub.

The `wgsl` tests include the [CUDA kernels on the processor](testing.md#kernel-tests-on-the-processor). The hosted runner has no GPU. There `caliper_gpu_skip_tests` checks the record of a refused GPU context. The local Linux gate checks CUDA and Vulkan.

## Sanitizer Workflow

The Sanitizers workflow runs on native changes, merge groups, manual requests and fallback pushes to `main` outside documentation paths. A pull request runs `scope` and the two Linux jobs, and a draft does the same. The Mac shards run in the merge group, on a fallback push to `main` and on a manual request. The two shards of the `asan-all` job run AddressSanitizer and UndefinedBehaviorSanitizer on macOS. The standalone UI tests link the session library for the virtual pointer checks on `RunControl`.

Since December 26, 2026, a pull request starts no Mac shard. Before that date, each change ran the five Mac shards two times: for its pull request and for its merge group. All pull requests share the hosted Mac runners. The merge group runs the shards on the combined revision, thus each change still passes them before it reaches `main`. A finding of a Mac shard now shows first in the merge queue, and the removal of that entry starts the entries behind it again. Thus a change of threads, locks, object lifetimes or memory ownership runs the matching Mac suite locally before its pull request opens.

The `linux-asan` and `linux-tsan` jobs run on `ubuntu-24.04-arm`. They use Clang and the `release-notorch` preset. The first job runs AddressSanitizer and UndefinedBehaviorSanitizer. The second runs ThreadSanitizer. Both use the same `linux-dependencies` action as the Linux job in Build. Both jobs build `caliper_headless_tests` and run the CTest entries with the `headless` label. These are the unit entries of each layer, from the protocol to the panes of the app, that need no GPU and no window. Each binary must report at least one doctest case. The Mac suppression file does not apply to Linux.

The headless selection runs the camera press cases in `caliper_live_camera_tests` and the scene model cases in `caliper_scene_tests`. The font and window bar cases run in `caliper_layout_tests`, which also has the `module` label.

The Linux jobs use the system allocator because sanitizer runtimes must observe the lifetime of each allocation. The Python test environment includes the `interp` extra with the CPU build of PyTorch for the model scripts. The native binaries do not link LibTorch. The agent unit tests use the in-memory store. The separate `linux` job checks the system keyring with a private D-Bus session and GNOME daemon.

The `landing` label selects `caliper_pages_tests` and `caliper_demo_workspace_tests`. Both headless suites hold the GPU lock because the start screen queries the device.

The Mac jobs set `CALIPER_SANITIZER_PLATFORM_ONLY=ON`. CMake marks each portable CTest entry with `linux_sanitizer`, and it excludes a test binary from the default build when no other entry needs it. The Mac jobs skip this label in both the CPU and GPU steps. They retain platform services, Metal and suites with cases for both systems. They also skip the label `boundary`, because these source checks start no instrumented program.

The `KEEP_MAC` option keeps `builder_mcp`, `caliper_stores_tests` and `caliper_layout_tests` in both sets of jobs. On the Mac, these suites also cover the endpoint, file descriptor and font code for that platform. The general GPU step sets `CALIPER_REQUIRE_GPU=1` for `caliper_device_metal`. If Metal supplies no device, the entry fails.

The Linux sanitizer jobs run the native loader cases in `builder_loaders_python`. The separate `builder_loaders_python_host` entry runs the Python interpreter with no instrumented Caliper binary. The catalog suite `caliper_catalog_providers_tests` includes the audio cases. A separate `caliper_live_catalog_audio_tests` entry would repeat them.

The `caliper_cpp_embed_abi_tests` entry needs the shared embed library. Only macOS and Windows build it. The Mac sanitizer jobs select the entry with the `embed` label.

The Linux job in Build runs `caliper_wgsl_host` separately. This test compiles its own programs with ASan and UBSan. Its controls require sanitizer reports, which fail the native sanitizer jobs.

Mac shards divide the suites of each sanitizer to shorten the run. In one job, ThreadSanitizer took 3948 seconds in the median of eight runs. AddressSanitizer took 2967 seconds in the merge queue run of December 24, 2026. The `main` shard runs the CPU tests and the other GPU tests. The `blueprint` shard runs the serial `blueprint_runtime` tests. ThreadSanitizer has a third shard, `stress`.

The shards are the matrix entries of the jobs `asan-all` and `tsan-all`. The shards of one job build the same objects and read the same archives. A failed shard does not stop the other shards, thus one run reports the findings of each.

The required checks `asan` and `tsan` run no suite. The `asan` job reads the joint result of the `asan-all` shards and the result of `linux-asan`. The `tsan` job reads the joint result of the `tsan-all` shards and the result of `linux-tsan`. A required check passes if each of these jobs passes. On a pull request, it passes if the Linux job passes and the Mac shards skip. On each other event, a skipped Mac shard of a native change fails the check. The check also passes if the scope job excludes the change and each of these jobs skips. A canceled run gives no result.

`tools/sanitizers/sanitize.sh` selects suites by label. It uses one worker per CPU unless `CMAKE_BUILD_PARALLEL_LEVEL` specifies a lower limit.

[Sanitizers and Thread Safety](testing.md#sanitizers-and-thread-safety) gives what `tools/sanitizer-suppressions/` can suppress. The `evidence/` folder of `tools/sanitizer-suppressions/` holds programs that reproduce each cause of a false ThreadSanitizer report without Caliper. Two causes are specific to macOS and one to Linux. It also holds the evidence and the preload library for the [NVIDIA driver on Linux](testing.md#offscreen-suites-with-the-nvidia-driver), which has no suppression. `source-cache` saves only after archive restore, submodule setup, and the build succeed, and `submodule-cache` saves only when the job succeeds.

ThreadSanitizer on macOS can report a data race between two accesses to different allocations. The runtime can keep the access history of a freed heap block, and of the `errno` of an ended thread. Memory that the system maps at the same address later inherits that history, for example the contents of a new `MTLBuffer`. Such a report shows two unrelated stacks and no `Location is heap block` line. `tools/sanitizer-suppressions/tsan.txt` suppresses these reports with `race_top` entries that name a DuckDB function as the top frame of one access. Each of these entries cites its CI reports and states what it can hide.

On Linux, `libstdc++.so` has no ThreadSanitizer instrumentation. A thread that calls `std::promise::set_value_at_thread_exit` releases the shared state of the future inside that library at its exit. ThreadSanitizer does not see the atomic release there and can report the free of the state as a data race. `tools/sanitizer-suppressions/tsan-linux.txt` suppresses only this release, and it cites the libstdc++ manual. The entry can hide a race through a pointer to the state that owns no reference.

Each native job fails on a sanitizer finding. Any UBSan, TSan, or unexpected ASan report from Caliper or third-party code fails the job, even when `ctest` exits zero. A crash of a test process, an abort, a timeout, an unknown exception, truncated output, or an incomplete doctest summary also fails the job. So do a test that fails to start, a JUnit file in which every test skipped, and a `ctest` exit status that the failed tests do not explain. After each suite, the workflow passes `--ctest-exit-code` and `--reports-dir` to `tools/sanitizers/sanitizer_expectations.py`. The script applies the rule to the JUnit file and the report directory.

The two sanitizers differ for a plain assertion failure, which is a failed doctest assertion with a complete summary and no sanitizer report. Both AddressSanitizer jobs fail on it unless `tools/sanitizers/sanitizer-expectations.txt` lists it. Each entry has four pipe-delimited fields: the CTest test, the exact doctest `TEST CASE`, the diagnostic text, and the reason. The `file:line` of an assertion is not a key, because it moves when lines above it change. A plain assertion failure alone does not fail the `main` or the `blueprint` shard of ThreadSanitizer. The shard writes a warning annotation and a table in the job summary. An unlisted assertion failure fails the native and AddressSanitizer jobs that run the case. Thus a slow assertion under ThreadSanitizer stays visible and does not block a merge.

The `GPU suites` step passes `--require-gpu` with the job's part (`blueprint` or `other`) to verify native Metal execution in each required GPU suite of that part. Each suite step of a job runs when the build succeeds, thus one run reports both CPU and GPU findings.

An absent report directory fails the job. Under ASan, the checker classifies only deliberate zero-page signals in `test_crash_guard.cpp` as expected crash-guard signals. Each unexpected report keeps its full stack trace and first Caliper frame in the job summary. `tools/sanitizers/sanitize-summary.py` also lists each distinct report with its first Caliper frame in the job summary.

Each shard attempts to upload its reports, logs, and JUnit files even if a test fails. A canceled run skips the upload. The artifacts are `sanitizer-linux-asan`, `sanitizer-linux-tsan`, `sanitizer-asan-main`, `sanitizer-asan-blueprint`, `sanitizer-tsan-main`, `sanitizer-tsan-blueprint`, and `sanitizer-tsan-stress`. A failed upload gives a warning and does not change the result, because the checks already read the local files.

[Sanitizers and Thread Safety](testing.md#sanitizers-and-thread-safety) gives the suites that the `stress` shard repeats. The shard runs one pass and one repeat. This gives the threads another chance to change order without a time budget. A failed pass or a report fails the shard.

Before a merge, a contributor reviews the log, summary, and available artifacts of each red sanitizer job. [Test Rules](testing.md#test-rules) gives the rules for a sanitizer report.

To run a suite locally, pass the worktree, sanitizer, step, and machine configure arguments to `tools/sanitizers/sanitize.sh`. The configure arguments apply to each configure of the build folder:

<!-- recipe -->
```bash
tools/sanitizers/sanitize.sh "$PWD" asan build -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
  -DCMAKE_OBJC_COMPILER_LAUNCHER=ccache -DCMAKE_OBJCXX_COMPILER_LAUNCHER=ccache
tools/sanitizers/sanitize.sh "$PWD" asan test-cpu
python3 tools/sanitizers/sanitize-summary.py cmake-build-asan/sanitizer-reports-test-cpu
```

## WGSL Library Workflow

`.github/workflows/wgsl.yml` builds the `caliper_wgsl` static library (`src/compute/wgsl`) for `macos-15` (`macos-arm64`) and `windows-latest` (`windows-x64`). Both platforms check each pull request that is ready for review. Each matrix job runs `src/compute/wgsl/build_library.py --out wgsl-out --archive` and `cargo test --locked`. It then configures `cmake --preset release-notorch -DCALIPER_WITH_BUILDER=OFF` with `CALIPER_WGSL_LIBRARY` set to the archive and runs `caliper_wgsl_tests` (`ctest -L wgsl --no-tests=error`). Each job uploads its `.tar.gz` archive and `.sha256` checksum as artifacts.

On a manual `workflow_dispatch` from `main` with `publish` enabled, an Ubuntu job downloads both archives, writes `SHA256SUMS`, and publishes release `caliper-wgsl-<version>`. The job refuses to overwrite an existing release tag.

## Interpretability Workflow

`.github/workflows/interp.yml` runs offline CPU interpretability fixtures on `macos-15` and `windows-latest`. Each job allocates isolated directories (`CALIPER_DATA_DIR`, `TMPDIR`) and sets offline flags (`CALIPER_AGENT_OFFLINE=1`, `CALIPER_TEST_RUN=1`, `HF_HUB_OFFLINE=1`, `HF_DATASETS_OFFLINE=1`, `HF_HUB_DISABLE_TELEMETRY=1`, `TOKENIZERS_PARALLELISM=false`). Both platforms run on each pull request that is ready for review. The job installs the dependencies and test extra from `pyproject.toml`. It runs the following command.

<!-- recipe -->
```sh
python -m pytest -n auto --dist worksteal tests/commands/interp -m "not local_model and not gpu" --strict-markers
```

## Unused Code

The [unused code rule](code-conventions.md#file-shape-unused-code-and-repeated-code) applies to source files and tests.
Each `sources` job uses `native-sources` and reads the CMake File API after configuration with `release-notorch`. The macOS job also configures the separate WebAssembly project with the shared Emscripten action. The required `boundaries` job combines the three OS lists because each build selects different platform files.

The Linux configuration includes the CUDA tests. A second configuration covers the targets without Vulkan and Secret Service. Windows enables the builder to include its child process code. These jobs need no GPU because they inspect target membership without a build.

The `unused-scope` job uses the scope checker of [Workflow Selection and Merging](#workflow-selection-and-merging) for pull requests, merge groups and fallback pushes to `main`.
The required job checks the result of each dependency before it checks the code.
Only pushes run the queue check. Only an explicit docs-only result permits a skip of `sources` and the CMake check.
A failed scope check or platform job fails `boundaries`.
The same job runs Vulture and Knip for each change because the documentation folders also contain Python files.

Each native translation unit under `src/` must belong to a target.
Headers can belong to a target directly, through a compile definition or through includes from a target source.
An isolated group of headers fails the check even if the headers include each other.
The device target names the CUDA source because the Windows build embeds its precompiled PTX.

Vulture checks tracked Python files for unused imports and unreachable code.
The check selects these two categories because a callback or a test fixture can require an argument that the function never reads.
The same run checks each [reason](code-conventions.md#file-shape-unused-code-and-repeated-code) against the module and the Vulture report.
A missing constant or a stale reason fails the check. A new report of an unused function does not fail CI.

Knip reads the root workspace and both packages.
It starts at the Caliper JS bundles, the Caliper Web pages and the tests of both packages.
`knip.ts` reads the entry points from the two package manifests.
The asset tests compare the compiler versions and Node test commands with `sdk/js/package.json`.
They also compare both Playwright drivers with `@playwright/test` in the root `package.json`.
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
- `python tools/site/smoke_site.py`: Serves `site/`, opens the landing page in the Chrome of the runner image, scrolls through every section, and fails on an uncaught page error.

## Source Boundaries

The `boundaries` job checks the [layer rules](system-architecture.md#layers) on each pull request, merge group and fallback push to `main`.
It checks the proposed tree because two changes can introduce a violation together.
Run the commands from the repository root in a Python environment.

<!-- by hand: Workflow steps run shell commands. No declaration maps each check to its local setup and command. -->
| Check | Setup | Command |
|---|---|---|
| C and C++ includes | `sh tools/boundaries/includes/install.sh` | `python -m tools.boundaries.check includes` |
| Native target links | Request `cache-v2` and `codemodel-v2` in `build/native/.cmake/api/v1/query/`. Copy `tools/boundaries/links/CMakeGraphVizOptions.cmake` to `build/native/`. Configure with `cmake --preset release-notorch -B build/native --graphviz=build/native/links.dot -DCMAKE_PROJECT_TOP_LEVEL_INCLUDES=tools/boundaries/links/project_targets.cmake`. | `python -m tools.boundaries.check links build/native` |
| Caliper Py imports | `python -m pip install -r tools/boundaries/python/requirements.txt` | `python -m tools.boundaries.check python` |
| Caliper JS imports | `npm ci --prefix tools/boundaries/web --ignore-scripts` | `python -m tools.boundaries.check web` |
| Acceptance calls | `npm ci --prefix tools/boundaries/web --ignore-scripts` | `npm exec --offline --prefix tools/boundaries/web -- pyright --project tests/pyright.json` |
| Platform conditions | Python standard library | `python -m tools.boundaries.check platform` |
| Test design | `npm ci --prefix tools/boundaries/web --ignore-scripts` and Ruff from `pyproject.toml` | `python -m tools.boundaries.check_test_design` |

The link check reads the layer order from the `STRINGS` property of `CALIPER_TOP_LAYER` in the CMake cache.
The CMake graph keeps the declared links in a cycle, where the codemodel can change the order of dependencies.
The codemodel identifies the compiled sources of each target.
The graph also shows dependencies from `$<TARGET_OBJECTS:...>` and `add_dependencies`, which follow the same layer order.
The `BUILDSYSTEM_TARGETS` property identifies project targets, including interfaces without sources that the codemodel can omit.
The check follows links through imported targets and other targets outside the layers.
It excludes the separate CMake project in `web/wasm/`.

The installer downloads `buildtools/checkdeps` from `chromium.googlesource.com` only when it has no local copy.
The cache key uses the hash of `install.sh` because the script specifies the Chromium tag and checksum.
On a cache miss, the queue supplies the verified Python files to `main` for the next restore.
The installer verifies the checksum on every run, even when the cache supplies the files.

Chromium `checkdeps` checks each include against the `DEPS` rules.
The check first resolves each include to the file of the tree that it names.
An include directory of a target can complete a path, thus the text alone does not name the folder.
A bare name and a path from an include directory meet the same rules as a path from `src/`.
A name with more than one file meets the rule of each file.
A bare name in angle brackets is a system header, and an include with no file in the tree keeps its text.
The check compares the rules with the layer tables, [Module Dependencies](system-architecture.md#module-dependencies) and the [public interface](system-architecture.md#layers) of each module.
When a layer permits only that interface, the check rejects headers outside the CMake property `PUBLIC_HEADER`.
Each module inherits its layer rules. Its own file blocks includes of the modules that use it.
Use `python -m tools.boundaries.includes.deps` to generate these files after a change to the source of the rules.

Import Linter checks [Caliper Py imports](code-conventions.md#file-placement-and-includes).
Each violation fails the check because the base package must work without the optional dependencies.
Ruff checks the import order of new Python files with rule group `I`.

The ESLint rule `import/no-restricted-paths` checks [TypeScript imports](code-conventions.md#file-placement-and-includes) across the entire Caliper JS package.
The linter has a separate lock file because the parser needs TypeScript 5 and the web build uses TypeScript 7.
The import plugin supports ESLint through version 9.

Pyright reads `tests/acceptance` and `tests/support`. It compares each call with the signature of the function, and it finds names without a definition.
The hosted jobs skip the drivers that need a supported GPU. Thus only this check finds a call that a change of a helper breaks there.
A driver adds folders to its import path at run time, and `tests/pyright.json` names the same folders.
The job does not install the packages of the drivers, such as PyTorch and Playwright. Pyright gives a warning for each absent package and does not check the calls into it.
The check does not find an import of a name that a helper does not define.

The [platform check](system-architecture.md#architecture-properties) examines preprocessor conditions in native sources and tests.
It counts each directive once, even when a condition spans lines or names more than one platform.
An OS suffix on a file name gives no exemption because shared folders must stay independent of the OS.
The check reads the Python files of the same folders.
No build step selects a Python file, thus Python reads the OS name in a platform package.
A platform package is a folder with the name `platform`, `_platform` or `platforms`, or with a name that ends in `_platform`.
A read of the OS name in any other Python file is a finding, in a test and in a tool too.
In both languages the check does not read code that a string holds, such as the script of a child process.

Every include and import must pass, and those checks have no exceptions.
The platform check has no exceptions and no base commit.
It rejects each OS or GPU condition in a native source outside the platform folders, the device adapter folders and the graphics backend files.
It rejects each read of the OS name in Python outside a platform package.
The message names the file and the condition.

The [test design check](testing.md#design-checks) runs five scans and fails when the count of a form in the tree is higher than at the base commit. The path is not part of the count, thus a move or a split passes with no other edit. The base is the event base in CI and the merge base with `origin/main` locally, and `--base <commit>` selects another commit. Pass `--list` to list every current case by scan, file and form. Run `python -m unittest tests/commands/tools/test_boundaries.py tests/commands/tools/test_check_test_design.py` for the isolated cases.

## Documentation Checks

Docs and Deploy Pages run `python tools/site/check_site.py` after both builds. The check compares the move rules on the built Setup and Build page with the source file.
The move utility requires a tab between fields.
The check resolves local links against the Pages project prefix. It checks files, directory indexes and HTML fragments. The check includes form targets, preview images, shared navigation and URLs in stylesheets and inline styles. A file that the deployment removes cannot supply a link target.

The check also verifies relative script imports and uses Node to check JavaScript syntax. The hosted jobs send no request to other sites because the project cannot control their availability.

For the local check of external links, run `python tools/site/check_site.py --external` after both builds. Use a trusted checkout because the command contacts the sites that the pages name. It requests each external document once and checks fragment targets in the HTML response. A failed request or a missing HTML anchor fails the check. The output names the source page and target.

`.github/workflows/docs.yml` starts on each pull request, in each merge group and on request. It has three jobs:

- `scope` compares the change with the docs inputs. The list of inputs is the `filter` value of this job in the workflow file. A manual run selects the checks without a comparison.
- `check` runs the checks below if the change touches an input.
- `docs` reports the result under one name. It requires a successful `check` or an explicit skip from `scope`. On pull requests and merge groups, it also runs the [page change check](code-conventions.md#documentation-changes) for the event range. A page can name a source outside the scope filter.

Branch protection requires the check `docs`. Thus it reports on each pull request and each merge group. An event with a path filter gives no result for other changes, and a required check without a result blocks the merge. On a draft, `docs` reports the true result of the revision. Thus the change to ready starts no second run.

The `check` job uses the Python packages in `[project.optional-dependencies].docs` in `pyproject.toml`.
It installs the packages in `tools/docs/package-lock.json` before the [example check](code-conventions.md#bound-examples).
Thus the Mermaid parser works offline.

- `sternbild-docs check-headings`: Rejects headings that break declarative Title Case rules.
- `python tools/docs/generate_piece_reference.py --check`: Fails if `docs/reference/piece-format.md` drifts from piece headers, validator checks, or JSON Schema.
- `python tools/registry/registry.py --check` checks generated files and listed literal copies against `registry/`. This includes the C++ rows, JSON table, Python bindings, TypeScript types and [Caliper MCP Commands](../reference/mcp-commands.md) from `registry/commands.toml`.
- `python tools/docs/check_api_reference.py` checks that each public symbol has a reference page.
- `python tools/docs/check_doc_references.py` checks the pages in `docs/` and the files `AGENTS.md`, `CONTRIBUTING.md` and `README.md`. It reports broken links and anchors, stale paths, unknown commands, unknown Caliper CLI subcommands and unknown Python symbols. It also checks each `tools/` path in an inline command.
- `python -m unittest -v` runs the files in `tests/commands/tools/`. They include the site generators, reference coverage and shared colors. Boundaries runs `test_boundaries.py` and `test_check_test_design.py`, because both files need the linters.
- `tests/commands/tools/test_registry_openapi.py` compares the POST operations with the command table. It uses `openapi-spec-validator` for OpenAPI 3.1 and `jsonschema` for the schema keywords of draft 2020-12.
- `python -m tools.registry.registry_openapi --check` compares the OpenAPI document in the built site with the command table. Each docs build runs it, and the build fails when the two differ.
- `mkdocs build --strict`: Checks a strict build of the docs site, and generates [Packages and Dependencies](../reference/packages-and-dependencies.md) through `mkdocs-gen-files`.

The jobs check result counts from CTest, doctest, Cargo, unittest, pytest and Playwright. The CTest summary rejects missing results, zero doctest cases and a set of results with no executed test. It also fails when a CTest pass prints a suite skip marker. The acceptance action reports each permitted hardware skip separately.

## Caliper JS Tests

The module check requires a draw, a snapshot update and a pixel comparison for each texture and labeled points view. The browser jobs use the pinned Emscripten compiler. The optional handoff to Build lasts one day because only the concurrent native build needs it.

The browser job checks the types and runs the Node tests of Caliper JS and Caliper Web separately.
It compares the committed `web/docs-embed/caliper-replay.js` with the output of `npm run build`.
A difference fails the job because Deploy Pages publishes the committed script.

These checks also cover independent mounts and access from another origin. The Playwright tests run in three steps on a hosted macOS runner without a GPU.

The first step runs the `swiftshader` project on the SwiftShader WebGPU software adapter, one test at a time. It excludes the `codec`, `controls` and `e2e` specifications in CI. The other specifications cover WebAssembly views, renderer selection, fallback, 3-D points, colormap shaders, linked selection and pixel readback.

The second step runs the seek and clip cases in the `audio` project. These cases wait for changes to the player or the cursor. The other audio cases require a minimum frame count.

The third step runs the `canvas2d` project with WebGPU off and two workers. It includes the protocol tests. The job also checks the committed bundles and runs the Python asset and WebAssembly script tests.

`tests/support/browser/playwright.ts` applies this split when `CI` is set. Outside CI the SwiftShader exclusions do not apply. The `webgpu` project uses the local GPU. The `macos-long` job selects it for the WebAssembly memory test and the fixed heatmaps. The `audio` project selects only the audio specification. Failed runs upload Playwright HTML reports, screenshots, and traces in `browser-views-report`.

## Cache Transfer

On a push to `main`, the reusable workflow `.github/workflows/queue.yml` runs `tools/ci/queue_run.py`. The tool reads the GitHub Actions runs with the event `merge_group` and the full commit ID of the push. Then it reads the jobs of these runs. One group must have a successful result for each of the ten [required checks](#workflow-selection-and-merging).

A change of only docs and the site skips `windows`, `linux` and `views`. The tool accepts these skipped checks only if the `macos-release` job of the same group skipped too. The `macos` check accepts that skip only after an explicit result of the scope job. An optional job does not change the decision. For example, `reach` starts after the required checks of Build and can end after the merge. The `wheel` job can also fail or end later.

If a required result is absent, incomplete or unsuccessful, the push runs the original jobs and saves their caches directly. The same rule applies if GitHub cannot supply the runs or their jobs. A pull request, a manual run and an earlier commit cannot supply a queue result.

On a cache miss, the queue job packs the cache files in tar format before upload. Tar preserves executable permissions, links and hidden files. The artifact lasts one day because only the push after the merge needs it. A source archive still requires a change to the set of downloads.

The cache handoff is optional. If the pack, upload or cleanup step fails, the job issues one warning with the cache key. The failure does not change the test result. The push saves the available archives and skips each absent archive without a rebuild. The next queue run with a cache miss supplies the archive.

The producer calls `tools/ci/queue_cache.py` with `python` on Windows and `python3` on macOS and Linux. The transfer job uses `python` on all platforms after `actions/setup-python` selects Python 3.12.

Layout starts the transfer once because it runs on every push to `main`. The transfer waits for any optional jobs that still run and reads the artifacts from the selected group. It uses one job per distinct key on the platform of the producer. Each job restores the files and calls `actions/cache/save` with the original path list and key. The path list and archive format determine the cache version. A transfer error does not start another build.

## Caches

The `macos-release` job in `.github/workflows/build.yml` declares the LibTorch and MNIST archives for Mac jobs. It also declares the Cargo registry paths. Each build adds its own object directory because different configurations produce different objects. The native cache keys use the same lock file.

The `save-cache` action declares the transfer name, folder and retention period. The queue tests read the name from the action and pass sample artifact names to the queue reader. The browser transfer uses the same retention period because both transfers serve the next job.

**LibTorch.** `actions/cache` stores `~/.cache/caliper/libtorch` under a key with `LIBTORCH_VERSION` from `build.yml`. Both `LIBTORCH_VERSION` and `PYTORCH_VERSION` in `cmake/Dependencies.cmake` track the `libtorch` entry in `registry/versions.toml`, and `tools/registry/registry.py` checks both copies.

**Dependency archives.** Jobs across workflows share a source cache for each runner operating system and architecture. Each restore counts as a use when GitHub selects caches for eviction. [Run Failures](#run-failures) describes cache selection and downloads.

**Submodules.** `.github/actions/submodule-cache` stores `.git/modules` under a key with the hash of the pinned submodule commits and sets `CALIPER_KEEP_SUBMODULE_GIT=1`. Then `init-submodules.sh` keeps that folder, checks out each pinned commit from it, and fetches only a commit that it lacks. Jobs that use this action initialize all nine submodules. They share a key per operating system, architecture and set of pins. Only successful jobs on trusted refs can save the cache. The script ends with a line for each submodule that is not at its pinned commit.

**Compiled objects.** [sccache](https://github.com/mozilla/sccache) stores objects on the runner. The compiler, flags and preprocessed source determine which objects it can reuse. The action `.github/actions/compiler-cache` restores one archive for the `sccache` version, operating system, architecture, build configuration and commit. If the exact key is absent, the action looks for the latest archive that matches all fields except the commit.

The action turns the direct mode of `sccache` off. That mode skips the preprocessor and compares only the headers that an earlier compile read. A later commit can add a header that comes first on the include path or that `__has_include` finds. Direct mode then returns the old object. A test of version 0.19.0 on December 22, 2026 gave this wrong result, and the same test without direct mode gave the correct object. A merge depends on these builds, thus the time of the preprocessor is the cost of a correct object.

The build configuration defaults to the job ID. The `macos-release` job uses `macos-build` because the archives on `main` have this name. With the job ID as the name, its first builds find no archive. The `macos-long` job reads the same archives. For the same reason, the shards of `tsan-all` use the name `tsan-main`. The `linux` job uses `linux-build` because the `linux-` prefix also matches `linux-asan` and `linux-tsan`. The release build cannot reuse their instrumented objects.

Build, Sanitizers and the wheel job request a save after the last successful compile step. Only `macos-package` requests a save of the package archive before the installer check. A later test failure does not invalidate compiler outputs. An exact hit needs no save because GitHub Actions cannot replace an archive. The `macos-image` job and Release read the same archive.

The shards of `asan-all` build the same objects and read one archive, and the shards of `tsan-all` do the same. Only the shard `main` of each job requests the save, because one key can have one archive.

The `macos-debug` job has its own archive and saves it after the debug build. Thus a failed debug build does not prevent the save of the release objects. A new archive name has no archive until the first save on `main`. Each build before that compiles every object. For `macos-debug` this took 32 minutes in run 51662765477.

The `macos-release` job builds the Python modules before its save, and the `windows` job builds the SDK instrument. The Windows step also runs the fixture test. The `macos-long` job builds no Python modules. Thus only `macos-release` supplies the shared compiler archive. Without these objects the next build must compile them again.

The repository keeps one archive name for each set of objects. Each native job supplies its archive for a save on `main`.

<!-- by hand: The jobs choose cache keys and save steps. No declaration maps each archive to all its writers and readers. -->
| Archive Name | Producer | Read By |
|---|---|---|
| `macos-build` | `macos-release` | `macos-release`, `macos-long` |
| `macos-debug` | `macos-debug` | `macos-debug` |
| `macos-package` | `macos-package` | `macos-package`, `macos-image`, Release |
| `windows` | `windows` | `windows` |
| `linux-build` | `linux` | `linux` |
| `asan-all` | `asan-all (main)` | Both shards of `asan-all` |
| `tsan-main` | `tsan-all (main)` | The three shards of `tsan-all` |
| `linux-asan`, `linux-tsan` | The job with this name | The job with this name |
| `wheel` | `wheel` | `wheel` |

The archives `tsan-blueprint` of an older job have no reader. A restore takes only the newest archive of a name. Thus the older archives of each name also have no reader, except for a new run of an old commit. At the limit, GitHub removes the entries with the oldest use first, thus these entries go first.

**Docs packages.** `.github/workflows/docs.yml` and `.github/workflows/pages.yml` use the `pip-cache` action with the documentation extra, Python version, platform and `pyproject.toml` hash. When the pinned docs packages do not change, the install step reads them from the cache.

**Cache scope.** The `main-cache` action selects a read-only restore outside trusted runs. The `native-sources` action calls the archive and submodule actions before configure and after success. Other branches can read caches from the default branch. Thus only trusted pushes to `main` can save a compiler archive. Merge groups supply artifacts for [Cache Transfer](#cache-transfer). Pull requests and manual runs supply no cache files to other runs.

**Limit of the compiler cache.** At its limit, `sccache` removes the object with the oldest use, and the same build can need that object later. Thus the limit holds the restored objects and a full set of new ones. The `macos-debug` job needs the most space. Its first hosted build (run 51662765477) had 1074 MiB of objects. Two sets need 2148 MiB, which is more than 2 GiB, thus the limit is 3 GiB. All jobs use this limit.

**Cost in the merge queue.** On a miss, the producer packs and uploads the objects after its last compile. Later tests in that job wait for the transfer. The debug measurement above gives an estimate of one set of objects before compression. The local cache limit includes space for restored objects. To measure the cost, compare the full duration of the same job and its pack and upload times across runs.

**Size and eviction.** Before a save, `save-compiler-cache` removes each object that the job did not use. Without this step, each archive keeps the objects of old commits until it reaches the limit. The step prints the count and the size of the objects that stay. The repository can keep 40 GB of caches (the cache limit of the repository settings on 28 December 2026). GitHub evicts the entries with the oldest use when the caches exceed this limit.

**Cache invalidation causes:**

- A runner image update to MSVC, Xcode, or AppleClang invalidates all entries for that lane.
- A submodule bump invalidates objects of that dependency.
- A change to a widely included header invalidates every translation unit that includes it.
- A global compile flag change invalidates affected units.
- An `sccache` upgrade can invalidate all entries.

### `sccache` Statistics

The summary at the end of a job counts all compiles of the job, because `SCCACHE_IDLE_TIMEOUT=0` keeps the server active during the tests. Check two fields in the `sccache` summary:

- **Cache hits and misses:** A warm run produces mostly hits.
- **Non-cacheable compilations:** `sccache` reports each reason. Known cases include:
  - **MSVC PDB writes (`/Zi`):** Release builds emit none because CMP0141 limits debug flags to Debug and RelWithDebInfo.
  - **Precompiled headers:** Only `glslang` `MachineIndependent` uses them, so Windows sets `CMAKE_DISABLE_PRECOMPILE_HEADERS=ON`.
  - **CMake C++20 module scanning (`-interface`):** One uncached object per build.

## Run Failures

**Downloads.** Configure steps fetch unauthenticated sources from GitHub. The archives use SHA-256 in `cmake/Dependencies.cmake`, except for the Apache Arrow archive.

- Release archives of `nlohmann_json`, and of `zlib` and `curl` on Windows.
- Tag archives of `tomlplusplus`, `doctest`, and `luau`, and of `glslang` on Windows. CMake also fetches tag archives of Vulkan-Headers and `volk` on Windows, and on Linux when `CALIPER_WITH_VULKAN=ON`.
- The Apache Arrow release source archive from the Apache archive server (`src/runtime/instrument_process/arrow.cmake`), checked with the SHA-512 that Apache publishes. It is 17.8 MB, vendors flatbuffers, and has no other download.
- The archive of the pinned commit of the Sternbild design token repository, for jobs that configure Caliper App, Caliper JS, the wheel, or the WGSL library.

The action `.github/actions/source-cache` sets `CALIPER_SOURCE_CACHE_DIR` to one folder for all configure steps of the job. The function `caliper_declare_archive` in `cmake/Dependencies.cmake` checks each required archive against its hash and gives `FetchContent` the local file.

The action first looks for the newest cache for the runner operating system, architecture and pin hash. The hash covers `cmake/Dependencies.cmake`, `cmake/SternbildTokens.cmake` and `src/runtime/instrument_process/arrow.cmake`. If no cache matches the pins, the action tries the newest cache for that system. If no shared cache exists, it tries the old prefix for the workflow and job on that system. The checkout of the `sender` job has no `arrow.cmake`, thus its pin hash never matches and it always takes the newest cache for its system.

Only a successful job that adds an archive to the shared set can supply the full folder for a save. All archives from the old prefix are additions, thus a job that restores them can supply the first shared cache of its system. The `sender` job saves none, because the `linux` job follows it and uses the same archives. A push to `main` saves it directly. A merge group uses [Cache Transfer](#cache-transfer). The key includes the run ID, attempt, job ID and any shard name because GitHub cannot replace a cache.

Two parallel jobs can each add a different archive to a copy of the same folder. A restore takes only the newest match. If a later job needs the other archive, it downloads that archive and keeps the first one. The next save from that job includes both archives. A change of pins or [cache eviction](#caches) can also require a download.

The first configure of the job then downloads the archives that are absent. Each archive gets up to three attempts. A new attempt follows a connection error, a timeout, or an HTTP answer that `curl --retry` lists as temporary, for example 504. The wait is one second before the second attempt and two seconds before the third. A `Retry-After` header in seconds replaces the wait. If the third attempt fails, the configure fails, thus a longer failure of the archive server still stops the job.

`cmake/SternbildTokens.cmake` pins `STERNBILD_TOKENS_TAG` and `STERNBILD_TOKENS_COMMIT`, and `cmake/Dependencies.cmake` holds the hash of the archive of that commit. Set `FETCHCONTENT_SOURCE_DIR_STERNBILD_TOKENS` to a local checkout at the pinned commit for offline configures. A local build that sets no `CALIPER_SOURCE_CACHE_DIR` downloads into its own build folder, as before.

**Windows Test Hangs.** A missing DLL can open a loader dialog on the runner and block the test. Run the executable directly in Bash. Exit code `0xC0000135` indicates a missing DLL.

**Windows stack overflow termination in `caliper_crash_guard_tests`.** The crash guard must re-arm the thread guard page after a contained overflow (`_resetstkoflw` in `src/core/platform/crash_guard_win.cpp`), or a second overflow on the same thread ends the process.
