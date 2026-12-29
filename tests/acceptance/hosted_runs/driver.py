#!/usr/bin/env python3
"""The driver of the hosted runs acceptance test and its check script.

It starts the hidden app with no script and caliper-mcp as a child over stdio, copies sdk/python/caliper/examples/mnist.py
and tests/acceptance/hosted_runs/infer.py into a throwaway workspace, and sends tests/acceptance/hosted_runs/transcript.jsonl through the MCP
tools. The model runner of the app starts and stops the scripts, and the driver checks that run_fork refuses in the beta. The driver waits on events and on
published state, never for a fixed time. Without a window and without the network. Exit code 77 means that Caliper Py found no supported GPU.

usage: driver.py --app <caliper> --mcp <caliper-mcp> --python <python> --work <dir>
                 [--capture-dir <dir>] [--transcript <file>]
"""
import argparse
import base64
import json
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
from approval import command_answer
from platforms.desktop import AppLog, MODEL_MODULES, NoGpu, check_gpu

sys.path.append(str(ROOT / "tests" / "support"))
from api_start import api_args
from app_wait import AppWaits
from process_end import end_processes
SKIP = 77
META = {"io.modelcontextprotocol/protocolVersion": "2026-07-28",
        "io.modelcontextprotocol/clientCapabilities": {},
        "io.modelcontextprotocol/clientInfo": {"name": "hosted-runs-check", "version": "1"}}
# The decisions the person gives at the cards, through the app's test seam. Each line decides the oldest
# waiting card of its command: two starts and their stops, and the edits of the blueprint.
APPROVALS = (["approve blueprint.new mcp", "approve source.add mcp",
              "approve panel.create mcp"]
             + ["approve run.start mcp"] * 2 + ["approve run.stop mcp"] * 2)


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

    def body(self, tool, arguments):
        r = self.call(tool, arguments)
        if r.get("isError"):
            raise Fail(f"{tool} answered an error: {json.dumps(r)[:600]}")
        return r.get("structuredContent", {})


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    # A zombie has no code to run: it counts as ended.
    st = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    return bool(st) and not st.startswith("Z")


def pids_of(script_path):
    """The pids of the processes whose command line names the script file."""
    out = subprocess.run(["ps", "-axo", "pid=,command="], capture_output=True, text=True).stdout
    found = []
    for line in out.splitlines():
        pid, _, cmd = line.strip().partition(" ")
        if str(script_path) in cmd and int(pid) != os.getpid():
            found.append(int(pid))
    return found


class Check(AppWaits):
    """One run of the transcript: the connection, the event cursor and the pids seen."""

    failure = Fail
    pace_s = 1

    def __init__(self, mcp, ws, capture_dir, process, app_log):
        super().__init__(mcp, process, app_log)
        self.ws = ws
        self.capture_dir = capture_dir
        self.ctx = {}
        self.pids = set()
        self.result = {}

    def sub(self, v):
        if isinstance(v, str):
            for k, x in self.ctx.items():
                v = v.replace("{" + k + "}", x)
            return v
        if isinstance(v, list):
            return [self.sub(i) for i in v]
        if isinstance(v, dict):
            return {self.sub(k): self.sub(i) for k, i in v.items()}
        return v

    def read(self, tool, args):
        return self.mcp.body(tool, args)

    def steps_grow(self):
        steps = []

        def grown():
            step = self.mcp.body("run_state", {"run": self.run}).get("step")
            if step is not None:
                steps.append(step)
            return steps and steps[-1] > steps[0]

        self.until(f"the step of {self.run} grows", grown, trains=True)
        return {"first": steps[0], "later": steps[-1]}

    def panel_has_lines(self, panel, count):
        def drawn():
            r = self.mcp.call("panel_data", {"panel": panel})
            lines = ((r.get("structuredContent") or {}).get("data") or {}).get("lines") or []
            if len(lines) >= count and all((line.get("count") or 0) > 1 for line in lines):
                return [(line.get("binding"), line.get("count")) for line in lines]
            return None

        return self.until(f"panel {panel} has {count} lines with data", drawn, trains=True)

    def step(self, s):
        name = s["step"]
        if "wait_running" in s:
            self.run = s["wait_running"]
            self.result[name] = self.until(f"the run {self.run} is running", lambda: (
                lambda r: r if r and r["state"] == "running" else None)(self.runs().get(self.run)), trains=True)
            return
        if "wait_exited" in s:
            self.until_exited(s["wait_exited"])
            self.result[name] = self.runs()[s["wait_exited"]]
            return
        if "steps_grow" in s:
            self.result[name] = self.steps_grow()
            return
        if "record_pids" in s:
            found = pids_of(self.ws / s["record_pids"])
            if not found:
                raise Fail(f"{name}: no process runs {s['record_pids']}")
            self.pids.update(found)
            self.result[name] = sorted(self.pids)
            return
        if "panel_has_lines" in s:
            w = s["panel_has_lines"]
            self.result[name] = self.panel_has_lines(w["panel"], w["lines"])
            return
        if "no_children" in s:
            self.until("no child process is left", lambda: not [p for p in sorted(self.pids) if alive(p)])
            return
        if "capture" in s:
            r = self.mcp.call("capture_frame", {})
            if r.get("isError"):
                raise Fail(f"{name}: capture_frame failed: {r}")
            img = next(c for c in r["content"] if c["type"] == "image")
            if self.capture_dir:
                Path(self.capture_dir).mkdir(parents=True, exist_ok=True)
                out = Path(self.capture_dir) / (s["capture"] + ".png")
                out.write_bytes(base64.b64decode(img["data"]))
                self.result["capture"] = str(out)
            return
        args = self.sub(dict(s.get("arguments", {})))
        if "expect_error" in s:
            r = self.mcp.call(s["tool"], args)
            if not r.get("isError"):
                raise Fail(f"{name}: expected error from {s['tool']}, got {json.dumps(r)[:600]}")
            err = json.loads(r["content"][0]["text"]).get("error", {})
            for k, v in s["expect_error"].items():
                if err.get(k) != v:
                    raise Fail(f"{name}: error {k} is {err.get(k)!r}, expected {v!r}")
            self.result[name] = err
            return
        body = self.mcp.body(s["tool"], args)
        if "expect_run" in s:
            run = body.get("run", {})
            for k, v in s["expect_run"].items():
                if run.get(k) != v:
                    raise Fail(f"{name}: run {k} is {run.get(k)!r}, expected {v!r}")
        if "expect_runs" in s:
            runs = {r["id"]: r for r in body.get("runs", [])}
            if s.get("expect_exact_runs") and set(runs) != set(self.sub(s["expect_runs"])):
                raise Fail(f"{name}: run_list has {sorted(runs)}, expected {sorted(self.sub(s['expect_runs']))}")
            for rid, want in self.sub(s["expect_runs"]).items():
                got = runs.get(rid)
                if not got:
                    raise Fail(f"{name}: run_list lacks {rid}: {list(runs)}")
                for k, v in want.items():
                    if got.get(k) != v:
                        raise Fail(f"{name}: {rid} {k} is {got.get(k)!r}, expected {v!r}")
            self.result[name] = {i: r["state"] for i, r in runs.items()}
        if s.get("expect_lines"):
            if not body.get("lines"):
                raise Fail(f"{name}: run_logs returned no lines")
            self.result[name] = len(body["lines"])


def run(a):
    work = Path(a.work).resolve()
    if work.exists():
        subprocess.run(["rm", "-rf", str(work)], check=True)
    (work / "data").mkdir(parents=True)
    (work / "user").mkdir()
    ws = work / "workspace"
    ws.mkdir()
    (ws / "train.py").write_text((ROOT / "sdk" / "python" / "caliper" / "examples" / "mnist.py").read_text())
    (ws / "infer.py").write_text((HERE / "infer.py").read_text())
    mnist_data = Path(
        os.environ.get("CALIPER_MNIST_DATA_DIR", str(Path.home() / ".cache" / "caliper" / "mnist"))
    ).expanduser()
    env = {k: v for k, v in os.environ.items()
           if k not in ("CALIPER_API", "CALIPER_AUTOLAUNCH", "CALIPER_EXIT_AFTER", "CALIPER_INSTRUMENT_PATH")
           and not k.startswith("CALIPER_RUN_")}
    env.update({"CALIPER_AGENT_OFFLINE": "1", "CALIPER_HIDDEN": "1", "CALIPER_DATA_DIR": str(work / "data"),
                "CALIPER_USER_INSTRUMENTS_DIR": str(work / "user"), "CALIPER_WINDOW_SIZE": "1280x800",
                "CALIPER_WORKSPACE": str(ws), "CALIPER_RUN_PYTHON": a.python,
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
    check = None
    log = None
    try:
        app_env = dict(env, CALIPER_TEST_APPROVALS=str(decisions))
        app = subprocess.Popen([a.app, "--hidden", *api_args(work / "api-token")], env=app_env,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        procs.append(app)
        log = AppLog(app, work)
        api_file = log.wait_for_api(Fail)
        mcp = Mcp([a.mcp, "--api-file", str(api_file)], env)
        procs.append(mcp.p)
        mcp.request("server/discover", {})
        check = Check(mcp, ws, a.capture_dir, app, log)
        for s in steps:
            check.step(s)
        return check.result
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
            if check is not None:   # the app is gone: no child it started may remain
                left = [pid for pid in sorted(check.pids) if alive(pid)]
                for pid in left:
                    print(f"a child process is left after the app ended: {pid}", file=sys.stderr)
                end_processes(*left)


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
        print(f"caliper_hosted_runs_acceptance skipped: {e}")
        return 1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else SKIP
    except Fail as e:
        print(f"caliper_hosted_runs_acceptance FAILED: {e}")
        return 1
    print(json.dumps(res, indent=2))
    print("caliper_hosted_runs_acceptance passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
