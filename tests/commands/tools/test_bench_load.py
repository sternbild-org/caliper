"""Unit tests for rate mode run completion in tools/bench/bench_load.py.

This module checks that rate_pass and finish_run stop a managed MNIST run
after it enters the finished state at its final step. It also checks step
mismatch refusal, tail log output, and the rate report table. Each case loads
bench_load inside an isolated import context with a standard-library stand-in
for class_separation_instrument. Thus every test runs without external
packages, a GPU, or a Caliper App binary.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import os
import runpy
import sys
import tempfile
import tomllib
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
BENCH_DIR = ROOT / "tools" / "bench"
SUPPORT_DIR = ROOT / "tests" / "support"
EXAMPLE_DIR = ROOT / "examples" / "mnist"

FINISHED_MNIST_LOGS = (
    "device mps, torch",
    "done  steps=400  elapsed=14.51s  rate=27.6 steps/s  train_loss=0.1200  test_loss=0.0900  test_acc=97.00%",
    "Waiting for device copies. Press CTRL+C to quit.",
)


def renamed_variables(table):
    """Give each declared variable a different name, thus a literal in a tool cannot pass."""
    return {key: f"TEST_{value}" for key, value in vars(table).items() if key.startswith("CALIPER_")}


@contextlib.contextmanager
def load_bench_load():
    """Load tools/bench/bench_load.py in isolation and restore sys.path and sys.modules."""
    stub = types.ModuleType("class_separation_instrument")
    stub.DEFAULT_DATA_DIR = EXAMPLE_DIR
    stub.EXAMPLE_DIR = EXAMPLE_DIR
    stub.AgentSession = object
    stub.Fail = type("Fail", (Exception,), {})
    stub.McpClient = object
    stub.find_built = lambda _name: None

    saved_path = list(sys.path)
    try:
        sys.path[:0] = [str(BENCH_DIR), str(SUPPORT_DIR)]
        with mock.patch.dict(sys.modules, {"class_separation_instrument": stub}):
            sys.modules.pop("bench_load", None)
            sys.modules.pop("bench_load_rate", None)
            spec = importlib.util.spec_from_file_location("bench_load", BENCH_DIR / "bench_load.py")
            if spec is None or spec.loader is None:
                raise RuntimeError("Could not build module spec for bench_load.py")
            module = importlib.util.module_from_spec(spec)
            sys.modules["bench_load"] = module
            spec.loader.exec_module(module)
            yield module
    finally:
        sys.path[:] = saved_path


class FakeApp:
    """Stand-in process handle that stays open while the session runs."""

    returncode = None

    def poll(self):
        return self.returncode


class FakeSession:
    """Stand-in Caliper MCP session for rate mode and finish_run tests."""

    def __init__(self, work: Path, *, initial_state: str = "idle", initial_step: int = 0):
        self.work = work
        self.calls: list[tuple[str, dict | None]] = []
        self.state = initial_state
        self.step = initial_step
        self.exit_code: int | None = None
        self.finished_polls = 0
        self.program_ids: list[str] = []

    def call(self, tool: str, args: dict | None = None):
        self.calls.append((tool, args))
        if tool == "blueprint_open":
            return {}
        if tool == "blueprint_get":
            return {"open": True}
        if tool == "run_start":
            blueprint_path = self.work / "workspace" / "all-programs.blueprint.toml"
            parsed = tomllib.loads(blueprint_path.read_text(encoding="utf-8"))
            self.program_ids = [program["id"] for program in parsed["program"]]
            first_counts = ",".join(f"{name}=1" for name in self.program_ids)
            last_counts = ",".join(f"{name}=200" for name in self.program_ids)
            (self.work / "load.tsv").write_text(
                f"run.step\t{first_counts}\t1000000000\t1000100000\t2\t101\t1\n"
                f"run.step\t{last_counts}\t11000000000\t11000100000\t400\t101\t1\n",
                encoding="utf-8",
            )
            self.state = "finished"
            self.step = 400
            return {"run": {"id": "run-1"}}
        if tool == "run_stop":
            if args != {"run": "run-1"}:
                raise AssertionError(f"unexpected run_stop args: {args!r}")
            self.state = "exited"
            self.exit_code = 0
            return {}
        if tool == "run_logs":
            return {"lines": list(FINISHED_MNIST_LOGS)}
        raise AssertionError(f"unexpected tool call: {tool!r}")

    def runs(self):
        if self.state == "finished":
            self.finished_polls += 1
            if self.finished_polls > 1:
                raise AssertionError(
                    "finish_run polled again while run was finished instead of calling run_stop"
                )
        entry: dict[str, object] = {
            "state": self.state,
            "step": self.step,
            "attached": self.state != "exited",
        }
        if self.exit_code is not None:
            entry["exit_code"] = self.exit_code
        return {"run-1": entry}


class BenchmarkEnvironmentTest(unittest.TestCase):
    def test_call_cost_sets_both_route_switches_before_import(self):
        from tools.registry import env_gen

        modules = {"torch": types.ModuleType("torch"), "caliper": types.ModuleType("caliper")}
        names = renamed_variables(env_gen)
        with (
            mock.patch.dict(sys.modules, modules),
            mock.patch.object(sys, "path", sys.path.copy()),
            mock.patch.dict(os.environ, {}, clear=True),
            mock.patch.multiple(env_gen, **names),
        ):
            runpy.run_path(str(BENCH_DIR / "bench_call_cost.py"))
            switches = dict(os.environ)
        self.assertEqual(switches.pop("TEST_CALIPER_NETIO"), "0")
        self.assertEqual(list(switches.values()), ["0"])
        self.assertLessEqual(switches.keys(), set(names.values()))

    def test_load_isolates_instruments_and_selects_the_driver(self):
        with load_bench_load() as bench, tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            args = types.SimpleNamespace(data_dir=work, app="test-app", python=sys.executable)
            with (
                mock.patch.multiple(bench.env_gen, **renamed_variables(bench.env_gen)),
                mock.patch.dict(os.environ, {"TEST_CALIPER_EMBED_INSTRUMENTS": "inherited"}, clear=True),
                mock.patch.object(bench, "api_args", return_value=[]),
                mock.patch.object(bench.subprocess, "Popen", side_effect=OSError("test launch")) as launch,
                self.assertRaisesRegex(OSError, "test launch"),
            ):
                with bench.hidden_session(args, work, "test driver"):
                    self.fail("The launch must stop at the process boundary.")
            env = launch.call_args.kwargs["env"]
            self.assertNotIn("TEST_CALIPER_EMBED_INSTRUMENTS", env)
            self.assertEqual(env["TEST_CALIPER_USER_INSTRUMENTS_DIR"], str(work / "user"))
            self.assertEqual(env["TEST_CALIPER_TEST_BLUEPRINT_UI"], "test driver")


class BenchLoadRateTest(unittest.TestCase):
    def test_rate_pass_stops_finished_run_and_writes_report(self):
        with load_bench_load() as bench_load, tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            fake_app = FakeApp()
            fake_session = FakeSession(work)
            seen_ui: list[str] = []

            @contextlib.contextmanager
            def fake_hidden_session(_args, session_work, ui):
                seen_ui.append(ui)
                (session_work / "workspace").mkdir(exist_ok=True)
                yield fake_app, fake_session

            rows: list[dict] = []
            with mock.patch.object(bench_load, "hidden_session", fake_hidden_session):
                bench_load.rate_pass(types.SimpleNamespace(), work, 1, rows)

            self.assertEqual(seen_ui, ["setup dismiss; wait-file done; quit"])
            self.assertTrue((work / "workspace" / "mnist.py").is_file())
            self.assertTrue((work / "workspace" / "all-programs.blueprint.toml").is_file())
            self.assertGreater(len(fake_session.program_ids), 0)

            stop_calls = [args for tool, args in fake_session.calls if tool == "run_stop"]
            self.assertEqual(stop_calls, [{"run": "run-1"}])

            self.assertEqual(len(rows), 1)
            row = rows[0]
            self.assertEqual(row["pass"], 1)
            self.assertEqual(row["run_id"], "run-1")
            self.assertEqual(row["steps"], 400)
            self.assertEqual(row["first"]["step"], 2)
            self.assertEqual(row["last"]["step"], 400)
            self.assertAlmostEqual(row["interval_s"], 10.0)
            self.assertAlmostEqual(row["steps_per_s"], 39.8)
            self.assertAlmostEqual(row["loop_steps_per_s"], 27.6)

            tail_log = work / "run-tail.log"
            self.assertTrue(tail_log.is_file())
            self.assertEqual(
                tail_log.read_text(encoding="utf-8"),
                "\n".join(FINISHED_MNIST_LOGS) + "\n",
            )

            buf = io.StringIO()
            meta = {"mode": "rate", "result": "complete"}
            bench_load.report(buf, "rate", meta, rows)
            table_text = buf.getvalue()
            self.assertIn("# MNIST Shared Program Training Rate", table_text)
            self.assertIn(
                "| Pass | Start Step | End Step | Interval s | Interval steps/s | MNIST Loop steps/s |",
                table_text,
            )
            self.assertIn("| 1 | 2 | 400 | 10.000 | 39.80 | 27.6 |", table_text)

    def test_finish_run_rejects_finished_step_mismatch(self):
        with load_bench_load() as bench_load, tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            fake_app = FakeApp()
            fake_session = FakeSession(work, initial_state="finished", initial_step=399)

            with self.assertRaisesRegex(bench_load.Fail, "step 399, expected 400"):
                bench_load.finish_run(fake_app, fake_session, work, "run-1", expected_steps=400)

            stop_calls = [tool for tool, _ in fake_session.calls if tool == "run_stop"]
            self.assertEqual(stop_calls, [])


if __name__ == "__main__":
    unittest.main()
