#!/usr/bin/env python3
"""Measure hidden MNIST tab switches or the shared program training rate."""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import math
import os
import platform
import re
import select
import shutil
import subprocess
import sys
import time
import tomllib
from dataclasses import asdict, dataclass
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "tests" / "acceptance"))

from tools.registry import env_gen  # noqa: E402

from class_separation_instrument import (  # noqa: E402
    DEFAULT_DATA_DIR,
    EXAMPLE_DIR,
    AgentSession,
    Fail,
    McpClient,
    find_built,
)
from api_start import api_args  # noqa: E402
from process_end import end_processes  # noqa: E402

TABS = ("digit_occlusion", "stroke_evidence", "decision_boundary", "spatial_robustness", "class_separation")
# The first five live passes recorded publications up to 6.10 seconds after a
# switch. Use the same sample window for each state, up to the next whole
# second. An incomplete sample reports its state and does not fail the run.
OBSERVE_S = 7
# File markers and state_get have no notification. Sample once per live
# frame at the 60 Hz cadence of the app (src/app/main.cpp).
POLL_S = 1 / 60
# The bundled MNIST demo runs this many steps on a normal launch.
STEPS = 400
# The five-tab run in README.md finished 400 steps in 2.29 seconds.
# Estimate enough whole runs for one full observation per tab at that rate.
LIVE_STEPS = math.ceil(len(TABS) * OBSERVE_S / 2.29) * STEPS
REBUILD = ("instrument.open", "viewer.show", "viewer.draw")
VIEW = ("view.loading", "view.unavailable", "view.ready", "view.error", "view.empty")
STAGES = (
    "instrument.open", "instrument.read", "instrument.parse", "instrument.validate",
    "viewer.show", "viewer.draw", "viewer.rebuild", "luau.check", "luau.compile",
    "shader.create", "pipeline.create", "gpu.upload", "gpu.upload_wait", "source.transfer",
    "gate.decision", *VIEW, "first.frame", "run.install", "run.compile",
    "run.warmup", "run.first_publish", "run.inventory", "run.wait",
)


@dataclass(frozen=True)
class Event:
    stage: str
    item: str
    start_ns: int
    end_ns: int
    step: int
    pid: int
    thread: int

    @property
    def ns(self):
        return self.end_ns - self.start_ns


class Trace:
    def __init__(self, path):
        self.path = path
        self.offset = 0
        self.events = []

    def read(self):
        if self.path.exists():
            with self.path.open("rb") as stream:
                stream.seek(self.offset)
                for line in stream:
                    if not line.endswith(b"\n"):
                        break  # An append may still be in progress.
                    try:
                        name, item, *numbers = line.decode().rstrip("\n").split("\t")
                        event = Event(name, item, *map(int, numbers))
                        if event.start_ns <= 0 or event.ns < 0:
                            raise ValueError("invalid time span")
                    except (TypeError, ValueError) as exc:
                        raise Fail(f"Invalid load trace at byte {self.offset} in {self.path}") from exc
                    self.events.append(event)
                    self.offset += len(line)
        return self.events


def wait_for(app, description, condition):
    while True:
        if app.poll() is not None:
            raise Fail(f"Caliper exited with code {app.returncode} while waiting for {description}")
        result = condition()
        if result:
            return result
        time.sleep(POLL_S)


@contextlib.contextmanager
def hidden_session(args, work, ui):
    (work / "workspace").mkdir()
    (work / "data").mkdir()
    (work / "user").mkdir()
    approvals_path = work / "approvals.txt"
    approvals_path.touch()
    (work / "ui.txt").write_text(ui + "\n", encoding="utf-8")
    env = {
        key: value for key, value in os.environ.items()
        if not key.startswith(("CALIPER_RUN_", "CALIPER_TEST_"))
        and key not in (
            "CALIPER_API", env_gen.CALIPER_AUTOLAUNCH, env_gen.CALIPER_EXIT_AFTER,
            env_gen.CALIPER_INSTRUMENT_PATH, env_gen.CALIPER_WORKSPACE, env_gen.CALIPER_EMBED_INSTRUMENTS,
        )
    }
    env.update({
        env_gen.CALIPER_FRAME_LOG: str(work / "frames.tsv"),
        env_gen.CALIPER_RUN_PYTHON: str(args.python),
        env_gen.CALIPER_TEST_BLUEPRINT_UI: ui,
        # Use the smaller layout from UI Principles for the same draw area on each display.
        env_gen.CALIPER_WINDOW_SIZE: "1440x900",
        env_gen.CALIPER_WORKSPACE: str(work / "workspace"),
        env_gen.CALIPER_USER_INSTRUMENTS_DIR: str(work / "user"),
    })
    env.update(
        CALIPER_AGENT_OFFLINE="1",
        CALIPER_DATA_DIR=str(work / "data"),
        CALIPER_HIDDEN="1",
        CALIPER_LOAD_LOG=str(work / "load.tsv"),
        CALIPER_MNIST_DATA_DIR=str(args.data_dir),
        CALIPER_TEST_APPROVALS=str(approvals_path),
        CALIPER_TEST_NO_WINDOW="1",
        PYTHONDONTWRITEBYTECODE="1",
        PYTHONPATH=os.pathsep.join(filter(None, (str(ROOT / "sdk" / "python"), env.get("PYTHONPATH")))),
    )
    with (work / "app.log").open("w") as app_log, (work / "mcp.jsonl").open("w") as transcript:
        app = subprocess.Popen(
            [args.app, "--hidden", *api_args(work / "api-token")],
            cwd=work, env=env, stdout=app_log, stderr=subprocess.STDOUT,
        )
        mcp = None
        try:
            endpoint = work / "data" / "api.json"
            wait_for(app, "the local MCP endpoint", endpoint.is_file)
            mcp = McpClient([args.mcp, "--api-file", str(endpoint)], env)
            mcp.request("server/discover", {})
            yield app, AgentSession(mcp, approvals_path, transcript)
            (work / "done").touch()
            if app.wait() != 0:
                raise Fail(f"Caliper exited with code {app.returncode}")
        finally:
            if mcp:
                mcp.close()
            end_processes(mcp.p if mcp else None, app)


def inventory(events):
    latest = max((e for e in events if e.stage == "run.inventory"),
                 key=lambda e: e.end_ns, default=None)
    return sorted(filter(None, latest.item.split(","))) if latest else None


def publication_wait(before, window, programs, changed, state):
    """Find the last first publication of the programs this switch requires."""
    held = inventory(before)
    installs = {}
    published = {}
    for event in (*before, *window):
        if event.stage == "run.install":
            installs[event.item] = max(installs.get(event.item, 0), event.start_ns)
        elif event.stage == "run.first_publish":
            prior = published.get(event.item)
            if prior is None or prior.end_ns < event.end_ns:
                published[event.item] = event

    fresh = set()
    unknown = set()
    arrivals = {}
    new_installs = {event.item for event in window if event.stage == "run.install"}
    window_publications = {event for event in window if event.stage == "run.first_publish"}
    for item in programs:
        arrival = published.get(item)
        installed = installs.get(item, 0)
        in_window = arrival in window_publications
        if in_window and arrival.start_ns >= installed:
            arrivals[item] = arrival
        if (held is not None and item not in held) or item in changed or in_window or item in new_installs:
            fresh.add(item)
        elif held is None:
            unknown.add(item)
        elif arrival is None or arrival.start_ns < installed:
            fresh.add(item)

    pending = fresh - arrivals.keys()
    if state == "ended":
        status = "no_producer"
    elif pending:
        status = "awaiting_publication"
    elif unknown:
        status = "inventory_unknown"
    elif fresh:
        status = "observed"
    else:
        status = "no_new_publications"
    return status, sorted(fresh), sorted(pending), sorted(unknown), arrivals


def observe(app, trace, tab, state, start, programs, changed):
    # The Mac benchmark reads an append-only trace. Register before the
    # first read so an append between the read and the wait wakes the reader.
    with trace.path.open("ab") as log, contextlib.closing(select.kqueue()) as queue:
        queue.control([
            select.kevent(log, filter=select.KQ_FILTER_VNODE, flags=select.KQ_EV_ADD | select.KQ_EV_CLEAR,
                          fflags=select.KQ_NOTE_WRITE),
            select.kevent(app.pid, filter=select.KQ_FILTER_PROC, flags=select.KQ_EV_ADD,
                          fflags=select.KQ_NOTE_EXIT),
        ], 0)
        return observe_trace(queue, app, trace, tab, state, start, programs, changed)


def observe_trace(queue, app, trace, tab, state, start, programs, changed):
    deadline = time.monotonic_ns() + OBSERVE_S * 10**9
    while True:
        now = time.monotonic_ns()
        events = trace.read()
        before = [e for e in events if e.end_ns < start]
        window = sorted((e for e in events if start <= e.end_ns <= now),
                        key=lambda e: e.end_ns)
        decisions = [e for e in window if e.stage in VIEW and e.item == tab]
        first = next((e for e in window if e.stage == "first.frame" and e.item == tab
                      and e.start_ns >= start), None)
        gate = decisions[-1] if decisions else None
        publication = publication_wait(before, window, programs, changed, state)
        if gate and publication[0] != "awaiting_publication":
            if gate.stage == "view.unavailable":
                return "unavailable", now, before, window, publication
            if gate.stage == "view.ready" and first and publication[0] != "inventory_unknown":
                return "host_frame", now, before, window, publication
        if now >= deadline:
            status = {
                "view.error": "error_card",
                "view.empty": "empty_view",
                "view.loading": "bounded_loading",
                "view.unavailable": "unavailable",
                "view.ready": "host_frame" if first else "ready_without_frame",
            }.get(gate.stage if gate else None, "missing_gate")
            return status, now, before, window, publication
        if app.poll() is not None:
            raise Fail(f"Caliper exited during observation of {tab}")
        # The end of the sample also wakes the reader for an incomplete view.
        queue.control(None, 1, max(0, deadline - time.monotonic_ns()) / 10**9)


def union_ns(events):
    total = end = 0
    for event in sorted(events, key=lambda e: e.start_ns):
        total += max(0, event.end_ns - max(end, event.start_ns))
        end = max(end, event.end_ns)
    return total


def describe(sample, before, window, publication, blueprint):
    tab, start = sample["tab"], sample["start_ns"]
    by_stage = {stage: [] for stage in STAGES}
    for event in window:
        if event.stage not in by_stage or (not event.stage.startswith("run.") and event.pid != sample["viewer_pid"]):
            continue
        if event.stage in (*REBUILD, *VIEW, "first.frame") and event.item != tab:
            continue
        by_stage[event.stage].append(event)
    # The first frame and rebuild spans must originate in this switch.
    for stage in (*REBUILD, "first.frame"):
        by_stage[stage] = [e for e in by_stage[stage] if e.start_ns >= start][:1]
    opened = by_stage["instrument.open"]
    origin = opened[0].start_ns if opened else start
    if opened:
        for stage in ("instrument.read", "instrument.parse", "instrument.validate"):
            by_stage[stage] = [e for e in by_stage[stage] if e.thread == opened[0].thread
                               and origin <= e.start_ns and e.end_ns <= opened[0].end_ns]
    first_frame = by_stage["first.frame"]
    draw_end = first_frame[0].end_ns if first_frame else sample["end_ns"]
    for stage in ("luau.check", "luau.compile", "shader.create", "pipeline.create", "gpu.upload",
                  "gpu.upload_wait", "gate.decision", "source.transfer"):
        by_stage[stage] = [e for e in by_stage[stage] if origin <= e.end_ns <= draw_end]
    required_sources = {source.get("catalog", "").removeprefix("live:") for source in blueprint.get("source", ())}
    by_stage["source.transfer"] = [e for e in by_stage["source.transfer"] if e.item in required_sources]
    program_ids = {p["id"] for p in blueprint.get("program", ())}
    for stage in ("run.install", "run.compile", "run.warmup", "run.first_publish"):
        by_stage[stage] = [e for e in by_stage[stage] if e.item in program_ids]
    status, fresh, pending, unknown, arrivals = publication
    after = inventory((*before, *window))
    sample.update(
        inventory_before=inventory(before), inventory_last_reported=after,
        producer_inventory=[] if sample["state"] == "ended" else after,
        fresh_programs=fresh, pending_programs=pending, unconfirmed_programs=unknown,
        first_publications={key: asdict(event) for key, event in arrivals.items()},
    )
    for stage, events in by_stage.items():
        duration = sum(e.ns for e in events) if events else None
        reason = "observed" if events else "no_event"
        detail = ""
        if stage in (*VIEW, "first.frame") and events:
            duration = events[0].end_ns - origin
        elif stage == "viewer.rebuild":
            missing = [part for part in REBUILD if not by_stage[part]]
            reason = "incomplete" if missing else "observed"
            detail = ", ".join(missing)
            if not missing:
                duration = union_ns([by_stage[part][0] for part in REBUILD])
        elif stage == "run.inventory":
            duration = None
            detail = f"{sample['inventory_before']} → {after}"
            if sample["state"] == "ended":
                reason = "no_producer"
            elif after is None:
                reason = "inventory_unknown"
            elif not events:
                reason = "last_reported"
        elif stage == "run.wait":
            reason = status
            detail = ", ".join(pending or unknown or fresh)
            if status == "observed":
                duration = max(arrivals[key].end_ns for key in fresh) - origin
            elif status == "no_new_publications":
                duration = 0
        yield {
            **sample, "stage": stage, "ns": duration, "status": reason, "detail": detail,
            "count": len(events), "items": sorted({event.item for event in events}),
            "records": [asdict(event) for event in events] if stage in (*VIEW, "run.inventory", "first.frame") else [],
        }


def run_status(session, run):
    entry = session.runs().get(run, {})
    return {key: entry[key] for key in ("state", "step", "attached", "exit_code", "error") if key in entry}


def check_state(state, entry, paused_step):
    if state == "ended":
        return entry.get("state") == "exited" and entry.get("exit_code") == 0
    return entry.get("state") == ("paused" if state == "paused" else "running") and bool(
        entry.get("attached") and (entry.get("step") == paused_step if state == "paused" else entry.get("step"))
    )


def finish_run(app, session, work, run, expected_steps=STEPS, *, log_name="run-tail.log"):
    terminal = ("exited", "stopped", "failed")
    states = (*terminal, "finished")
    exit_entry = wait_for(
        app, "MNIST to finish",
        lambda: (entry if (entry := run_status(session, run)).get("state") in states else None),
    )
    if exit_entry["state"] == "finished":
        if exit_entry.get("step") != expected_steps:
            raise Fail(f"MNIST finished at step {exit_entry.get('step')}, expected {expected_steps}")
        session.call("run_stop", {"run": run})
        exit_entry = wait_for(
            app, "MNIST to exit after its final step",
            lambda: (entry if (entry := run_status(session, run)).get("state") in terminal else None),
        )
    logs = session.call("run_logs", {"run": run, "lines": 200})["lines"]
    log_path = work / log_name
    log_path.write_text("\n".join(logs) + "\n", encoding="utf-8")
    summary = next((m for line in reversed(logs) if (m := re.fullmatch(
        r"done\s+steps=(\d+)\s+elapsed=([\d.]+)s\s+rate=([\d.]+) steps/s\s+.*", line.strip()
    ))), None)
    if not check_state("ended", exit_entry, None) or not summary or int(summary[1]) != expected_steps:
        raise Fail(f"MNIST did not finish {expected_steps} steps. See {log_path}")
    if not any(line.startswith("device mps,") for line in logs):
        raise Fail("The MNIST run did not report Metal training")
    return exit_entry, {"steps": int(summary[1]), "elapsed_s": float(summary[2]),
                        "loop_steps_per_s": float(summary[3])}


def demo_id(session):
    runs = [entry["id"] for entry in session.runs().values()
            if entry.get("managed") and Path(entry["script"]).name == "mnist.py"]
    if len(runs) > 1:
        raise Fail("The landing launch started more than one MNIST run")
    return runs[0] if runs else None


def scan_progress(session, tab, state, start_ns):
    # The MNIST probe piece scans a 23-by-23 cover or nine shifts of 512 digits.
    total = {"digit_occlusion": 23 * 23, "spatial_robustness": 512 * 9}.get(tab)
    if total is None or state == "ended":
        return {}
    # A paused scan can finish. A live scan can restart at the next step.
    deadline = time.monotonic() + OBSERVE_S
    while True:
        ids = (["sr_scan_digits", "sr_scan_total", "sr_scan_step_lo", "sr_scan_step_hi"]
               if tab == "spatial_robustness" else ["completed", "scan_step"])
        values = {v["id"]: v["value"] for v in session.call("state_get", {"ids": ids})["states"]}
        now = time.monotonic_ns()
        complete = (values["sr_scan_digits"] == values["sr_scan_total"] == 512
                    if tab == "spatial_robustness" else values["completed"] == total)
        if complete or state != "paused" or time.monotonic() >= deadline:
            return {"scan": {**values, "total": 512 if tab == "spatial_robustness" else total,
                             "observed_ns": now - start_ns}}
        time.sleep(POLL_S)


def switch_pass(args, work, state, repeat, programs, rows):
    ui = "; ".join([
        "setup dismiss", "page landing",
        "press section:demos", "press demo:mnist", "touch launch.ready", "wait-file launch.go",
        "press demo-launch:mnist", "page blueprint", "tab class_separation", "press page:run", "cards 0", "touch launch.selected",
        *[action for tab in TABS for action in (
            f"wait-file {tab}.go", f"press tab:{tab}", f"tab {tab}", f"touch {tab}.selected",
        )],
        "wait-file done", "quit",
    ])
    trace = Trace(work / "load.tsv")
    load_start = os.getloadavg()[0]
    with hidden_session(args, work, ui) as (app, session):
        wait_for(app, "the MNIST landing selection", (work / "launch.ready").is_file)
        launch_start = time.monotonic_ns()
        (work / "launch.go").touch()
        wait_for(app, "the default tab without an approval card", (work / "launch.selected").is_file)
        runs_dir = work / "data" / "demos" / "mnist" / "workspace" / "runs"
        wait_for(app, "the stock run's folder", lambda: runs_dir.is_dir() and any(runs_dir.iterdir()))
        run = wait_for(app, "the managed MNIST run", lambda: demo_id(session))
        paused_step = None
        if state == "paused":
            wait_for(app, "a running MNIST checkpoint", lambda: check_state("live", run_status(session, run), None))
            session.call("run_pause", {"run": run, "op": "pause"})
            paused = wait_for(
                app, "a paused MNIST checkpoint",
                lambda: (entry if (entry := run_status(session, run)).get("state") == "paused"
                         and entry.get("attached") and entry.get("step") else None),
            )
            paused_step = paused["step"]
        launch = observe(app, trace, "class_separation", "launch", launch_start, programs["class_separation"], ())
        first_entry = run_status(session, run)
        outcome, end, before, window, publication = launch
        if not any(e.stage in REBUILD for e in window):
            raise Fail(f"No viewer load records for the landing launch in {work.name}")
        rows.extend(describe({
            "state": "launch", "pass_state": state, "pass": repeat, "from": "landing", "tab": "class_separation",
            "start_ns": launch_start, "end_ns": end, "view": outcome, "valid_state": True,
            "viewer_pid": app.pid, "run_id": run, "run_after": first_entry, "work": work.name,
            "load_1m": [load_start, os.getloadavg()[0]],
        }, before, window, publication, args.blueprints["class_separation"]))

        if state == "ended":
            finish_run(app, session, work, run)
        elif state == "live":
            # Record the stock launch first, then use the long run for the tab switches.
            finish_run(app, session, work, run, log_name="stock-run-tail.log")
            config = tomllib.loads((EXAMPLE_DIR / "demo.toml").read_text(encoding="utf-8"))["run"]
            run_args = list(config["args"])
            run_args[run_args.index("--steps") + 1] = str(LIVE_STEPS)
            live_start = time.monotonic_ns()
            run = session.call("run_start", {"script": config["script"], "args": run_args})["run"]["id"]
            wait_for(app, "a running MNIST checkpoint", lambda: check_state("live", run_status(session, run), None))
            trace.events = [event for event in trace.read() if event.start_ns >= live_start]

        previous = "class_separation"
        for tab in TABS:
            prior = run_status(session, run)
            if not check_state(state, prior, paused_step):
                raise Fail(f"{state} pass {repeat} lost its run state before {tab}")
            changed = {item for item in programs[tab].keys() & programs[previous].keys()
                       if programs[tab][item] != programs[previous][item]}
            start = time.monotonic_ns()
            (work / f"{tab}.go").touch()
            wait_for(app, f"selected project tab {tab}", (work / f"{tab}.selected").is_file)
            outcome, end, before, window, publication = observe(app, trace, tab, state, start, programs[tab], changed)
            scan = scan_progress(session, tab, state, start)
            after = run_status(session, run)
            valid = check_state(state, after, paused_step)
            rows.extend(describe({
                "state": state, "pass_state": state, "pass": repeat, "from": previous, "tab": tab,
                "start_ns": start, "end_ns": end, "view": outcome, "valid_state": valid,
                "viewer_pid": app.pid, "run_id": run, "run_before": prior, "run_after": after, "work": work.name, **scan,
                "load_1m": [load_start, os.getloadavg()[0]],
            }, before, window, publication, args.blueprints[tab]))
            if not valid:
                raise Fail(f"{state} pass {repeat} lost its run state during {tab}")
            previous = tab

        if state != "ended":
            if state == "paused":
                session.call("run_pause", {"run": run, "op": "resume"})
            finish_run(app, session, work, run, LIVE_STEPS if state == "live" else STEPS)


def blueprint_path(tab):
    return EXAMPLE_DIR / "instruments" / tab / f"{tab}.blueprint.toml"


def rate_pass(args, work, repeat, rows):
    from bench_load_rate import aggregate_programs, rate_interval

    text, programs, origins = aggregate_programs({tab: blueprint_path(tab) for tab in TABS})
    trace = Trace(work / "load.tsv")
    load_start = os.getloadavg()[0]
    with hidden_session(args, work, "setup dismiss; wait-file done; quit") as (
        app, session,
    ):
        ws = work / "workspace"
        shutil.copy2(EXAMPLE_DIR / "mnist.py", ws / "mnist.py")
        blueprint = ws / "all-programs.blueprint.toml"
        blueprint.write_text(text, encoding="utf-8")
        session.call("blueprint_open", {"path": blueprint.name})
        opened = session.call("blueprint_get")
        if not opened.get("open"):
            raise Fail("Caliper did not open the aggregate blueprint")
        run = session.call("run_start", {
            "script": "mnist.py",
            "args": ["--mode", "app", "--device", "mps", "--lr", "0.1", "--probe-every", "2",
                     "--seed", "1", "--steps", str(STEPS)],
        })["run"]["id"]
        _, summary = finish_run(app, session, work, run)
        interval = rate_interval(trace.read(), programs)
        rows.append({
            "pass": repeat, "run_id": run, **interval, **summary, "programs": origins,
            "blueprint_sha256": sha256(blueprint), "work": work.name,
            "load_1m": [load_start, os.getloadavg()[0]],
        })


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def provenance(args):
    def git(*argv):
        return subprocess.check_output(["git", "-C", str(ROOT), *argv])

    return {
        "date": datetime.now().astimezone().isoformat(timespec="seconds"),
        "machine": platform.machine(), "os": platform.mac_ver()[0],
        "git_head": git("rev-parse", "HEAD").decode().strip(),
        "tracked_diff_sha256": hashlib.sha256(git("diff", "--binary", "HEAD")).hexdigest(),
        "executables": {key: sha256(Path(getattr(args, key))) for key in ("app", "mcp", "python")},
        "benchmark_sha256": sha256(Path(__file__)),
        **({"rate_helper_sha256": sha256(Path(__file__).with_name("bench_load_rate.py"))}
           if args.mode == "rate" else {}),
        "passes_requested": args.passes, "states": args.states, "mode": args.mode,
        "steps": STEPS, "live_steps": LIVE_STEPS, "observation_s": OBSERVE_S,
    }


def report(stream, mode, metadata, rows):
    print(f"# MNIST {'Tab Switches' if mode == 'switch' else 'Shared Program Training Rate'}", file=stream)
    if mode == "switch":
        print("\nThe app opens the MNIST demo from the landing page. Paused and ended runs use the default 400 steps. "
              f"Live passes use the same training arguments with {LIVE_STEPS} steps. The return to Class Separation follows its use at launch. "
              "A host frame records renderer submission after the gate clears. "
              "An unresolved state records only the bounded observation.", file=stream)
        print("\nView times and run wait start at instrument.open when the command has a trace. "
              "Other times sum the logged spans. Viewer rebuild counts each interval once and excludes nested stages. "
              "Dashes mark missing or inapplicable times. "
              "Transfer spans cover declared sources through the first complete frame or the end of observation.", file=stream)
        print("\n| State | Pass | From | Tab | View | Stage | ms | Records | Status | Detail |", file=stream)
        print("|---|---|---|---|---|---|---:|---:|---|---|", file=stream)
        for row in rows:
            ms = "-" if row["ns"] is None else f"{row['ns'] / 1e6:.3f}"
            label = row["state"] if row["state"] != "launch" else f"launch ({row['pass_state']})"
            status = row["status"] if row["valid_state"] else "invalid_state"
            print(f"| {label} | {row['pass']} | {row['from']} | {row['tab']} | {row['view']} | "
                  f"{row['stage']} | {ms} | {row['count']} | {status} | {row['detail']} |", file=stream)
    else:
        print("\nThe shared blueprint runs all distinct script programs. "
              "The interval uses producer checkpoints after all programs run. "
              "The synchronized MNIST loop rate includes initial program warm-up.", file=stream)
        print("\n| Pass | Start Step | End Step | Interval s | Interval steps/s | MNIST Loop steps/s |", file=stream)
        print("|---|---:|---:|---:|---:|---:|", file=stream)
        for row in rows:
            print(f"| {row['pass']} | {row['first']['step']} | {row['last']['step']} | "
                  f"{row['interval_s']:.3f} | {row['steps_per_s']:.2f} | {row['loop_steps_per_s']:.1f} |",
                  file=stream)
    print("\n# Build and Source (JSON)", file=stream)
    print(json.dumps(metadata, sort_keys=True), file=stream)
    print("\n# Raw Rows (JSON)", file=stream)
    for row in rows:
        if mode == "switch" and row["stage"] != "run.inventory":
            row = {key: row[key] for key in (
                "pass_state", "state", "pass", "tab", "stage", "ns", "status", "count", "items")}
        print(json.dumps(row, separators=(",", ":"), sort_keys=True), file=stream)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", default=find_built("caliper"))
    parser.add_argument("--mcp", default=find_built("caliper-mcp"))
    parser.add_argument("--python", default=sys.executable)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    # One complete sample covers all selected states. Repeat only on request.
    parser.add_argument("--passes", type=int, default=1)
    parser.add_argument("--states", nargs="+", choices=("live", "paused", "ended"),
                        default=["live", "paused", "ended"])
    parser.add_argument("--mode", choices=("switch", "rate"), default="switch")
    parser.add_argument("--data-dir", type=Path, default=DEFAULT_DATA_DIR)
    args = parser.parse_args()
    if args.passes < 1 or len(args.states) != len(set(args.states)):
        parser.error("Passes must be positive and each state can appear once")
    for key in ("app", "mcp", "python"):
        path = getattr(args, key)
        executable = shutil.which(path) if path else None
        if not executable or not Path(executable).is_file():
            parser.error(f"No executable for --{key}")
        # Keep a virtual environment's Python symlink so Python finds pyvenv.cfg.
        setattr(args, key, str(Path(executable).absolute()))
    args.data_dir = args.data_dir.expanduser().resolve()
    raw = args.data_dir / "MNIST" / "raw"
    for name in ("train-images-idx3-ubyte", "train-labels-idx1-ubyte",
                 "t10k-images-idx3-ubyte", "t10k-labels-idx1-ubyte"):
        if not (raw / name).is_file():
            parser.error(f"The local MNIST dataset must contain {name}")
    args.work = args.work.expanduser().resolve()
    args.out = args.out.expanduser()
    args.work.mkdir(parents=True, exist_ok=True)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.blueprints = {tab: tomllib.loads(blueprint_path(tab).read_text(encoding="utf-8")) for tab in TABS}
    programs = {tab: {p["id"]: p for p in bp["program"] if "wgsl" in p} for tab, bp in args.blueprints.items()}
    metadata = provenance(args)
    rows = []
    with args.out.open("x", encoding="utf-8") as stream:
        try:
            for repeat in range(1, args.passes + 1):
                for state in args.states if args.mode == "switch" else ["rate"]:
                    work = args.work / f"{state}-{repeat:02d}"
                    work.mkdir()
                    print(f"{state} pass {repeat}/{args.passes}", flush=True)
                    if state == "rate":
                        rate_pass(args, work, repeat, rows)
                    else:
                        switch_pass(args, work, state, repeat, programs, rows)
        except (Fail, OSError, subprocess.SubprocessError) as exc:
            metadata["result"] = "partial"
            print(f"{exc}. Raw files are under {args.work}", file=sys.stderr)
            return 1
        else:
            metadata["result"] = "complete"
            return 0
        finally:
            report(stream, args.mode, metadata, rows)


if __name__ == "__main__":
    raise SystemExit(main())
