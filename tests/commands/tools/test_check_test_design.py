"""A change of script steps can leave the number of driver launches unchanged."""

import unittest

from tools import check_test_design as scan
from tools import git_base


class ControlSteps(unittest.TestCase):
    def test_existing_driver_and_replaced_target(self):
        path = "src/app/builder/tests/test_app.cpp"

        def snapshot(verb, name):
            source = f'run(caliper_env::kTestBlueprintUi, "page blueprint; {verb} {name}; quit");'
            return scan.count([(path, source)])["driver"]

        old = snapshot("click", "bar:save")
        new = snapshot("click", "bar:undo")
        change, = git_base.growth(new, old)
        self.assertEqual(change[0].split(), ["click", "bar:undo"])
        self.assertEqual(change[1:], (1, 0, [path]))
        self.assertEqual(list(git_base.growth(snapshot("press", "bar:undo"), old)), [])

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
