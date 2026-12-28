#!/usr/bin/env python3
"""The driver of the instrument acceptance test and the instrument check.

It starts sdk/python/caliper/examples/mnist.py in app mode, starts the hidden app on the script's control link and caliper-mcp
as a child over stdio, and sends tests/acceptance/instruments/transcript.jsonl through the MCP tools. It waits on the
script's output, on events and on published state, never for a fixed time. Without a window and
without the network. Exit code 77 means that Caliper Py found no supported GPU.

usage: driver.py --app <caliper> --mcp <caliper-mcp> --python <python> --work <dir>
                 [--capture-dir <dir>] [--transcript <file>]
"""
import argparse
import base64
import json
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
from approval import command_answer
from platforms.desktop import AppLog, MODEL_MODULES, NoGpu, ProcessLog, check_gpu

sys.path.append(str(ROOT / "tests" / "support"))
from api_start import api_args, give_link
from app_wait import AppWaits, event_position
from process_end import end_processes
SKIP = 77
META = {"io.modelcontextprotocol/protocolVersion": "2026-07-28",
        "io.modelcontextprotocol/clientCapabilities": {},
        "io.modelcontextprotocol/clientInfo": {"name": "instrument-check", "version": "1"}}
# The decisions the person gives at the cards, through the app's test seam.
APPROVALS = ["approve blueprint.new mcp", "approve panel.create mcp", "approve control.create mcp",
             "approve run.set_param mcp"]
# The scripted input of the hidden app (the steps of CALIPER_TEST_UI, read only with --hidden): it
# waits until the blueprint page shows the panel "world", then until a call of events.wait for picks is
# held, and only then clicks on the largest module box (fc1, index 4 of 6) in the upper center of the
# fitted stack. The pick thus answers a held call.
UI_SCRIPT = "panel world; held pick; pick_panel world 0.5 0.27"


class Fail(Exception):
    pass


class Mcp:
    def __init__(self, argv, env):
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, text=True, env=env)
        self.n = 0
        self.last_answer = None   # the newest tool and its answer

    def request(self, method, params):
        self.n += 1
        params = dict(params, _meta=META)
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n")
        self.p.stdin.flush()
        while True:
            line = self.p.stdout.readline()
            if not line:
                raise Fail("caliper-mcp closed its output")
            m = json.loads(line)
            if m.get("id") == self.n and "method" not in m:
                return m

    def call(self, tool, arguments):
        r = self.request("tools/call", {"name": tool, "arguments": arguments})
        if "result" not in r:
            raise Fail(f"{tool}: {r}")
        self.last_answer = tool, command_answer(self.request, r["result"], tool, arguments)
        return self.last_answer[1]


class Check(AppWaits):
    """The waits of the driver. The script runs outside the app, thus its process gives the state of the run."""

    failure = Fail

    def __init__(self, mcp, process, app_log, script, script_log):
        super().__init__(mcp, process, app_log)
        self.run = "script"
        self.script = script
        self.script_log = script_log

    def read(self, tool, args):
        r = self.mcp.call(tool, args)
        if r.get("isError"):
            raise Fail(f"{tool} answered an error: {json.dumps(r)[:600]}")
        return r.get("structuredContent", {})

    def runs(self):
        return {self.run: {"state": "running" if self.script.poll() is None else "exited"}}

    def printed(self, pattern):
        """The first line of the script that matches the regular expression."""
        seen = {}

        def found():
            lines = list(self.script_log.lines)
            seen["last lines of the script"] = lines[-5:]
            return next((m for line in lines if (m := re.search(pattern, line))), None)

        return self.until(f"a line of the script that matches {pattern!r}", found, seen=seen)


def control_link(data, pid):
    """The link with the right to control the script. The printed link only watches, and the stream file has this one."""
    for path in (data / "streams").glob("*.json"):
        record = json.loads(path.read_text())
        if record["pid"] == pid:
            return record["stream_url"]
    raise Fail(f"no stream file names the script {pid}")


def run(a):
    work = Path(a.work).resolve()
    if work.exists():
        subprocess.run(["rm", "-rf", str(work)], check=True)
    (work / "data").mkdir(parents=True)
    (work / "user").mkdir()
    mnist_data = Path(
        os.environ.get("CALIPER_MNIST_DATA_DIR", str(Path.home() / ".cache" / "caliper" / "mnist"))
    ).expanduser()
    env = {k: v for k, v in os.environ.items()
           if k not in ("CALIPER_API", "CALIPER_AUTOLAUNCH", "CALIPER_EXIT_AFTER", "CALIPER_INSTRUMENT_PATH")}
    env.update({"CALIPER_AGENT_OFFLINE": "1", "CALIPER_HIDDEN": "1", "CALIPER_DATA_DIR": str(work / "data"),
                "CALIPER_USER_INSTRUMENTS_DIR": str(work / "user"), "CALIPER_WINDOW_SIZE": "1280x800",
                "CALIPER_MNIST_DATA_DIR": str(mnist_data),
                "PYTHONPATH": str(ROOT / "sdk" / "python") + os.pathsep + env.get("PYTHONPATH", "")})
    for exe in (a.app, a.mcp):
        if not exe or not Path(exe).exists():
            raise Fail(f"{exe or 'a program'} is not built")
    check_gpu(a.python, env, Fail, MODEL_MODULES)

    decisions = work / "approvals.txt"
    decisions.write_text("\n".join(APPROVALS) + "\n")
    steps = [json.loads(l) for l in Path(a.transcript).read_text().splitlines() if l.strip()]
    procs = []
    result = {}
    log = None
    try:
        train_script = ROOT / "sdk" / "python" / "caliper" / "examples" / "mnist.py"
        script = subprocess.Popen(
            [a.python, "-u", str(train_script), "--mode", "app", "--print-lr",
             "--pace", "0.01", "--probe-every", "50", "--data-dir", str(mnist_data)],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )
        procs.append(script)
        script_log = ProcessLog(script, work / "script.log")
        # The script writes its stream file before it prints its link.
        script_log.wait_for("the link of the script", lambda: any(
            re.search(r"https?://\S+", line) for line in script_log.lines), Fail)

        app_env = dict(env, CALIPER_TEST_APPROVALS=str(decisions), CALIPER_TEST_UI=UI_SCRIPT)
        app = subprocess.Popen([a.app, "--hidden", "--url", "-", *api_args(work / "api-token")], env=app_env,
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        procs.append(app)
        give_link(app, control_link(work / "data", script.pid))
        log = AppLog(app, work)
        api_file = log.wait_for_api(Fail)
        mcp = Mcp([a.mcp, "--api-file", str(api_file)], env)
        procs.append(mcp.p)
        mcp.request("server/discover", {})
        check = Check(mcp, app, log, script, script_log)
        check.printed(r"^lr \S+ step \d+$")   # attached and the loop runs
        for s in steps:
            name = s["step"]
            if "capture" in s:
                r = mcp.call("capture_frame", {})
                if r.get("isError"):
                    raise Fail(f"{name}: capture_frame failed: {r}")
                img = next(c for c in r["content"] if c["type"] == "image")
                if a.capture_dir:
                    Path(a.capture_dir).mkdir(parents=True, exist_ok=True)
                    out = Path(a.capture_dir) / (s["capture"] + ".png")
                    out.write_bytes(base64.b64decode(img["data"]))
                    result["capture"] = str(out)
                continue
            if "script_prints" in s:
                want = s["script_prints"]["lr"]
                m = check.printed(rf"^lr {want:g} step (\d+)$")
                result["lr_at_next_step"] = want
                result["lr_step"] = int(m.group(1))
                continue
            args = dict(s.get("arguments", {}))
            if s["tool"] == "events_wait" and not s.get("from_start") and "cursor" not in args:
                args.update(event_position(check.cursor, check.event_session))
            if "approve" in s:
                pass   # the decision line is already in the decisions file, read when the card waits
            r = mcp.call(s["tool"], args)
            if r.get("isError"):
                raise Fail(f"{name}: {s['tool']} answered an error: {json.dumps(r)[:600]}")
            body = r.get("structuredContent", {})
            for k, v in s.get("expect", {}).items():
                if body.get(k) != v:
                    raise Fail(f"{name}: {k} is {body.get(k)!r}, expected {v!r}")
            result.setdefault("ok_steps", []).append(name)
            if s["tool"] == "events_wait":
                # The call of the transcript above is the one that the app holds. The wait reads the events again.
                result[name] = check.event(name, s["until"])
        if "pick" not in result:
            raise Fail("the transcript gave no pick event")
        for k in ("panel", "entity", "primitive", "index", "row_id", "position"):
            if k not in result["pick"]:
                raise Fail(f"the pick event lacks {k}: {result['pick']}")
        if not isinstance(result["pick"]["index"], int):
            raise Fail(f"the pick event has no item index: {result['pick']}")
        lines = log.path.read_text(errors="replace").splitlines()
        held = next((i for i, l in enumerate(lines) if "[ui] events.wait is held for pick" in l), None)
        picked = next((i for i, l in enumerate(lines) if "[ui] pick_panel world" in l), None)
        result["ui_log"] = [l for l in lines if l.startswith("[ui]")]
        if held is None or picked is None or picked < held:
            raise Fail(f"events.wait was not held before the pick: {result['ui_log']}")
        return result
    finally:
        children = [p for p in reversed(procs) if isinstance(p, subprocess.Popen)]
        for p in children:
            try:
                if p.stdin:
                    p.stdin.close()
            except OSError:
                pass
        try:
            end_processes(*children)
        finally:
            if log:
                log.reader.join()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--app")
    ap.add_argument("--mcp")
    ap.add_argument("--python", default=sys.executable)
    ap.add_argument("--work", required=True)
    ap.add_argument("--capture-dir")
    ap.add_argument("--transcript", default=str(HERE / "transcript.jsonl"))
    a = ap.parse_args()
    try:
        res = run(a)
    except NoGpu as e:
        print(f"caliper_instrument_acceptance skipped: {e}")
        return 1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else SKIP
    except Fail as e:
        print(f"caliper_instrument_acceptance FAILED: {e}")
        return 1
    print(json.dumps(res, indent=2))
    print("caliper_instrument_acceptance passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
