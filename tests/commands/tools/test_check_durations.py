"""Behavior of the source check for product durations."""

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import check_durations as check


class DurationCheck(unittest.TestCase):
    def test_native_forms(self):
        code = """std::chrono::seconds deadline{5};
                  f(std::chrono::milliseconds(20));
                  auto grace = 1'200ms;
                  usleep(999);
                  const double delay_ms = 0.125;"""
        self.assertEqual(list(check.literals("a.mm", code)), [1, 2, 3, 4, 5])

    def test_python_waits_and_defaults(self):
        code = """def work(timeout_s: float = 1.0):
    time.sleep(1e-3)
    return mutex.wait(timeout=0.2 if blocked else limit)
"""
        self.assertEqual(sorted(check.literals("a.py", code)), [1, 2, 3])

    def test_provider_connect_timeout(self):
        code = "t = http.Timeout(total, connect=10.0)"
        self.assertEqual(list(check.literals("a.py", code)), [1])

    def test_unrelated_suffixes(self):
        self.assertEqual(list(check.literals("a.py", "axis_s = 10")), [])
        self.assertEqual(list(check.literals("a.cpp", "int side_s = 10;")), [])

    def test_seconds_comparison(self):
        self.assertEqual(list(check.literals("a.cpp", "if (seconds < 60) stop();")), [1])

    def test_clock_offsets(self):
        self.assertEqual(
            list(check.literals("a.py", "end = time.monotonic() + 1.0")), [1]
        )
        self.assertEqual(list(check.literals("a.ts", "end = Date.now() + 1000;")), [1])

    def test_periods_and_elapsed_time(self):
        code = """config.periodSizeInMilliseconds = 10;
                  double period_s = 0.01;
                  if (now - state.lastStats >= 2.0) update();"""
        self.assertEqual(list(check.literals("a.cpp", code)), [1, 2, 3])

    def test_duration_in_parallel_assignment(self):
        code = "MIN_MS, MAX_MS = limits.minimum, 50.0"
        self.assertEqual(list(check.literals("a.py", code)), [1])

    def test_browser_timer(self):
        code = "setTimeout(() => { refresh(); }, 1_000);"
        self.assertEqual(list(check.literals("a.ts", code)), [1])

    def test_luau(self):
        code = "-- task.wait(90)\nlocal DELAY_SECONDS = 0.5\ntask.wait(1)"
        self.assertEqual(list(check.literals("a.luau", code)), [2, 3])

    def test_zero_and_non_code(self):
        code = """// wait(10);
                  const char* msg = "sleep(5)";
                  /* 9s */ poll(0);"""
        self.assertEqual(list(check.literals("a.cpp", code)), [])

    def test_only_exact_generated_content_is_exempt(self):
        block = (
            "-- BEGIN generated limits\nlocal DELAY_MS = 50\n-- END generated limits"
        )
        code = block + "\n" + block.replace("50", "100")
        text = check.unregistered(code, [block], [])
        self.assertEqual(list(check.literals("a.luau", text)), [5])

    def test_registered_wait_does_not_hide_another_wait(self):
        code = "wait(10); wait(20);\nwait(10);"
        copies = [(re.compile(r"wait\((?P<value>\d+)\)"), 10)]
        text = check.unregistered(code, [], copies)
        self.assertEqual(list(check.literals("a.cpp", text)), [1, 2])
