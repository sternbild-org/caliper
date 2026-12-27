#!/usr/bin/env python3
"""End-to-end acceptance test for the run control of the built-in MNIST demo: Run, Stop and Run Again.

Drives the real hidden Caliper App and ``caliper-mcp`` on the shipped built-in
MNIST demo (``examples/mnist/``):

1. Launches the built-in MNIST demo from the landing screen, then opens a demo
   instrument from its row there. Each launch opens the instrument and starts no
   run, and ``panel.data`` gives the text that asks for the run.
2. Draws a digit in Stroke Evidence with no run. Presses ``page:run`` (**Run**) while a
   file stands in the place of the data folder, thus the script of ``mnist-1`` fails
   before the app attaches to it. Checks the text of the failure in ``panel.data``, that
   the control is there again, and captures ``failed-run.png``. A run that a command starts fails in the
   same way, and the text names that run.
3. Puts the data folder back, presses ``page:run`` and confirms zero review
   cards, and that ``page:stop`` (**Stop**) has the place of the control while
   ``mnist-2`` is ``running`` and while it is ``paused``. The paused model evaluates
   the digit of the time before the failed run.
4. Resumes ``mnist-2`` to completion (step 400, ``state == "finished"``) and
   verifies that the control (now **Run Again**) appears in the page bar,
   capturing ``before-run-again.png``.
5. Presses ``page:run`` and verifies:
   - zero approval cards appear (``cards 0``);
   - the control hides while ``mnist-3`` is live;
   - ``runs/mnist-2`` remains on disk and ``mnist-2`` remains in ``run.list``;
   - ``mnist-3`` starts from step 0, becomes attached, and the open instrument
     follows ``mnist-3`` live, capturing ``after-run-again.png``;
   - Stroke Evidence still has the digit, and its evidence follows ``mnist-3`` to step 400
     with no other edit.
6. Presses the control again, then ``page:stop`` while ``mnist-4`` is live. Verifies that
   ``run.stop`` ends it with the exit code 0, and that **Run Again** is there again,
   capturing ``after-stop.png``.

Usage:
    python tests/acceptance/demo_run_again.py [<capture_dir>]
        [--app <caliper>] [--mcp <caliper-mcp>] [--python <python>]
        [--data-dir <mnist_cache>] [--work <work_dir>] [--ctest] [--browser]

Browser mode has no failed run. It keeps the Open in Browser document through Run Again and waits for
the replacement run's finished event. Then it opens each instrument from the tabs of the page and from the
app window. The other window follows, and both must have the same run and the same kept steps. Then the page draws a
stroke on the pad of Stroke Evidence, and it must show the evaluation that the app window has of this ink. It also
captures the pinned Stroke Evidence viewer. At the end **Run Again** of the page asks for a third run with a card, the
person approves it in the page, and **Stop** of the page ends that run.
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import time
from collections.abc import Callable
from contextlib import ExitStack
from pathlib import Path
from platforms.desktop import AppLog, NoGpu, check_gpu, check_renderer
from queue import Empty, Queue
from threading import Event, Thread

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "support"))

from class_separation_instrument import (
    AgentSession,
    DEFAULT_DATA_DIR,
    EXAMPLE_DIR,
    Fail,
    McpClient,
    ROOT,
    alive,
    find_built,
    inspect_png_rgba,
    pids_of,
)
from api_start import api_args
from finished_stock import stroke_evidence_result
from process_end import end_processes
from stroke_evidence_proof import MNIST_MEAN, MNIST_STD

if str(ROOT / "sdk" / "python") not in sys.path:
    sys.path.insert(0, str(ROOT / "sdk" / "python"))

from caliper._env_gen import (  # noqa: E402
    CALIPER_AGENT_OFFLINE,
    CALIPER_API,
    CALIPER_AUTOLAUNCH,
    CALIPER_DATA_DIR,
    CALIPER_EXIT_AFTER,
    CALIPER_HIDDEN,
    CALIPER_INSTRUMENT_PATH,
    CALIPER_MNIST_DATA_DIR,
    CALIPER_RUN_PYTHON,
    CALIPER_TEST_APPROVALS,
    CALIPER_TEST_BLUEPRINT_UI,
    CALIPER_TEST_BLUEPRINT_UI_SHOTS,
    CALIPER_TEST_NO_WINDOW,
    CALIPER_TEST_RUN,
    CALIPER_USER_INSTRUMENTS_DIR,
    CALIPER_WINDOW_SIZE,
)


# Named bounds from existing acceptance suites and demo manifests (examples/mnist/demo.toml --steps 400).
SKIP_CODE = 77                  # tests/CMakeLists.txt SKIP_RETURN_CODE 77
DEMO_STEPS = 400                # examples/mnist/demo.toml --steps 400
DEMO_ROW = "ai.caliperapp.decision-boundary"   # examples/mnist/instruments/decision_boundary/decision_boundary.caliper.toml


def native_running_run(s: AgentSession, previous: str | None = None) -> dict | None:
    runs = s.runs()
    return next(
        (r for r in runs.values() if (previous is None or r["id"] != previous)
         and r.get("managed") and r.get("attached") and r.get("state") == "running" and (r.get("step") or 0) >= 2),
        None,
    )


def check_ui_panel_ready(s: AgentSession, panel: str) -> dict:
    reply = s.call("panel_data", {"panel": panel})
    data = reply.get("data") or {}
    gate = reply.get("source_gate") or {}
    if reply.get("error") or gate.get("unavailable") or data.get("loading"):
        raise Fail(f"{panel} is not ready: error={reply.get('error')} gate={gate}")
    piece = data.get("ui_piece")
    if piece and (piece.get("state") != "ready" or piece.get("error")):
        raise Fail(f"{panel} UI piece error: {piece}")
    return data


def browser_outcome(event):
    if isinstance(event, Exception):
        raise Fail(str(event)) from event
    if event is None:
        raise Fail("The app closed its log before the browser evidence was complete")
    if isinstance(event, bytes) and event.startswith((b"[ui] stopped", b"[ui] done", b"[live] attach failed: ")):
        raise Fail("The app stopped the UI script or refused the run attachment. See app.log.")
    return event


def browser_run_events(s: AgentSession, run: str, handoffs, clicked: Path | None = None,
                       on_launch: Callable[[dict], None] | None = None) -> dict:
    cursor = s.cursor
    launch = finish = None
    click = None
    while True:
        try:
            while True:
                event = browser_outcome(handoffs.get(block=False))
                if isinstance(event, dict):
                    raise Fail("The browser finished before the driver sent the replacement run events")
                if clicked and event == f"[ui] touch {clicked.name}".encode():
                    if not clicked.is_file():
                        raise Fail("The app did not record the Run Again press")
                    click = clicked.name
                    clicked = None
        except Empty:
            pass
        if finish is not None and clicked is None:
            events = {"launch": launch, "finish": finish}
            if click is not None:
                events["click"] = click
            return events
        reply = s.call("events_wait", {"cursor": cursor, "kinds": ["run"]})
        cursor = reply["cursor"]
        s.cursor = cursor
        if reply.get("lost"):
            raise Fail(f"The runner event sequence overflowed for {run}")
        for event in reply["events"]:
            if event.get("change") != "runner" or event.get("run") != run:
                continue
            if event.get("state") == "starting" and launch is None:
                launch = event
                if on_launch is not None:
                    on_launch(event)
            elif event.get("state") == "finished":
                if launch is None:
                    raise Fail(f"The finished run has no launch event: {run}")
                finish = event
            elif event.get("state") in ("failed", "exited", "stopped"):
                raise Fail(f"The run ended before its finish event: {run}")


def compare_tab(s: AgentSession, instrument: str, page: dict, run: str) -> None:
    """The page shows the instrument, thus the app window has the same one, with the same run and the same kept steps."""
    if (shown := s.call("blueprint_get")["id"]) != instrument:
        raise Fail(f"the page shows {instrument}, and the app window has {shown}")
    step = s.call("run_state", {"run": run})["step"]
    app = s.call("cursor_get")
    kept = {key: app["cursor"][key] for key in ("first", "latest", "step", "live")}
    got = {key: page["cursor"][key] for key in kept}
    if got != kept or page["run"] != run or page["load"] != "finished" or page["step"] != step:
        raise Fail(f"{instrument}: the page shows {page}, and the app window has {app['cursor']} at step {step} of {run}")


def failed_run(s: AgentSession, run: str) -> dict:
    """Waits until the script of the run failed and the panel names this failure."""
    s.run = run
    failed = s.until(f"{run} failed", lambda: (lambda r: r if r and r["state"] == "failed" else None)(s.runs().get(run)),
                     trains=True)
    s.run = None
    why = f"The script ended with exit code {failed['exit_code']}. The output is in runs/{run}/output.log."
    s.until(f"the failure of {run} in the panel",
            lambda: (lambda g: g["title"] == "Run Failed" and g["detail"] == why)(
                s.call("panel_data", {"panel": "class_projection"})["source_gate"]))
    return failed


def check_stopped(run: dict) -> None:
    """The press reached the run as ``run.stop``, which alone sets ``stopping``, and the script ended by itself."""
    if (run["state"], run["stopping"], run["exit_code"]) != ("exited", True, 0):
        raise Fail(f"Stop did not end the run: {run}")


def draw_in_the_page(s: AgentSession, browser, read_browser, browser_reply, send) -> dict:
    """The page draws a 7 on the pad of the app window, the model evaluates the ink, and both show the same result."""
    s.call("instrument_open", {"id": "stroke_evidence"})
    for message in ({"id": "stroke_evidence", "by": "app"}, {"draw": True}):
        read_browser(browser, f"the pen: {message}")
        send(browser, json.dumps(message))
        shown = browser_reply()
    if set(shown["actions"][:-1]) != {"ink"} or shown["actions"][-1] != "release" or shown["points"] < 5:
        raise Fail(f"the page did not send its stroke: {shown}")
    # The page answers after the last evaluation, thus the app window has no later one.
    while (result := stroke_evidence_result(s, DEMO_STEPS)) is None:
        s.pace()
    if result.evaluation_id != shown["evaluation"]:
        raise Fail(f"the page shows the evaluation {shown['evaluation']}, and the app window has {result.evaluation_id}")
    ink = result.values["eval_input"][1].reshape(28, 28) * MNIST_STD + MNIST_MEAN
    if min(ink[4:12].max(), ink[18:24].max()) < 0.9:
        raise Fail(f"the ink has not both ends of the stroke: rows {ink.max(axis=1).round(2).tolist()}")
    return {**shown, "digit": int(result.values["eval_probs"][1].argmax())}


def drive(args: argparse.Namespace) -> dict:
    app_exe = args.app or find_built("caliper")
    mcp_exe = args.mcp or find_built("caliper-mcp")
    for label, exe in (("caliper", app_exe), ("caliper-mcp", mcp_exe)):
        if not exe or not Path(exe).is_file():
            raise Fail(f"{label} binary is not built")

    if args.browser:
        if not shutil.which("node") or not (ROOT / "node_modules/@playwright/test").exists():
            raise Fail("the browser session requires Node and the web Playwright dependencies")
        sys.path.insert(0, str(ROOT / "tests/acceptance/programmable_graphics"))
        import viewer_driver as viewer

    for rel in (
        "demo.toml",
        "mnist.py",
        "instruments/class_separation/class_separation.caliper.toml",
        "instruments/class_separation/class_separation.blueprint.toml",
    ):
        if not (EXAMPLE_DIR / rel).is_file():
            raise Fail(f"missing built-in MNIST demo file: {EXAMPLE_DIR / rel}")

    env = {
        k: v for k, v in os.environ.items()
        if k not in (CALIPER_API, CALIPER_AUTOLAUNCH, CALIPER_EXIT_AFTER, CALIPER_INSTRUMENT_PATH)
        and not k.startswith("CALIPER_RUN_")
    }
    env["PYTHONPATH"] = str(ROOT / "sdk" / "python") + os.pathsep + env.get("PYTHONPATH", "")

    check_gpu(args.python, env, Fail)

    data_dir = Path(args.data_dir).expanduser().resolve()
    if not (data_dir / "MNIST" / "raw").exists():
        raise Fail(f"cached MNIST dataset not found under {data_dir}")

    work = Path(args.work).resolve()
    if work.exists():
        shutil.rmtree(work)
    (work / "data").mkdir(parents=True)
    (work / "user").mkdir()
    capture_dir = Path(args.capture_dir).resolve()
    capture_dir.mkdir(parents=True, exist_ok=True)
    for png in ("failed-run.png", "before-run-again.png", "after-run-again.png", "after-stop.png"):
        (capture_dir / png).unlink(missing_ok=True)

    approvals = work / "approvals.txt"
    approvals.write_text("", encoding="utf-8")
    app_log = work / "app.log"

    browser_gate = work / "open-browser"
    restart_gate = work / "restart-after-browser"
    browser_link = work / "browser-link"
    if args.browser:
        first_run = [f"touch {work / 'demo_open'}", "press page:run"]
        browser_steps = [f"wait-file {browser_gate}", "press page:browser", f"wait-file {restart_gate}"]
        replacement = [f"wait-file {work / 'run2_finished'}"]
        kept_ink = []
        # The page starts the third run and stops it.
        stop = ["item page:stop present", "item page:run present"]
    else:
        # The launch starts no run, and neither does the row of a demo instrument on Home. The press of the control does.
        # The control must stay absent while the first run trains or pauses.
        first_run = [
            "item page:run present", "press page:home", "page landing", "press section:instruments",
            "press instrument:decision_boundary", f"landing selected {DEMO_ROW}", "key enter",
            "page blueprint", "tab decision_boundary", "item page:run present", "press tab:class_separation",
            "tab class_separation", "item page:run present", f"touch {work / 'demo_open'}",
            f"wait-file {work / 'no_run_checked'}",
            # The digit is drawn with no run, and no later step edits it.
            "tab ready stroke_evidence", "press tab:stroke_evidence", "tab stroke_evidence", "pen ready",
            "click ui:draw_pad:7", "leave", "press tab:class_separation", "tab class_separation", "press page:run",
            f"wait-file {work / 'run_failed'}", "item page:run present", "shot-event failed-run",
            f"touch {work / 'failed_run_shown'}", f"wait-file {work / 'data_restored'}", "press page:run",
            f"wait-file {work / 'run1_running'}", "cards 0", "item page:run absent", "item page:stop present",
            f"touch {work / 'run1_running_checked'}",
            f"wait-file {work / 'run1_paused'}", "item page:run absent", "item page:stop present",
            f"touch {work / 'run1_paused_checked'}", "press tab:stroke_evidence", "tab stroke_evidence",
            f"touch {work / 'digit_shown'}", f"wait-file {work / 'digit_evaluated'}",
            "press tab:class_separation", "tab class_separation",
        ]
        browser_steps = []
        replacement = [f"wait-file {work / 'run2_live'}", "cards 0", "item page:run absent"]
        kept_ink = ["press tab:stroke_evidence", "tab stroke_evidence"]
        stop = [f"wait-file {work / 'run3_wanted'}", "item page:run present", "press page:run", f"wait-file {work / 'run3_live'}",
                "item page:stop present", "item page:run absent", "press page:stop", "item page:run present", "shot-event after-stop",
                f"touch {work / 'run3_stopped'}"]
    ui_steps = [
        "patience event",
        "setup dismiss",
        "press section:demos",
        "press demo:mnist",
        "press demo-launch:mnist",
        "page blueprint",
        "tab class_separation",
        *first_run,
        # Capture the available action after the first run ends.
        f"wait-file {work / 'run1_finished'}",
        "item page:run present",
        "shot-event before-run-again",
        *browser_steps,
        "press page:run",
        *(() if args.browser else ("item page:run absent", "cards 0")),
        f"touch {work / 'run_again_clicked'}",
        *replacement,
        "shot-event after-run-again",
        *kept_ink,
        f"touch {work / 'run2_captured'}",
        *stop,
        f"wait-file {work / 'end'}",
        "quit",
    ]

    # The script makes its data folder before it opens the stream, and a file in that place stops it there.
    script_data = data_dir if args.browser else work / "mnist"
    if not args.browser:
        script_data.write_text("", encoding="utf-8")

    app_env = dict(env)
    app_env.update({
        CALIPER_AGENT_OFFLINE: "1",
        CALIPER_HIDDEN: "1",
        CALIPER_TEST_NO_WINDOW: "1",
        CALIPER_TEST_RUN: "1",
        CALIPER_DATA_DIR: str(work / "data"),
        CALIPER_USER_INSTRUMENTS_DIR: str(work / "user"),
        CALIPER_WINDOW_SIZE: "1440x900",
        CALIPER_RUN_PYTHON: args.python,
        CALIPER_MNIST_DATA_DIR: str(script_data),
        CALIPER_TEST_APPROVALS: str(approvals),
        CALIPER_TEST_BLUEPRINT_UI: "; ".join(ui_steps),
        CALIPER_TEST_BLUEPRINT_UI_SHOTS: str(capture_dir),
    })

    if args.browser:
        app_env["CALIPER_TEST_OPEN_URL"] = str(browser_link)

    demo_ws = work / "data" / "demos" / "mnist" / "workspace"
    runs_dir = demo_ws / "runs"
    app: subprocess.Popen | None = None
    mcp: McpClient | None = None
    pids: set[int] = set()
    app_fh = app_log.open("wb") if args.browser else None
    browser_scope = ExitStack()
    api_reader = log_reader = None
    browser_readers = []
    browser_result = None
    transcript = (work / "transcript.jsonl").open("w", encoding="utf-8")

    def read_browser(browser, mode):
        def read():
            try:
                handoffs.put(viewer.page_result(browser, "webgpu", mode))
            except Exception as error:
                handoffs.put(error)
        reader = Thread(target=read)
        reader.start()
        browser_readers.append(reader)

    def browser_reply():
        while True:
            outcome = browser_outcome(viewer.handed(handoffs, "the browser evidence"))
            if isinstance(outcome, dict):
                return outcome

    try:
        app = subprocess.Popen(
            [str(app_exe), "--hidden", *api_args(work / "api-token")],
            env=app_env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE if args.browser else subprocess.STDOUT,
            text=not args.browser,
        )
        if args.browser:
            handoffs = Queue()
            api_outcome = Event()
            api_reader = Thread(target=viewer.wait_for_api, args=(app.stdout, api_outcome))
            log_reader = Thread(target=viewer.drain_app_log, args=(app.stderr, app_fh, handoffs, api_outcome, True))
            api_reader.start()
            log_reader.start()
        api_file = work / "data" / "api.json"
        if args.browser:
            api_outcome.wait()
            if not api_file.is_file():
                raise Fail("The app did not start its API. See app.log.")
            viewer.wait_for_marker(handoffs, work / "demo_open")
            check_renderer(app_log.read_text(errors="replace"), Fail)
            mcp = McpClient([str(mcp_exe), "--api-file", str(api_file)], app_env)
            mcp.request("initialize", {})
            s = AgentSession(mcp, approvals, transcript, app)
            first = browser_run_events(s, "mnist-1", handoffs)
            (work / "run1_finished").touch()
            url = viewer.open_in_browser(handoffs, browser_gate, browser_link, "class_separation")
            with viewer.browser_page(url, "webgpu", "run-again", work / "browser-run-again.log",
                                     session=True, captures=capture_dir) as browser:
                viewer.send(browser, "mnist-1")
                read_browser(browser, "before Run Again")
                before = browser_reply()
                read_browser(browser, "finished replacement")
                restart_gate.touch()
                second = browser_run_events(
                    s, "mnist-2", handoffs, work / "run_again_clicked",
                    on_launch=lambda event: viewer.send(browser, json.dumps(event)),
                )
                viewer.send(browser, json.dumps(second))
                after = browser_reply()
                instruments = sorted(path.name for path in (EXAMPLE_DIR / "instruments").iterdir())
                tabs = {"page": {}, "app": {}}
                for by, shown in tabs.items():
                    # The first instrument of a round is not the last one of the round before.
                    for instrument in instruments:
                        read_browser(browser, f"{instrument} from the {by}")
                        if by == "app":
                            s.call("instrument_open", {"id": instrument})
                        viewer.send(browser, json.dumps({"id": instrument, "by": by}))
                        shown[instrument] = browser_reply()
                        compare_tab(s, instrument, shown[instrument], "mnist-2")
                pen = draw_in_the_page(s, browser, read_browser, browser_reply, viewer.send)
                s.call("instrument_open", {"id": "class_separation"})
                runs = s.runs()
                if runs["mnist-1"].get("attached") or not runs["mnist-2"].get("attached"):
                    raise Fail("Run Again did not replace the attached run")
                (work / "run2_finished").touch()
                viewer.wait_for_marker(handoffs, work / "run2_captured")
                s.call("instrument_open", {"id": "stroke_evidence"})
                viewer_url = json.loads(api_file.read_text())["blueprint_url"] + "&instrument=stroke_evidence"
                with viewer.browser_page(viewer_url, "webgpu", "read-only", work / "browser-read-only.log",
                                         captures=capture_dir) as pinned:
                    read_browser(pinned, "read-only Stroke Evidence")
                    read_only = browser_reply()
                read_browser(browser, "Run Again of the page")
                viewer.send(browser, json.dumps({"id": "mnist-3", "by": "run"}))
                started = browser_reply()
                # The card names the Python that the press in the app window takes.
                if args.python not in "\n".join(started["card"]["lines"]):
                    raise Fail(f"the card of the page does not name the Python of the app: {started}")
                if s.runs()["mnist-3"]["args"] != s.runs()["mnist-2"]["args"]:
                    raise Fail(f"the page started another run than the app window: {s.runs()}")
                read_browser(browser, "Stop of the page")
                viewer.send(browser, json.dumps({"id": "mnist-3", "by": "stop"}))
                stopped = browser_reply()
                viewer.send(browser, "end")
            check_stopped(s.runs()["mnist-3"])
            browser_result = {"before": before, "first_events": first, "after": after, "tabs": tabs, "pen": pen,
                              "finished_event": second["finish"], "viewer": read_only, "started": started, "stopped": stopped}
            (capture_dir / "browser-run-again.json").write_text(json.dumps(browser_result, indent=2) + "\n")
            (work / "end").touch()
            if app.wait() != 0:
                raise Fail(f"app exited with code {app.returncode}")
            log_reader.join()
            if "[ui] done" not in app_log.read_text(encoding="utf-8", errors="replace"):
                raise Fail("UI script did not finish cleanly")
            return {"run1_id": "mnist-1", "run2_id": "mnist-2", "browser": browser_result}

        log = AppLog(app, work)
        log_reader = log.reader
        log.wait_for_api(Fail)

        # 1. Both launches of the person opened the demo, and neither started a run. The workspace switch closes the
        # previous command queue. Only connect after the switch.
        log.wait_for_line("[ui] touch demo_open", Fail)

        mcp = McpClient([str(mcp_exe), "--api-file", str(api_file)], app_env)
        mcp.request("initialize", {})
        s = AgentSession(mcp, approvals, transcript, app, log)
        if (runs := s.runs()) or (runs_dir.is_dir() and any(runs_dir.iterdir())):
            raise Fail(f"a launch of the demo started a run: {runs or list(runs_dir.iterdir())}")
        gate = s.call("panel_data", {"panel": "class_projection"})["source_gate"]
        if (gate["title"], gate["detail"]) != ("Waiting for Data", "Select Run, and the views fill with live data."):
            raise Fail(f"the panel does not ask for the run: {gate}")
        (work / "no_run_checked").touch()

        # 2. The script of the first run fails before the app attaches to it. The page names the failure.
        lost = "mnist-1"
        failed = failed_run(s, lost)
        (work / "run_failed").touch()
        s.until("the UI script reaches failed_run_shown", (work / "failed_run_shown").is_file)
        # A run that a command starts fails in the same way, and the page names that run and no longer the first one.
        s.call("run_start", {"script": "mnist.py", "args": ["--steps", "1"], "id": "by-command"})
        failed_run(s, "by-command")
        script_data.unlink()
        script_data.symlink_to(data_dir, target_is_directory=True)
        (work / "data_restored").touch()

        # 3. The next press starts a run. While it is live (running), the control must be absent.
        s.run = "mnist-2"
        rid1 = s.until("mnist-2 running", lambda: native_running_run(s, lost), trains=True)["id"]
        if rid1 != "mnist-2":
            raise Fail(f"expected the run id 'mnist-2' after the failed run, got {rid1!r}")
        pids.update(pids_of(demo_ws / "mnist.py"))
        (work / "run1_running").touch()
        s.until("the UI script reaches run1_running_checked", (work / "run1_running_checked").is_file, trains=True)

        # The run is paused: the control must stay absent.
        s.call("run_pause", {"op": "pause", "run": rid1})
        s.until(f"{rid1} paused", lambda: s.runs().get(rid1, {}).get("state") == "paused", trains=True)
        (work / "run1_paused").touch()
        s.until("the UI script reaches run1_paused_checked", (work / "run1_paused_checked").is_file)

        # The digit is older than the failed run, and the paused model gives it its first evidence.
        # Before the tab changes, the open instrument has no pad.
        s.until("the UI script reaches digit_shown", (work / "digit_shown").is_file)
        digit = s.until("evidence of the digit in the paused run", lambda: stroke_evidence_result(s))
        ink = digit.values["eval_input"][1]
        if np.ptp(ink) == 0:
            raise Fail("Stroke Evidence evaluated an empty pad")
        (work / "digit_evaluated").touch()

        # 4. Resume the run to finished (step 400), then capture before-run-again.png and press Run Again.
        s.call("run_pause", {"op": "resume", "run": rid1})
        run1_done = s.until(
            f"{rid1} finished at step {DEMO_STEPS}",
            lambda: (lambda r: r if r and r.get("state") == "finished" and r.get("step") == DEMO_STEPS else None)(
                s.runs().get(rid1)
            ),
        )
        s.until(
            f"class_separation ready at step {DEMO_STEPS}",
            lambda: all(
                not ((s.call("panel_data", {"panel": p}).get("data") or {}).get("loading"))
                for p in ("class_projection", "digit_inspector")
            ),
        )
        (work / "run1_finished").touch()
        s.until("the UI script reaches run_again_clicked", (work / "run_again_clicked").is_file)

        # 5. The next run starts from step 0, hides Run Again, preserves the earlier run, and becomes the followed run.
        s.run = "mnist-3"
        rid2 = s.until("mnist-3 running and attached", lambda: native_running_run(s, rid1), trains=True)["id"]
        if rid2 != "mnist-3":
            raise Fail(f"expected the run id 'mnist-3' after Run Again, got {rid2!r}")
        pids.update(pids_of(demo_ws / "mnist.py"))

        def run2_followed():
            cursor_reply = s.call("cursor_get", {})
            cursor = cursor_reply.get("cursor") or {}
            sources = {src["id"]: src for src in cursor_reply.get("sources") or []}
            acc = sources.get("accuracy")
            logits = sources.get("probe_logits")
            if not cursor.get("live"):
                return None
            if not acc or acc.get("first") != 0 or acc.get("last", DEMO_STEPS) >= DEMO_STEPS - 1 or acc.get("last", -1) < 1:
                return None
            if not logits or logits.get("first") != 0 or logits.get("last", DEMO_STEPS) >= DEMO_STEPS or logits.get("last", -1) < 2:
                return None
            for p in ("class_projection", "digit_inspector"):
                d = s.call("panel_data", {"panel": p}).get("data") or {}
                if d.get("loading") or (d.get("ui_piece") or {}).get("state") != "ready":
                    return None
            return cursor_reply

        run2_cursor = s.until(f"instrument following {rid2} from step 0", run2_followed, trains=True)
        run2_step_observed = run2_cursor["cursor"]["step"]
        if run2_step_observed >= DEMO_STEPS:
            raise Fail(f"expected instrument cursor on {rid2} below step {DEMO_STEPS}, got {run2_cursor}")

        all_runs = s.runs()
        if rid1 not in all_runs:
            raise Fail(f"earlier run {rid1} disappeared from run.list: {list(all_runs)}")
        if all_runs[rid1].get("state") != "finished" or all_runs[rid1].get("attached"):
            raise Fail(f"unexpected state for earlier run {rid1}: {all_runs[rid1]}")
        if not (runs_dir / rid1).is_dir():
            raise Fail(f"earlier run folder missing: {runs_dir / rid1}")
        if not (runs_dir / rid2).is_dir():
            raise Fail(f"new run folder missing: {runs_dir / rid2}")

        check_ui_panel_ready(s, "class_projection")
        check_ui_panel_ready(s, "digit_inspector")

        (work / "run2_live").touch()
        s.until("the UI script reaches run2_captured", (work / "run2_captured").is_file)

        # The digit is still on the pad, and its evidence follows the new run to its last step.
        last = s.until(f"evidence of the digit at step {DEMO_STEPS}", lambda: stroke_evidence_result(s, DEMO_STEPS))
        np.testing.assert_array_equal(last.values["eval_input"][1], ink, err_msg="The digit changed")

        # 6. The person stops the next run while it is live, and the control offers Run Again.
        (work / "run3_wanted").touch()
        s.run = "mnist-4"
        rid3 = s.until("mnist-4 running and attached", lambda: native_running_run(s, rid2), trains=True)["id"]
        s.run = None
        (work / "run3_live").touch()
        s.until("the UI script reaches run3_stopped", (work / "run3_stopped").is_file)
        check_stopped(s.runs()[rid3])

        (work / "end").touch()
        rc = app.wait()
        if rc != 0:
            raise Fail(f"app exited with code {rc}:\n{app_log.read_text()[-1600:]}")

        if log_reader:
            log_reader.join()
        log_text = app_log.read_text(encoding="utf-8", errors="replace")
        if "[ui] done" not in log_text:
            raise Fail(f"UI script did not finish cleanly:\n{log_text[-1600:]}")

        captures_info = {}
        for name in ("failed-run", "before-run-again", "after-run-again", "after-stop"):
            shot_path = capture_dir / f"{name}.png"
            if not shot_path.is_file():
                raise Fail(f"missing capture {shot_path}")
            w, h, ctype, distinct = inspect_png_rgba(shot_path.read_bytes())
            if w <= 0 or h <= 0 or distinct <= 1:
                raise Fail(f"capture {shot_path} looks blank or malformed: {w}x{h} distinct={distinct}")
            captures_info[name] = {
                "path": str(shot_path),
                "width": w,
                "height": h,
                "color_type": ctype,
                "distinct": distinct,
            }

        return {
            "failed_run": {"id": lost, "exit_code": failed["exit_code"]},
            "run1_id": rid1,
            "run1_final_step": run1_done["step"],
            "run2_id": rid2,
            "run2_observed_step": run2_step_observed,
            "digit_steps": [digit.step, last.step],
            "run_list_ids": sorted(all_runs.keys()),
            "run1_folder_kept": (runs_dir / rid1).is_dir(),
            "run2_folder_created": (runs_dir / rid2).is_dir(),
            "captures": captures_info,
        }
    finally:
        primary_exc = sys.exc_info()[0]
        browser_scope.__exit__(*sys.exc_info())
        browser_link.unlink(missing_ok=True)
        try:
            pids.update(pids_of(demo_ws / "mnist.py"))
        except Exception:
            pass
        transcript.close()
        if mcp is not None:
            mcp.close()
            if args.browser:
                mcp.p.wait()
            else:
                end_processes(mcp.p)
        (work / "end").touch()
        end_processes(app)
        if api_reader:
            api_reader.join()
        if log_reader:
            log_reader.join()
        if app_fh:
            app_fh.close()
        for reader in browser_readers:
            reader.join()
        try:
            pids.update(pids_of(demo_ws / "mnist.py"))
        except Exception:
            pass
        if not args.browser:
            left = [pid for pid in pids if alive(pid)]
            end_processes(*left)
            if left and primary_exc is None:
                raise Fail(f"MNIST child process survived shutdown: {left}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("capture_dir", nargs="?", default=str(ROOT / "build" / "demo-run-again-captures"))
    ap.add_argument("--app", default=os.environ.get("CALIPER_APP"))
    ap.add_argument("--mcp", default=os.environ.get("CALIPER_MCP"))
    ap.add_argument("--python", default=sys.executable)
    ap.add_argument("--data-dir", default=str(DEFAULT_DATA_DIR))
    ap.add_argument("--work", default=str(ROOT / "build" / "demo-run-again-work"))
    ap.add_argument("--ctest", action="store_true")
    ap.add_argument("--browser", action="store_true")
    args = ap.parse_args()

    suite = "caliper_browser_run_again_acceptance" if args.browser else "caliper_demo_run_again_acceptance"
    t0 = time.monotonic()
    try:
        summary = drive(args)
        summary["elapsed_s"] = round(time.monotonic() - t0, 2)
    except NoGpu as exc:
        print(f"{suite} skipped: {exc}", flush=True)
        return 1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else (SKIP_CODE if args.ctest else 2)
    except Fail as exc:
        print(f"{suite} FAILED: {exc}", file=sys.stderr, flush=True)
        return 1

    print(json.dumps(summary, indent=2), flush=True)
    print(f"{suite} passed", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
