"""Check the workspace and Run control of a demo instrument at automatic launch.

The test owns both hidden app sessions. Named controls exercise the same input
as Home. A failed check ends the session and reports the missing state.
"""

import os
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "acceptance"))
sys.path.insert(0, str(ROOT / "tests" / "support"))
sys.path.insert(0, str(ROOT / "sdk" / "python"))

from api_start import api_args
from class_separation_instrument import Fail, McpClient
from platforms.desktop import AppLog, NoGpu, check_gpu
from process_end import end_processes

from caliper._env_gen import (
    CALIPER_AGENT_OFFLINE,
    CALIPER_AUTOLAUNCH,
    CALIPER_DATA_DIR,
    CALIPER_HIDDEN,
    CALIPER_RUN_PYTHON,
    CALIPER_TEST_BLUEPRINT_UI,
    CALIPER_TEST_NO_WINDOW,
    CALIPER_TEST_RUN,
    CALIPER_USER_INSTRUMENTS_DIR,
    CALIPER_WORKSPACE,
)


def launch(app, mcp, work, env, home_title=None):
    automatic = home_title is not None
    tab = "decision_boundary" if automatic else "class_separation"
    steps = ["patience event", "setup dismiss"]
    if not automatic:
        steps += ["press section:demos", "press demo:mnist", "press demo-launch:mnist"]
    steps += ["page blueprint", f"tab {tab}", f"touch {work / tab}"]
    if automatic:
        # Keep the requested tab on display until the test reads its published state.
        steps += [f"wait-file {work / 'identified'}", "item page:run present",
                  "press tab:class_separation", "tab class_separation", f"touch {work / 'panel'}"]
    done = work / f"{tab}-checked"
    steps += [f"wait-file {done}", "quit"]
    env = {**env, CALIPER_TEST_BLUEPRINT_UI: "; ".join(steps)}
    process = subprocess.Popen(
        [app, "--hidden", *api_args(work / f"{tab}.api")],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
    )
    log = AppLog(process, work, f"{tab}.log")
    client = None
    try:
        endpoint = log.wait_for_api(Fail)
        # A demo replaces the initial workspace. Connect after the requested tab opens.
        log.wait_for_line(f"[ui] touch {tab}", Fail)
        client = McpClient([mcp, "--api-file", str(endpoint)], env)
        client.request("initialize", {})

        def read(tool, **args):
            answer = client.call(tool, args)
            if answer.get("isError"):
                raise Fail(f"{tool} failed")
            return answer["structuredContent"]

        # A plain workspace has the same tab but never shows Run.
        state, = read("events_wait", snapshot=True, kinds=["app"])["events"]
        if state["instrument"] != tab:
            raise Fail(f"Expected {tab}, got {state['instrument']}")
        if automatic:
            if state["workspace"] != home_title:
                raise Fail(f"Expected the Home demo {home_title}, got {state['workspace']}")
            (work / "identified").touch()
            log.wait_for_line("[ui] touch panel", Fail)
            gate = read("panel_data", panel="class_projection")["source_gate"]
            if (gate["title"], gate["detail"]) != ("Waiting for Data", "Select Run, and the views fill with live data."):
                raise Fail("Class Separation did not offer the first run")
        if read("run_list")["runs"]:
            raise Fail("The demo started a run without a press on Run")
        done.touch()
        log.wait_for_line("[ui] done", Fail)
        if process.wait():
            raise Fail("The hidden app failed at exit")
        return state["workspace"]
    finally:
        if client:
            client.close()
            end_processes(client.p)
        end_processes(process)
        log.reader.join()


def main(app, mcp):
    env = {k: v for k, v in os.environ.items() if not k.startswith("CALIPER_")}
    with TemporaryDirectory(dir=Path.cwd()) as folder:
        work = Path(folder)
        env.update({
            CALIPER_AGENT_OFFLINE: "1",
            CALIPER_DATA_DIR: str(work / "data"),
            CALIPER_HIDDEN: "1",
            CALIPER_RUN_PYTHON: sys.executable,
            CALIPER_TEST_NO_WINDOW: "1",
            CALIPER_TEST_RUN: "1",
            CALIPER_USER_INSTRUMENTS_DIR: str(work / "user"),
            "PYTHONPATH": str(ROOT / "sdk" / "python"),
        })
        # The demo checks the examples feature. No training or native sender is necessary.
        check_gpu(sys.executable, env, Fail, modules=("torchvision",))
        title = launch(app, mcp, work, env)
        workspace = work / "data" / "demos" / "mnist" / "workspace"
        env[CALIPER_WORKSPACE] = str(workspace)
        env[CALIPER_AUTOLAUNCH] = "ai.caliperapp.decision-boundary"
        launch(app, mcp, work, env, title)
        if any((workspace / "runs").glob("*")):
            raise Fail("The demo created a run folder at launch")


if __name__ == "__main__":
    try:
        main(*sys.argv[1:])
    except NoGpu as error:
        print(f"caliper_automatic_launch_acceptance skipped: {error}")
        # CTest reports an unavailable device as not run.
        sys.exit(1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else 77)
    print("caliper_automatic_launch_acceptance passed")
