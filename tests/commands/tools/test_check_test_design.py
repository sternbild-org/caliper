"""Unit tests for tools/check_test_design.py across all five test design scans."""

from collections import Counter
import unittest

from tools import check_test_design as scan


class FileGrowth(unittest.TestCase):
    def test_removal_in_other_file_or_other_form_does_not_hide_addition(self):
        base = {
            "sleep_for": Counter({"tests/a.cpp": 2}),
            "time.sleep": Counter({"tests/a.py": 1}),
        }
        now = {
            "sleep_for": Counter({"tests/a.cpp": 1, "tests/b.cpp": 1}),
            "time.sleep": Counter({"tests/a.py": 0}),
            "asyncio.sleep": Counter({"tests/a.py": 1}),
        }
        self.assertEqual(
            list(scan.file_growth(now, base)),
            [
                ("tests/a.py", "asyncio.sleep", 1, 0),
                ("tests/b.cpp", "sleep_for", 1, 0),
            ],
        )


class ControlSteps(unittest.TestCase):
    def test_existing_driver_and_replaced_target(self):
        path = "src/app/builder/tests/test_app.cpp"

        def snapshot(verb, name):
            source = f'run(caliper_env::kTestBlueprintUi, "page blueprint; {verb} {name}; quit");'
            return scan.count([(path, source)])["driver"]

        old = snapshot("click", "bar:save")
        new = snapshot("click", "bar:undo")
        change, = scan.file_growth(new, old)
        self.assertEqual(change, (path, "click bar:undo", 1, 0))
        self.assertEqual(list(scan.file_growth(snapshot("press", "bar:undo"), old)), [])

    def test_native_fragments_and_interface_scope(self):
        source = '''
            // "click bar:comment"
            auto message = "click bar:save: disabled or wrong target";
            auto script = "click " /* name */ "bar:save; "
                          "menu panel:rows; " "focus rows";
            run(R"ui(click pause; toggle enabled)ui");
            run("set rate 0.5");
        '''
        path = "tests/commands/app.cpp"
        cases = scan.count([(path, source), ("tests/interface/sub/app.cpp", source)])["driver"]
        self.assertEqual(
            {tuple(step.split()): dict(counts) for step, counts in cases.items()},
            {
                ("click", "bar:save"): {path: 1},
                ("menu", "panel:rows"): {path: 1},
                ("focus", "rows"): {path: 1},
                ("click", "pause"): {path: 1},
                ("toggle", "enabled"): {path: 1},
                ("set", "rate"): {path: 1},
            },
        )

    def test_python_driver_assignment_and_script_list(self):
        source = '''
steps = ["menu tab:one", f"click tab:{name}", "drag primitive:series to canvas 0.2 0.3"]
env = {"CALIPER_TEST_UI=click action:save"}
stroke = f"drag {a} to {b} then {c} hold"
'''
        self.assertCountEqual(
            [step.split() for check, step in scan.python_cases("tests/run.py", source) if check == "driver"],
            [["menu", "tab:one"], ["drag", "primitive:series"], [scan.CPP_DRIVERS["kTestUi"]],
             ["click", "action:save"], ["click", "tab:{}"]],
        )

    def test_shell_and_web_launchers(self):
        driver = scan.CPP_DRIVERS["kTestUi"]
        shell = f"export {driver}='click resume'"
        web = f'const env = {{ {driver}: "click resume" }};'
        cases = scan.count([("tests/run.sh", shell), ("tests/app.ts", web)])["driver"]
        del cases[driver]
        step, = cases
        self.assertEqual(step.split(), ["click", "resume"])
        self.assertEqual(cases[step], {"tests/run.sh": 1, "tests/app.ts": 1})

    def test_gestures_and_observations(self):
        source = '''
            run("item bar:save present; pane focus rows; chat focus; press bar:save; key enter");
            run("click canvas 0.2 0.3; drag panel:world 0 0 to panel:world 1 1; select curves 0.2 0.8");
            run("click graph:canvas; select heat; hover world 0 1; pick world 1 0");
            run("type click bar:save; wait-file flag; release panel:draw_pad 0.5 0.2");
        '''
        self.assertEqual(list(scan.native_cases(source)), [])


class TimeAndRetryScans(unittest.TestCase):
    def test_python_ruff_sleeps_and_flaky_retry(self):
        source = """
import asyncio
import time
import pytest

@pytest.mark.flaky(reruns=2)
async def test_bad():
    time.sleep(1)
    await asyncio.sleep(0.5)
"""
        path = "tests/commands/test_sample.py"
        cases = scan.count([(path, source)])
        self.assertEqual(cases["time"]["time.sleep"][path], 1)
        self.assertEqual(cases["time"]["asyncio.sleep"][path], 1)
        self.assertEqual(cases["retry"]["pytest.mark.flaky"][path], 1)
        self.assertEqual(cases["retry"]["reruns=2"][path], 1)

    def test_cpp_balanced_wait_and_scaled_wait(self):
        source = """
template <typename T>
constexpr T scaled_wait(T bound) { return bound * 1; }

void f() {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const auto d = caliper_test::scaled_wait(limit);
    wait_until([&] {
        s.frame();
        return s.ready();
    }, std::chrono::seconds(15));
    cv.wait_for(lock, caliper_test::scaled_wait(ms));
}
"""
        found = list(scan.native_cases(source))
        self.assertIn(("time", "sleep_for"), found)
        self.assertIn(("time", "scaled_wait(limit)"), found)
        self.assertIn(("time", "scaled_wait(ms)"), found)
        self.assertIn(("time", "wait_until std::chrono::seconds(15)"), found)
        self.assertIn(("time", "wait_for scaled_wait"), found)
        self.assertNotIn(("time", "scaled_wait(T bound)"), found)

    def test_playwright_config_requires_literal_zero(self):
        zero_cfg = "export const browserConfig = { timeout: 0, expect: { timeout: 0 }, retries: 0 };\n"
        bad_cfg = "export const browserConfig = { timeout: CI ? 5000 : 0, actionTimeout: 1000, retries: CI ? 2 : 0 };\n"
        ok = scan.count([("tests/support/browser/playwright.ts", zero_cfg)])
        self.assertEqual(sum(c.total() for c in ok["time"].values()), 0)
        self.assertEqual(sum(c.total() for c in ok["retry"].values()), 0)

        bad = scan.count([("tests/support/browser/playwright.ts", bad_cfg)])
        self.assertEqual(bad["time"]["timeout=expression"]["tests/support/browser/playwright.ts"], 1)
        self.assertEqual(bad["time"]["actionTimeout=1000"]["tests/support/browser/playwright.ts"], 1)
        self.assertEqual(bad["retry"]["Playwright retries=expression"]["tests/support/browser/playwright.ts"], 1)

    def test_setup_retry_and_timeout_flags(self):
        wf = """
run: ctest --repeat-until-pass 3 --timeout 30
# --repeat until-pass:5
set_tests_properties(foo PROPERTIES TIMEOUT 60)
"""
        found = list(scan.setup_cases(wf))
        self.assertIn(("retry", "--repeat-until-pass 3"), found)
        self.assertIn(("time", "--timeout=30"), found)
        self.assertIn(("time", "TIMEOUT=60"), found)


class SkipAndRawReadScans(unittest.TestCase):
    def test_python_and_cpp_skips(self):
        py_src = """
def run():
    print("GPU skipped: no device")
    return 0
"""
        cpp_src = 'void f() { MESSAGE("test skipped: no GPU"); return; }'
        cases = scan.count([("tests/commands/test_s.py", py_src), ("tests/commands/test_s.cpp", cpp_src)])
        self.assertEqual(cases["skip"]["successful exit after a skip message"]["tests/commands/test_s.py"], 1)
        self.assertEqual(cases["skip"]["test skipped: no GPU"]["tests/commands/test_s.cpp"], 1)

    def test_page_spec_raw_reads_and_deduplication(self):
        spec = """
import { expect, test } from '@playwright/test';

test('raw reads', async ({ page }) => {
  await page.waitForTimeout(50);
  await page.evaluate(() => requestAnimationFrame(() => {}));
  await page.waitForFunction(() => true);
  await expect.poll(async () => 1).toBe(1);
  expect(await page.locator('#box').isVisible()).toBe(true);
  expect((await readState(page)).ready).toBe(true);
  await expect(page.locator('#box')).toBeVisible();
});
"""
        path = "web/test/sample.spec.ts"
        cases = scan.count([(path, spec), ("tests/support/browser/helper.spec.ts", spec)])
        self.assertEqual(cases["time"]["waitForTimeout"][path], 1)
        self.assertEqual(cases["raw-read"]["page.evaluate"][path], 1)
        self.assertEqual(cases["raw-read"]["requestAnimationFrame"][path], 1)
        self.assertEqual(cases["raw-read"]["waitForFunction"][path], 1)
        self.assertEqual(cases["raw-read"]["expect.poll"][path], 1)
        self.assertEqual(cases["raw-read"]["prefer-web-first-assertions"][path], 1)
        self.assertEqual(cases["raw-read"]["expect(await ...)"][path], 1)
        # Support files are excluded from raw-read.
        for files in cases["raw-read"].values():
            self.assertNotIn("tests/support/browser/helper.spec.ts", files)

    def test_cpp_frame_loops_and_untimed_waits(self):
        source = """
void wait_until(std::function<bool()> pred) { while (!pred()) {} }

void test_body() {
    for (int i = 0; i < 5; ++i) { app.frame(); }
    for (int i = 0; i < 3; ++i) {
        app.frame([&] { return 1; });
    }
    for (int i = 0; i < 10; ++i) {
        if (app.ready()) break;
        app.frame();
    }
    for (int i = 0; i < 10 && !done; ++i) { app.frame(); }
    for (int i = 0; i < 64; ++i) { values.push_back(i); }
    core.pump_frames(3);
    wait_until([&] { return app.ready(); });
    runner.wait_for(state_is("running"));
    cv.wait(lock, [&] { return ready; });
}
"""
        path = "tests/commands/test_loops.cpp"
        cases = scan.count([(path, source), ("tests/support/wait_helper.cpp", source)])
        self.assertEqual(cases["raw-read"]["fixed-frame-loop"][path], 2)
        self.assertEqual(cases["raw-read"]["pump_frames"][path], 1)
        self.assertEqual(cases["raw-read"]["wait_until"][path], 1)
        self.assertEqual(cases["raw-read"]["wait_for"][path], 1)
        for files in cases["raw-read"].values():
            self.assertNotIn("tests/support/wait_helper.cpp", files)

    def test_driver_wait_steps_outside_support_including_interface(self):
        cpp = 'UiDriver d("click pause; wait 5; select heat; wait 10");'
        py = 'cmd = f"where {scene}; wait 60; wait 400"'
        shell = 'export CALIPER_TEST_UI="where box; wait 20"'
        cases = scan.count([
            ("tests/interface/test_live.cpp", cpp),
            ("sdk/python/tests/test_scene.py", py),
            ("tests/commands/run.sh", shell),
            ("tests/support/driver.py", py),
        ])["raw-read"]
        self.assertEqual(cases["driver wait 5"]["tests/interface/test_live.cpp"], 1)
        self.assertEqual(cases["driver wait 10"]["tests/interface/test_live.cpp"], 1)
        self.assertEqual(cases["driver wait 60"]["sdk/python/tests/test_scene.py"], 1)
        self.assertEqual(cases["driver wait 400"]["sdk/python/tests/test_scene.py"], 1)
        self.assertEqual(cases["driver wait 20"]["tests/commands/run.sh"], 1)
        for files in cases.values():
            self.assertNotIn("tests/support/driver.py", files)


if __name__ == "__main__":
    unittest.main()
