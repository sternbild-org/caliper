"""Check the columns of the reach report against small workflow declarations and inventories."""

import json
import tempfile
import unittest
from collections import defaultdict
from pathlib import Path
from unittest.mock import patch

from tools.ci import check_reach, checks_table, workflow_jobs


class StagesTests(unittest.TestCase):
    def test_required_output_needs_an_event_that_can_run_its_step(self):
        scope = {
            "outputs": {"files": "${{ steps.list.outputs.files }}"},
            "steps": [{"id": "list", "if": "github.event_name == 'push'"}],
        }
        jobs = [
            (Path("ci.yml"), ["pull_request", "push", "workflow_dispatch"], "CI / call", {"uses": "./job.yml"}, []),
            (Path("job.yml"), "workflow_call", "Job / scope", scope, []),
            (Path("job.yml"), "workflow_call", "Job / save",
             {"needs": "scope", "if": "needs.scope.outputs.files != '' && needs.scope.outputs.files != '[]'"}, []),
        ]
        _, _, source, save = workflow_jobs.stages(jobs)
        self.assertEqual(source[2:6], ("yes", "", "yes", "yes"))
        self.assertEqual(save[2:6], ("", "", "yes", ""))

    def test_reusable_job_receives_only_its_callers_events(self):
        jobs = [
            (Path("build.yml"), {"push": {"branches": ["main"]}, "pull_request": "",
                                 "merge_group": "", "workflow_dispatch": ""}, "Build / native",
             {"uses": "./queue.yml", "if": "github.event_name != 'pull_request'"}, []),
            (Path("queue.yml"), "workflow_call", "Queue / check", {}, []),
            (Path("release.yml"), {"push": {"tags": ["v*"]}, "workflow_dispatch": ""}, "Release / package", {}, []),
        ]
        _, native, check, package = workflow_jobs.stages(jobs)
        self.assertEqual(native[2:6], ("", "yes", "yes", "yes"))
        self.assertEqual(check[2:7], (*native[2:6], "workflow_call"))
        self.assertEqual(package[2:7], ("", "", "", "yes", "tags v*"))


class SystemTableTests(unittest.TestCase):
    def test_workflow_options_do_not_hide_a_literal_driver_or_select_a_conditional_file(self):
        step = {"run": """
python3 tests/install/package.py ${{ inputs.image == 'false' && '--without-image' || '' }}
python -m unittest tests/direct.py ${{ inputs.extra && 'tests/extra.py' || '' }}
node ${{ inputs.driver }} --browser
"""}
        self.assertEqual(list(checks_table.step_checks(step)), ["tests/install/package.py", "tests/direct.py"])

    def test_line_continuations_cannot_expose_commands_inside_a_script(self):
        step = {"run": r"""# Example \
python - <<'END'
python tests/body.py
END
example() { echo example
python tests/helper.py
}
python -m unittest \
  tests/direct.py
"""}
        self.assertEqual(list(checks_table.step_checks(step)), ["tests/direct.py"])

    def test_ctest_drivers_take_only_the_gates_of_their_own_inventory(self):
        jobs = [(Path("build.yml"), "push", f"Build / {job}", {"runs-on": runner}, [])
                for job, runner in (("macos-release", "macos-15"), ("linux", "ubuntu-latest"))]
        with tempfile.TemporaryDirectory() as folder, patch.object(checks_table.reach, "ctest_rows", return_value={}):
            root = Path(folder)
            (root / "CMakePresets.json").write_text("{}")
            (root / "macos-release.json").write_text(json.dumps({
                "tests": {"session": ["acceptance"]}, "results": {},
                "scripts": {"tests/commands/hub/e2e.py": ["session"]},
            }))
            (root / "linux.json").write_text(json.dumps({
                "tests": {"session": []}, "results": {"session": "passed"},
                "scripts": {"tests/commands/session.py": ["session"]},
            }))
            table = checks_table.system_table(root, jobs, set(), root)
        self.assertEqual(table.rows, [
            ("session", "Local real model (Mac)", "Build / linux", "", ""),
            ("tests/commands/hub/e2e.py", "Local real model (Mac)", "", "", ""),
            ("tests/commands/session.py", "", "Build / linux", "", ""),
        ])

    def test_declared_projects_match_the_collector_without_a_hosted_inventory(self):
        steps = [
            {"run": "npm run test:browser --workspaces -- --project=audio # --project=comment"},
            {"run": "npx playwright test --project=$PROJECT"},
            {"run": "npx playwright test --project=other", "working-directory": "sdk/js"},
            {"run": "cargo test --locked --manifest-path crate/Cargo.toml | tee log"},
            {"run": "cargo test --manifest-path $DIR/Cargo.toml"},
            {"run": "python - <<'END'\ncargo test --manifest-path nested/Cargo.toml\nEND"},
        ]
        job = "CI / tests"
        spec = {"runs-on": "${{ matrix.os }}", "strategy": {"matrix": {"os": ["macos-15", "windows-latest"]}}}
        jobs = [(Path("ci.yml"), "push", job, spec, steps)]
        expected = [("crate/Cargo.toml", job, "", job, ""), ("web Playwright project audio", "", "", "", job)]
        with tempfile.TemporaryDirectory() as folder, patch.object(checks_table.reach, "ctest_rows", return_value={}):
            root = Path(folder)
            (root / "CMakePresets.json").write_text("{}")
            self.assertEqual(checks_table.system_table(root, jobs, set()).rows, expected)
            (root / "macos-release.json").write_text(json.dumps({
                "tests": {}, "results": {}, "suites": {name: [job] for name, *_ in expected},
            }))
            self.assertEqual(checks_table.system_table(root, jobs, set(), root).rows, expected)

    def test_native_fixtures_of_a_browser_step_keep_their_runner(self):
        job = "Build / parity"
        step = {"name": "Browser parity", "if": "runner.os == 'macOS'", "run": """
# out/caliper_comment
echo out/caliper_argument
python - <<'END'
out/caliper_body
END
elsewhere/caliper_tool
out/caliper_filtered --test-case=one
DATA="$dir" out/caliper_pieces | tee log
out/caliper_draw "$dir" | tee log
"""}
        spec = {"runs-on": "${{ matrix.os }}", "strategy": {"matrix": {"os": ["macos-15", "ubuntu-latest"]}}}
        jobs = [(Path("build.yml"), "push", job, spec, [step])]
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "CMakePresets.json").write_text(json.dumps({
                "configurePresets": [{"name": "native", "binaryDir": "${sourceDir}/out"}],
            }))
            with patch.object(checks_table.reach, "ctest_rows", return_value={}):
                table = checks_table.system_table(root, jobs, set())
            gaps = list(checks_table.gaps(table, jobs, root))
        self.assertEqual(table.rows, [
            ("Browser parity", "", "", "", job),
            ("caliper_draw", job, "", "", ""),
            ("caliper_pieces", job, "", "", ""),
            ("configure preset native", "", "", "", ""),
        ])
        self.assertIn(("caliper_draw", job, "", "", "", "Linux, Windows, browser",
                       "build.yml  if: runner.os == 'macOS'"), gaps)

    def test_only_direct_calls_outside_helpers_and_inline_scripts_select_tests(self):
        script = """helper() {
python tests/helper.py
}
python - <<'END'
python tests/body.py
END
python tests/direct.py # tests/comment.py
"""
        with patch.object(check_reach, "workflows", return_value=[("CI / test", ".", script)]), \
                patch.object(check_reach, "python_cases", return_value=[]), \
                patch.object(check_reach, "browser_suites", return_value={}):
            rows = check_reach.other_suites({})
        self.assertEqual([name for name, jobs in rows.items() if "CI / test" in jobs], ["tests/direct.py"])
        self.assertEqual(list(checks_table.step_checks({"run": script})), ["tests/direct.py"])

    def test_filtered_doctest_run_selects_only_the_literal_cases(self):
        step = {"name": "CPU tests", "run": """
check_cases() {
  check_cases example --test-case=inside
}
# check_cases example --test-case=comment
check_cases "$BUILD_DIR/tests/example" '--test-case=first group*,second*'
check_cases "$BUILD_DIR/tests/example" --test-case="$FILTER"
"""}
        self.assertEqual(list(checks_table.step_checks(step)), [
            "example '--test-case=first group*,second*'", "CPU tests",
        ])

    def test_browser_argument_selects_the_driver_and_step_even_with_a_native_collector(self):
        job = "Views / archive"
        driver = "tools/package/probe.mjs"
        steps = [{"name": "Archive", "run": f"node {driver} --browser"},
                 {"name": "Metadata", "run": "node info.mjs # --browser"}]
        jobs = [(Path("views.yml"), "push", job, {"runs-on": "macos-15"}, steps)]
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "CMakePresets.json").write_text("{}")
            (root / "macos-release.json").write_text(json.dumps({
                "tests": {}, "results": {}, "suites": {driver: [job]},
            }))
            with patch.object(checks_table.reach, "ctest_rows", return_value={}):
                table = checks_table.system_table(root, jobs, set(), root)
        self.assertEqual(table.rows, [
            ("Archive", "", "", "", job),
            ("Metadata", job, "", "", ""),
            ("info.mjs", job, "", "", ""),
            (driver, "", "", "", job),
        ])

    def test_playwright_result_check_has_one_row_for_both_workspace_paths(self):
        commands = {
            "native": "npx playwright test --reporter=list,./check-results.mjs",
            "views": 'npm run test:browser --workspaces -- --reporter=html,"$GITHUB_WORKSPACE/web/check-results.mjs"',
            "other": "npx playwright test --reporter=list,$REPORTER.mjs # --reporter=./comment.mjs",
        }
        jobs = [(Path("ci.yml"), "push", job, {"runs-on": "macos-15"}, [{"run": command}])
                for job, command in commands.items()]
        rows = defaultdict(lambda: defaultdict(set))
        checks_table.selections(jobs, rows)
        self.assertEqual(rows, {"Playwright reporter web/check-results.mjs": {"browser": {"native", "views"}}})

    def test_ctest_result_checks_keep_their_jobs_across_different_step_names(self):
        steps = [
            ("summary", "CTest summary", 'python tools/ci/ctest_summary.py "$(cygpath -m "$OUT")/ctest-junit"'),
            ("cpu", "CPU tests", 'ctest -L cpu\npython3 tools/ci/ctest_summary.py "$OUT/ctest-junit"'),
            ("gpu", "GPU suites", 'python3 tools/sanitizers/sanitizer_expectations.py report.xml --ctest-exit-code "$rc"'),
            ("setup", "Configure", 'python3 "$DRIVER.py" --ctest-exit-code 0 # python3 tools/ci/ctest_summary.py out'),
        ]
        jobs = [(Path("ci.yml"), "push", job, {"runs-on": "ubuntu-latest"}, [{"name": name, "run": command}])
                for job, name, command in steps]
        rows = defaultdict(lambda: defaultdict(set))
        checks_table.selections(jobs, rows)
        self.assertEqual(dict(rows["tools/ci/ctest_summary.py"]), {"Linux": {"summary", "cpu"}})
        self.assertEqual(dict(rows["tools/sanitizers/sanitizer_expectations.py"]), {"Linux": {"gpu"}})
        self.assertNotIn("$DRIVER.py", rows)

    def test_browser_pipeline_keeps_only_the_playwright_file_arguments(self):
        step = {"run": r"""
# npx playwright test test/comment.spec.ts
sh -c '
npx playwright test test/nested.spec.ts
'
FIXTURE="$out" DATA="$dir" \
  npx playwright test --grep @long test/first.spec.ts test/second.spec.ts | tee log.spec.ts
"""}
        self.assertEqual(list(checks_table.step_checks(step)), [
            "web/test/first.spec.ts", "web/test/second.spec.ts",
        ])

    def test_import_pipeline_keeps_the_ruff_selection_separate_from_the_step(self):
        step = {"name": "Check Imports", "run": """
python -m tools.boundaries.check python
git diff --name-only -z HEAD -- '*.py' | xargs -0 -r ruff check --select I --
# git diff -z | xargs -0 -r ruff check --select F --
"""}
        self.assertEqual(list(checks_table.step_checks(step)), ["ruff check --select I", "Check Imports"])

    def test_package_step_names_each_explicit_check(self):
        step = {"name": "Web tests", "run": """
npm ci
"$CALIPER_PYTHON" tools/colors/shared_colors.py --check
npm run typecheck
npm run build:test
npm test
"""}
        self.assertEqual(list(checks_table.step_checks(step)), [
            "tools/colors/shared_colors.py --check", "npm run typecheck", "npm test", "Web tests",
        ])

    def test_inventory_comparison_keeps_its_profile_and_omits_writes(self):
        step = {"name": "Configure", "run": """
python3 tools/ci/check_reach.py inventory "$BUILD_DIR" --profile linux
python tools/ci/check_reach.py inventory build --profile sender --write
python tools/ci/check_reach.py record build
"""}
        self.assertEqual(list(checks_table.step_checks(step)), [
            "tools/ci/check_reach.py inventory --profile linux",
        ])

    def test_grouped_commands_select_only_direct_test_files(self):
        steps = [
            {"working-directory": "web/wasm/test", "run": """
npm ci
node check.mjs --out frame.png
# node comment.mjs
node multi.mjs --destroy 1
"""},
            {"run": """
python tests/commands/hub/e2e.py --build release
sh -c '
python tests/nested.py
'
"$RUNNER_TEMP/env/bin/python" -m pytest -q tests/test_capability.py
python - <<'PY'
python tests/example.py
PY
"""},
        ]
        self.assertEqual([name for step in steps for name in checks_table.step_checks(step)], [
            "web/wasm/test/check.mjs", "web/wasm/test/multi.mjs",
            "tests/commands/hub/e2e.py", "tests/test_capability.py",
        ])

    def test_unittest_pipeline_uses_the_declared_git_pathspecs(self):
        step = {"run": r"""
set -o pipefail
# git ls-files -z -- comment.py | xargs -0 -r python -m unittest -v
sh -c '
git ls-files -z -- nested.py | xargs -0 -r python -m unittest -v
'
git ls-files -z -- 'tests/test_*.py' ':!tests/test_special.py' \
  | xargs -0 -r python -m unittest -v 2>&1 | tee results.log
"""}
        with patch.object(check_reach, "tracked", return_value=["tests/test_docs.py"]) as tracked:
            self.assertEqual(list(checks_table.step_checks(step)), ["tests/test_docs.py"])
        tracked.assert_called_once_with("tests/test_*.py", ":!tests/test_special.py")

    def test_action_name_keeps_the_condition_of_its_anonymous_step(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            workflow = root / ".github/workflows/check.yml"
            action = root / ".github/actions/headers/action.yml"
            workflow.parent.mkdir(parents=True)
            action.parent.mkdir(parents=True)
            workflow.write_text("""
name: CI
on: push
jobs:
  headers:
    strategy: {matrix: {os: [macos-15, ubuntu-latest]}}
    runs-on: ${{ matrix.os }}
    steps:
      - uses: ./.github/actions/headers
""")
            action.write_text("""
name: Headers
description: Check headers.
runs:
  using: composite
  steps:
    - if: runner.os == 'Linux'
      shell: bash
      run: ./check
""")
            jobs = list(workflow_jobs.declarations(root))
        rows = defaultdict(lambda: defaultdict(set))
        checks_table.selections(jobs, rows)
        self.assertEqual(dict(rows["Headers"]), {"Linux": {"CI / headers"}})
        table = checks_table.Table(("Check", *checks_table.SYSTEMS), [("Headers", "", "CI / headers", "", "")], [])
        _, gap = checks_table.gaps(table, jobs)
        self.assertEqual(gap[-1], ".github/actions/headers/action.yml  if: runner.os == 'Linux'")

    def test_direct_test_drivers_keep_their_working_directory(self):
        steps = [
            {"name": "Generator tests", "run": "python3 tests/generator.py --driver tool.py # tests/comment.py"},
            {"name": "Browser scene", "working-directory": "web/wasm/test", "run": "node scene.mjs --out shot.png"},
            {"run": "node -e 'import \"./example.mjs\"'"},
            {"run": "python tests/$DRIVER.py"},
            {"run": "node example.mjs && echo done"},
        ]
        self.assertEqual([name for step in steps for name in checks_table.step_checks(step)], [
            "tests/generator.py", "Generator tests", "web/wasm/test/scene.mjs", "Browser scene",
        ])

    def test_named_suites_keep_each_direct_file_selector(self):
        steps = [
            {"name": "Check fixtures", "run": "python -m unittest tests/a.py tests/b.py # a & b, tests/comment.py"},
            {"name": "Browser fixtures", "working-directory": "web",
             "run": "npx playwright test --project=webgpu test/x.spec.ts test/y.spec.ts"},
            {"run": "python -m pytest && echo tests/script.py"},
        ]
        rows = defaultdict(lambda: defaultdict(set))
        job = "Checks / fixtures"
        checks_table.selections([(Path("ci.yml"), "push", job, {"runs-on": "ubuntu-latest"}, steps)], rows)
        self.assertEqual(rows, {
            "Check fixtures": {"Linux": {job}},
            "tests/a.py": {"Linux": {job}},
            "tests/b.py": {"Linux": {job}},
            "Browser fixtures": {"browser": {job}},
            "web/test/x.spec.ts": {"browser": {job}},
            "web/test/y.spec.ts": {"browser": {job}},
        })

    def test_named_ctest_entries_keep_the_native_runner_of_a_browser_step(self):
        step = {"name": "Browser parity", "run": """
ctest -R '^fixture$' -LE '^manual$'
ctest -R '^(dashboard|panel)$' | tee result
ctest -R '^group_.*$' -E '^excluded$'
# ctest -R '^comment$'
"""}
        job = "Build / comparison"
        jobs = [(Path("build.yml"), "push", job, {"runs-on": "macos-15"}, [step])]
        rows = {name: {"macOS": set()} for name in ("fixture", "dashboard", "panel")}
        rows["Browser parity"] = {"browser": set()}
        checks_table.selections(jobs, rows)
        self.assertEqual(rows, {
            "Browser parity": {"browser": {job}},
            "fixture": {"macOS": {job}},
            "dashboard": {"macOS": {job}},
            "panel": {"macOS": {job}},
        })

    def test_single_anonymous_check_takes_its_action_name_and_callers_condition(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            workflows = root / ".github/workflows"
            workflows.mkdir(parents=True)
            (workflows / "build.yml").write_text("""
name: Build
on: push
jobs:
  probe:
    strategy:
      matrix:
        os: [macos-15, ubuntu-latest]
    runs-on: ${{ matrix.os }}
    steps:
      - uses: ./.github/actions/setup
      - uses: ./.github/actions/probe
        if: runner.os == 'macOS'
""")
            for action, purpose in [("setup", "Install the test tools."), ("probe", "Build and test a starter.")]:
                path = root / ".github/actions" / action
                path.mkdir(parents=True)
                (path / "action.yml").write_text(f"""
name: {action.title()}
description: {purpose}
runs:
  using: composite
  steps:
    - shell: bash
      run: ./driver
""")
            jobs = list(workflow_jobs.declarations(root))
        rows = {"Probe": {"macOS": set()}}
        checks_table.selections(jobs, rows)
        self.assertEqual(rows, {"Probe": {"macOS": {"Build / probe"}}})

    def test_composite_check_needs_both_the_call_and_step_conditions(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            workflow = root / ".github/workflows/build.yml"
            action = root / ".github/actions/probe/action.yml"
            workflow.parent.mkdir(parents=True)
            action.parent.mkdir(parents=True)
            workflow.write_text("""
name: Build
on: push
jobs:
  native:
    strategy:
      matrix:
        os: [macos-15, ubuntu-latest, windows-latest]
    runs-on: ${{ matrix.os }}
    steps:
      - uses: ./.github/actions/probe
        if: runner.os != 'Windows'
""")
            action.write_text("""
name: Probe
runs:
  using: composite
  steps:
    - name: Check Headers
      if: runner.os != 'Linux'
      run: ./check
""")
            jobs = list(workflow_jobs.declarations(root))
        rows = defaultdict(lambda: defaultdict(set))
        checks_table.selections(jobs, rows)
        self.assertEqual(dict(rows["Check Headers"]), {"macOS": {"Build / native"}})
        table = checks_table.Table(("Check", *checks_table.SYSTEMS), [
            ("Check Headers", "Build / native", "", "", ""),
        ], [])
        _, gap = checks_table.gaps(table, jobs)
        self.assertEqual(gap[-1], ".github/actions/probe/action.yml  if: runner.os != 'Linux' | "
                                  ".github/workflows/build.yml  if: runner.os != 'Windows'")

    def test_only_direct_commands_select_presets_and_ctest_labels(self):
        step = """sh -c '
cmake --preset nested
ctest -L nested
'
# cmake --preset comment
cmake --preset direct
ctest -L 'two words'
"""
        self.assertEqual(list(check_reach.cmake_commands(step)), [
            ["cmake", "--preset", "direct"], ["ctest", "-L", "two words"],
        ])

    def test_recorded_job_name_preserves_the_runner_condition_of_a_preset(self):
        job = "Build / compile"
        spec = {"runs-on": "${{ matrix.os }}", "strategy": {"matrix": {"os": ["macos-15", "ubuntu-latest"]}}}
        step = {"if": "runner.os == 'macOS'", "run": "cmake --preset fast"}
        jobs = [(Path("build.yml"), "push", job, spec, [step])]
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "CMakePresets.json").write_text(json.dumps({"configurePresets": [{"name": "fast"}]}))
            ci = root / "tools/ci"
            ci.mkdir(parents=True)
            (ci / "ctest-release.gen.json").write_text(json.dumps({"tests": {"probe": []}}))
            for profile in ("linux", "sender"):
                (ci / f"ctest-{profile}.gen.json").write_text(json.dumps({"tests": ["probe"], "selections": {}}))
            (root / "macos-release.json").write_text(json.dumps({
                "tests": {}, "results": {}, "suites": {"configure preset fast": [job]}}))
            table = checks_table.system_table(root, jobs, set(), root)
            gaps = list(checks_table.gaps(table, jobs, root))
        self.assertIn(("configure preset fast", job, "", "", ""), table.rows)
        self.assertIn(("configure preset fast", job, "", "", "", "Linux, Windows, browser",
                       "build.yml  if: runner.os == 'macOS'"), gaps)

    def test_shared_step_needs_a_matching_matrix_shard(self):
        step = {"name": "Stress suites", "if": "steps.build.outcome == 'success' && env.SHARD == 'stress'",
                "run": "./driver"}
        jobs = []
        for job, shards in (("first", ["main"]), ("second", ["main", "stress"])):
            spec = {"runs-on": "macos-15", "strategy": {"matrix": {"shard": shards}},
                    "env": {"SHARD": "${{ matrix.shard }}"}}
            jobs.append((Path("ci.yml"), "push", job, spec, [step]))
        rows = {"Stress suites": {"macOS": set()}}
        checks_table.selections(jobs, rows)
        self.assertEqual(rows["Stress suites"]["macOS"], {"second"})

    def test_named_suite_steps_include_builds_that_also_run_tests(self):
        names = ["Run CTest Lane", "Run CTest in parallel", "Build the web package for its tests"]
        steps = [{"name": name, "run": "./driver"} for name in [*names, "Build the library"]]
        self.assertEqual([check for step in steps for check in checks_table.step_checks(step)], names)

    def test_only_selected_tests_and_gates_fill_their_own_systems(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".github/workflows").mkdir(parents=True)
            (root / ".github/workflows/build.yml").write_text("""
name: Build
on: pull_request
jobs:
  linux:
    runs-on: ubuntu-latest
    steps:
      - run: ctest -L fast
  sender:
    runs-on: ubuntu-latest
    steps:
      - run: ctest
  windows:
    runs-on: windows-latest
  macos-release:
    runs-on: macos-15
    steps:
      - name: Browser Audio
        run: ./driver
  native:
    strategy:
      matrix:
        include: [{os: macos-15}, {os: windows-latest}]
    runs-on: ${{ matrix.os }}
    steps:
      - run: cmake --preset fast
      - name: Check API
        if: runner.os == 'Windows'
        run: ./check
      - run: |
          # python tools/check_comment.py
          python - <<'PYTHON'
          print('python tools/check_body.py')
          PYTHON
""")
            (root / "CMakePresets.json").write_text(json.dumps({
                "configurePresets": [{"name": "base"}, {"name": "fast", "inherits": "base"}]}))
            ci = root / "tools/ci"
            ci.mkdir(parents=True)
            data = {
                "linux": {"tests": ["fast", "slow"], "selections": {"-L fast": ["fast"]}},
                "sender": {"tests": ["fast"], "selections": {"": ["fast"]}},
                "release": {"tests": {"slow": ["spark"]}},
            }
            for profile, inventory in data.items():
                (ci / f"ctest-{profile}.gen.json").write_text(json.dumps(inventory))
            (root / "windows.json").write_text(json.dumps({
                "tests": {"fast": [], "slow": [], "absent": []}, "results": {"fast": "passed"}}))
            (root / "macos-release.json").write_text(json.dumps({
                "tests": {"slow": []}, "results": {"slow": "not run"},
                "suites": {"web/test/audio.spec.ts:1:1": ["Build / macos-release"]}}))
            jobs = list(workflow_jobs.declarations(root))
            table = checks_table.system_table(root, jobs, set(), root)
        self.assertEqual(table.columns, ("Check", "macOS", "Linux", "Windows", "browser"))
        self.assertEqual(table.rows, [
            ("Browser Audio", "", "", "", "Build / macos-release"),
            ("Check API", "", "", "Build / native", ""),
            ("absent", "", "", "", ""),
            ("configure preset base", "Build / native", "", "Build / native", ""),
            ("configure preset fast", "Build / native", "", "Build / native", ""),
            ("fast", "", "Build / linux, Build / sender", "Build / windows", ""),
            ("slow", "Local GPU (macos)", "DGX Spark", "", ""),
            ("web/test/audio.spec.ts:1:1", "", "", "", "Build / macos-release"),
        ])

    def test_gaps_keep_the_job_and_only_the_declared_system_condition(self):
        step = {"name": "Check Headers", "if": "runner.os == 'Windows'", "run": "./check"}
        jobs = [(Path("check.yml"), "pull_request", "CI / test", {}, [step])]
        table = checks_table.Table(("Check", *checks_table.SYSTEMS), [
            ("Check Headers", "", "", "CI / test", ""),
            ("Everywhere", "mac", "linux", "windows", "web"),
            ("Nowhere", "", "", "", ""),
        ], [])
        _, gap = checks_table.gaps(table, jobs)
        self.assertEqual(gap, ("Check Headers", "", "", "CI / test", "", "macOS, Linux, browser",
                               "check.yml  if: runner.os == 'Windows'"))
