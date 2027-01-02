"""A managed run without the app: each test starts a script as the model runner of the Caliper app
does (the CALIPER_RUN_* variables, output into output.log) and acts as the runner over the stream
link that the script writes into its link file. The link file is written and the output of the run
holds no link, the parameter values apply, the action caliper.checkpoint writes a loadable file, a fork resumes from it at the
checkpoint's step with a changed parameter and its first loss continues the parent's,
caliper.stop ends the process with exit code 0, a checkpoint and a stop at once send both final
replies before BYE also when the server's thread hands them over late, watch(model) alone serves
an inference loop, and a run ends when the process that started it ends without ending it, also
when the app ended before the script imported the managed-run code, and the run's files are
written through new temporary files that never follow a link.

The scripts pace their loops with a short sleep; the tests wait only on files and messages."""
from __future__ import annotations

import json
import math
import os
import pathlib
import stat
import subprocess
import sys
import types
import urllib.parse

import pytest
from _platform import permissions
import torch

import caliper
from caliper import _controls as C
from caliper import _managed as M
from caliper import _wire as w

pytest.importorskip("websockets")
from websockets.exceptions import ConnectionClosedOK  # noqa: E402
from net_helpers import views_entry  # noqa: E402
from process_end import end_processes  # noqa: E402
from test_net_controls import CAPS, MODES, Viewer, run  # noqa: E402

PYTHONPATH = str(pathlib.Path(caliper.__file__).parent.parent)

TRAIN_SETUP = """
import json, sys
events, sys.stdout = sys.stdout, sys.stderr
import torch
import caliper

torch.manual_seed(0)
torch.set_num_threads(1)
model = torch.nn.Sequential(torch.nn.Linear(8, 16), torch.nn.Tanh(), torch.nn.Linear(16, 1))
opt = torch.optim.SGD(model.parameters(), lr=0.05, momentum=0.9)
x = torch.randn(64, 8)
y = x.sum(1, keepdim=True).sin()
noise = caliper.param("noise", 0.0, min=0.0, max=1.0)    # before watch()
caliper.watch(model, opt)
depth = caliper.param("depth", 1, min=1, max=8)          # after watch()
print("ready", file=events, flush=True)
"""

STEP = TRAIN_SETUP + """
out = open(sys.argv[1], "a", buffering=1)
def train_step():
    loss = (model(x) - y).square().mean()
    opt.zero_grad()
    loss.backward()
    step = caliper._CTL.n                                    # the step of this loss
    opt.step()
    out.write(json.dumps({"step": step, "loss": loss.item(),
                          "lr": opt.param_groups[0]["lr"], "noise": noise.value,
                          "depth": depth.value}) + "\\n")
    print("step", file=events, flush=True)
"""

TRAIN = STEP + """
while True:
    # The fork compares the update at the checkpoint and the one after it.
    train_step()
    train_step()
    with caliper._CTL.cond:
        caliper._CTL.cond.wait_for(lambda: caliper._CTL.queue)
"""

INFER = """
import sys
events, sys.stdout = sys.stdout, sys.stderr
import torch
import caliper

torch.manual_seed(0)
model = torch.nn.Sequential(torch.nn.Linear(8, 4), torch.nn.ReLU())
caliper.watch(model)
x = torch.randn(16, 8)
with torch.no_grad():
    model(x)
    print("ready", file=events, flush=True)
    while True:
        with caliper._CTL.cond:
            caliper._CTL.cond.wait_for(lambda: caliper._CTL.queue)
        model(x)
"""


# Queue both actions at one checkpoint. Keep their replies on the pump until close starts.
LATE = TRAIN_SETUP + """
import threading
from caliper import _managed as M

server = caliper.serve()
closing = threading.Event()
close = server.close
flush = server.producer.controls.flush

def begin_close():
    closing.set()
    close()

def late_flush(*args, **kwargs):
    closing.wait()
    flush(*args, **kwargs)

opt.step()
caliper.series(1.0, "sample")
with caliper._CTL.cond:
    caliper._CTL.cond.wait_for(lambda: caliper._CTL.actions[M.STOP].queued)
server.close = begin_close
server.producer.controls.flush = late_flush
caliper.series(torch.tensor(0.5), "sample")
opt.step()
"""


class Run:
    """A script started as a managed run, ended by its pid at the end of the test."""

    def __init__(self, tmp, script, run_id, mode, params=None, resume=None, parent=None):
        self.dir = tmp / "runs" / run_id
        self.dir.mkdir(parents=True)
        self.link_file = self.dir / "link"
        self.steps = self.dir / "steps.jsonl"
        src = tmp / "script.py"
        if not src.exists():
            src.write_text(script)
        env = dict(os.environ, PYTHONPATH=PYTHONPATH, CALIPER_SESSION="0",
                   CALIPER_NETIO="1" if mode == "native" else "0",
                   CALIPER_RUN_ID=run_id, CALIPER_RUN_DIR=str(self.dir),
                   CALIPER_RUN_LINK_FILE=str(self.link_file))
        for k in ("CALIPER_RUN_PARAMS", "CALIPER_RUN_RESUME", "CALIPER_RUN_PARENT"):
            env.pop(k, None)
        if params is not None:
            env["CALIPER_RUN_PARAMS"] = json.dumps(params)
        if resume is not None:
            env["CALIPER_RUN_RESUME"] = str(resume)
        if parent is not None:
            env["CALIPER_RUN_PARENT"] = parent
        self.log = open(self.dir / "output.log", "wb")
        self.proc = subprocess.Popen([sys.executable, str(src), str(self.steps)], env=env,
                                     stdout=subprocess.PIPE, stderr=self.log)

    def output(self) -> str:
        return (self.dir / "output.log").read_text(errors="replace")

    def wait_for(self, fn, what):
        while True:
            got = fn()
            if got:
                return got
            assert self.proc.stdout.readline(), f"the script ended before {what}:\n{self.output()}"

    def link(self) -> str:
        return self.wait_for(lambda: self.link_file.exists() and self.link_file.read_text(),
                             "link file")

    def lines(self) -> list:
        if not self.steps.exists():
            return []
        return [json.loads(s) for s in self.steps.read_text().splitlines() if s.endswith("}")]

    def line_at(self, step: int) -> dict:
        return self.wait_for(lambda: next((ln for ln in self.lines() if ln["step"] == step),
                                          None), f"step {step}")

    def close(self) -> None:
        try:
            end_processes(self.proc)
        finally:
            self.proc.stdout.close()
            self.log.close()


@pytest.fixture
def runs():
    made = []
    yield made
    for r in made:
        r.close()


def _token(link: str) -> str:
    return urllib.parse.parse_qs(urllib.parse.urlsplit(link).query)[w.TOKEN_PARAM][0]


def _stream(link: str) -> types.SimpleNamespace:
    u = urllib.parse.urlsplit(link)
    return types.SimpleNamespace(
        _control_stream_url=f"ws://{u.netloc}{w.PATH}?{w.TOKEN_PARAM}={_token(link)}")


async def _close(v):
    bye = await v.expect(w.Bye)
    # No more data or replies can follow BYE on this connection.
    with pytest.raises(ConnectionClosedOK):
        await v.ws.recv()
    return v.ws.close_code, bye.reason


def _act(link: str, name: str, run_state="running", *, end=None):
    """Run the action ``name`` as the runner does; returns (CONTROLS before it, its last reply).

    The final reply is part of the protocol (a ``run`` answered ``queued`` is answered again when
    the action returned), also for ``caliper.stop``: the script closes its server after the reply
    went out and before it exits."""
    async def go():
        async with Viewer(_stream(link), CAPS + [w.CAP_FINISHED_RUNS]) as v:
            state = await v.state(lambda m: m.run["state"] == run_state and {
                a["name"] for a in m.actions} >= {M.CHECKPOINT, M.STOP})
            r = await v.control("run", name=name)
            assert r.status == "queued", r
            done = await v.expect(w.ControlReply, lambda m: m.request_id == r.request_id)
            if end is not None:
                assert await _close(v) == end
            elif name == M.STOP:
                assert await _close(v) == (w.CLOSE_GOING_AWAY, w.BYE_CANCELLED)
            return state, done
    return run(go())


@pytest.mark.parametrize("mode", MODES)
def test_fork_resumes_with_a_changed_parameter(tmp_path, runs, mode):
    parent = Run(tmp_path, TRAIN, "parent", mode, params={"lr": 0.02, "noise": 0.5, "depth": 3})
    runs.append(parent)
    link = parent.link()
    assert link.startswith("http://127.0.0.1:") and "token=" in link and "\n" not in link
    assert stat.S_IMODE(parent.link_file.stat().st_mode) == 0o600
    assert _token(link) not in parent.output()                # the link file alone holds the link

    first = parent.line_at(0)
    assert first["lr"] == 0.02 and first["noise"] == 0.5 and first["depth"] == 3

    parent.line_at(1)
    state, done = _act(link, M.CHECKPOINT)
    params = {p["name"]: p["value"] for p in state.params}
    assert params == {"noise": 0.5, "lr": 0.02, "depth": 3}   # before, inside and after watch()
    assert done.status == "ok", done
    path = pathlib.Path(done.message)
    assert path.parent == parent.dir and path.name.startswith("checkpoint-")

    ckpt = torch.load(path, weights_only=True)                # a loadable torch file
    step = ckpt["step"]
    assert path.name == f"checkpoint-{step}.pt" and step >= 1
    assert ckpt["format"] == M.FORMAT and ckpt["run"] == "parent" and ckpt["parent"] is None
    assert ckpt["params"] == {"noise": 0.5, "lr": 0.02, "depth": 3}
    assert ckpt["optimizer"]["state"]                         # the momentum buffers
    torch.manual_seed(0)
    torch.nn.Sequential(torch.nn.Linear(8, 16), torch.nn.Tanh(),
                        torch.nn.Linear(16, 1)).load_state_dict(ckpt["model"])
    at = parent.line_at(step)
    nxt = parent.line_at(step + 1)

    child = Run(tmp_path, TRAIN, "child", mode, params={"lr": 0.01}, resume=path,
                parent="parent")
    runs.append(child)
    c0 = child.wait_for(lambda: child.lines()[:2] if len(child.lines()) >= 2 else None,
                        "two steps of the fork")
    assert c0[0]["step"] == step and c0[1]["step"] == step + 1
    assert c0[0]["loss"] == at["loss"]
    assert c0[0]["lr"] == 0.01 and c0[0]["noise"] == 0.5 and c0[0]["depth"] == 3
    assert c0[1]["loss"] != nxt["loss"]                       # the new rate changed the weights
    assert f"resumes from {path} at step {step}" in child.output()

    for r in (parent, child):
        _, done = _act(r.link(), M.STOP)
        assert done.status == "ok" and done.message.startswith("stopping at step"), done
        assert r.proc.wait() == 0, r.output()
        assert "stops at step" in r.output()


@pytest.mark.parametrize("mode", MODES)
def test_serve_writes_its_link_into_the_link_file_and_prints_nothing(tmp_path, monkeypatch, capfd, mode):
    """Caliper C++: "serve() writes the control link to CALIPER_RUN_LINK_FILE atomically, and its public names
    only watch" in sdk/cpp/tests/test_cpp_sending.cpp."""
    monkeypatch.setenv("CALIPER_NETIO", "1" if mode == "native" else "0")
    for name in M._VARS:
        monkeypatch.delenv(name, raising=False)
    link = tmp_path / "link"
    monkeypatch.setenv(M.ENV_LINK, str(link))
    with caliper.serve() as server:
        written = link.read_text() == server._control_url
        assert written                   # a failure message holds no link
        permissions.check_mode(link, 0o600)
        assert [p.name for p in tmp_path.iterdir()] == ["link"]
        port, tokens = str(server.port), (server.token, server._control_token)
    out, err = capfd.readouterr()        # the complete output of the process, also of native code
    assert out == ""
    assert not any(secret in err for secret in (*tokens, f"127.0.0.1:{port}"))


@pytest.mark.parametrize("mode", MODES)
def test_serve_closes_when_it_cannot_write_its_link_file(tmp_path, monkeypatch, capfd, mode):
    monkeypatch.setenv("CALIPER_NETIO", "1" if mode == "native" else "0")
    for name in M._VARS:
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv(M.ENV_LINK, str(tmp_path / "missing" / "link"))
    with pytest.raises(FileNotFoundError):
        caliper.serve()
    assert caliper._net.current_server() is None
    out, err = capfd.readouterr()
    assert "token=" not in out + err


@pytest.mark.parametrize("mode", MODES)
@pytest.mark.parametrize("managed", [False, True])
def test_serve_prints_its_link_only_outside_a_managed_run(tmp_path, monkeypatch, capsys, mode, managed):
    monkeypatch.setenv("CALIPER_NETIO", "1" if mode == "native" else "0")
    for name in M._VARS:
        monkeypatch.delenv(name, raising=False)
    if managed:
        monkeypatch.setenv(M.ENV_DIR, str(tmp_path))
    with caliper.serve() as server:
        out, err = capsys.readouterr()
        assert out == ("" if managed else server.url + "\n")
        assert server.token not in err and server._control_token not in out + err


def test_mnist_waits_for_a_processed_app_attachment(monkeypatch):
    import caliper
    from caliper.examples import mnist

    link = types.SimpleNamespace(attached=False)
    server = types.SimpleNamespace(transport=types.SimpleNamespace(n_attached=1),
                                   producer=types.SimpleNamespace(links=[link]))
    monkeypatch.setattr(caliper._ROUTES, "server", lambda: server)
    slept = []
    def sleep(seconds):
        slept.append(seconds)
        link.attached = True
    monkeypatch.setattr(mnist.time, "sleep", sleep)
    assert mnist.wait_for_app(math.inf)          # no limit: the attachment ends the wait
    assert len(slept) == 1  # The first check saw the transport only. The next saw the link.


@pytest.mark.parametrize("mode", MODES)
def test_finished_model_can_fork_from_its_last_update(tmp_path, runs, mode):
    script = STEP + "\ntrain_step()\ncaliper.finish()"
    parent = Run(tmp_path, script, "parent", mode)
    runs.append(parent)
    state, reply = _act(parent.link(), M.CHECKPOINT, "finished")
    assert state.run["step"] == 1 and reply.status == "ok"
    final = parent.dir / "kept" / "checkpoint-1.pt"
    assert final.is_file()
    saved = torch.load(final, weights_only=True)
    assert saved["step"] == 1
    child = Run(tmp_path, script, "child", mode, resume=reply.message, parent="parent")
    runs.append(child)
    state, reply = _act(child.link(), M.STOP, "finished")
    assert state.run["step"] == 2 and reply.status == "ok"
    _, reply = _act(parent.link(), M.STOP, "finished")
    assert reply.status == "ok"
    assert parent.proc.wait() == child.proc.wait() == 0


@pytest.mark.parametrize("mode", MODES)
def test_a_stop_sends_its_replies_before_the_close(tmp_path, runs, mode):
    """A fork can request a checkpoint and then stop the parent. Both replies and the last
    sample must precede BYE even if the pump holds the replies until close. A second connection
    that reads nothing after HELLO must not keep the script alive."""
    from websockets.asyncio.client import connect

    r = Run(tmp_path, LATE, "late", mode)
    runs.append(r)
    stream = _stream(r.link())

    async def go():
        # One unread frame fills the idle viewer's receive queue.
        idle = await connect(stream._control_stream_url, max_queue=1, ping_interval=None, open_timeout=None,
                             close_timeout=None)
        try:
            await idle.send(w.encode(w.Hello("viewer", [w.CAP_CONTROLS], {"name": "idle",
                                                                         "version": "0"})))
            async with Viewer(stream) as v:
                await v.state(lambda m: m.run["state"] == "running" and {
                    a["name"] for a in m.actions} >= {M.CHECKPOINT, M.STOP})
                await views_entry(v, "sample")
                await v.send(w.Subscribe(1, "sample", request_id=1))
                first = await v.expect(w.Series)
                assert first.values.array().tolist() == [1.0]
                ck = await v.control("run", name=M.CHECKPOINT)
                st = await v.control("run", name=M.STOP)
                assert ck.status == "queued" and st.status == "queued", (ck, st)
                got = [await v.expect(w.ControlReply, lambda m, rid=q.request_id:
                                      m.request_id == rid) for q in (ck, st)]
                return got, first, await _close(v), v.seen
        finally:
            idle.transport.abort()

    (ck, st), first, close, seen = run(go())
    assert ck.status == "ok" and pathlib.Path(ck.message).is_file(), ck
    assert st.status == "ok" and st.message.startswith("stopping at step"), st
    last, = [m for m in seen if isinstance(m, w.Series) and m.start == first.total]
    bye = seen[-1]
    assert isinstance(bye, w.Bye)
    assert last.values.array().tolist() == [0.5]
    assert seen.index(ck) < seen.index(st) < seen.index(bye)
    assert seen.index(last) < seen.index(bye)
    assert close == (w.CLOSE_GOING_AWAY, w.BYE_CANCELLED)
    assert r.proc.wait() == 0, r.output()
    assert "stops at step" in r.output()


@pytest.mark.parametrize("mode", MODES)
@pytest.mark.parametrize("end", ["cleanup", "exception"])
def test_managed_close_distinguishes_an_error_from_an_orderly_exit(tmp_path, runs, mode, end):
    """The first reason stands when the script closes during an exception."""
    action = M.CHECKPOINT if end == "cleanup" else M.STOP
    script = TRAIN_SETUP + f"""
from caliper import _managed as M

# The first checkpoint publishes 'running' before it serves actions. A stop there
# would bypass the fault below. Queue the action before the only checkpoint.
with caliper._CTL.cond:
    caliper._CTL.cond.wait_for(lambda: caliper._CTL.actions[{action!r}].queued)

end = {end!r}
try:
    if end == "exception":
        raise RuntimeError("run failed")
finally:
    opt.step()
M.current().exit()  # Only the checkpoint without a stop returns from opt.step().
"""
    r = Run(tmp_path, script, end, mode)
    runs.append(r)

    outcome = ((w.CLOSE_NORMAL, w.BYE_NORMAL) if end == "cleanup" else (w.CLOSE_GOING_AWAY, w.BYE_ERROR))
    _, done = _act(r.link(), action, C.RUN_NONE, end=outcome)
    assert done.status == "ok"
    assert r.proc.wait() == 0


@pytest.mark.parametrize("mode", MODES)
def test_watch_model_alone_serves_an_inference_loop(tmp_path, runs, mode):
    r = Run(tmp_path, INFER, "infer", mode)
    runs.append(r)
    state, done = _act(r.link(), M.CHECKPOINT)
    assert state.params == [] and done.status == "ok", done
    ckpt = torch.load(done.message, weights_only=True)
    assert ckpt["optimizer"] is None and ckpt["step"] >= 1        # each forward pass is a step
    assert set(ckpt["model"]) == {"0.weight", "0.bias"}
    _, done = _act(r.link(), M.STOP)
    assert done.status == "ok", done
    assert r.proc.wait() == 0, r.output()


def test_values_that_do_not_fit_warn_or_clamp(tmp_path, monkeypatch):
    """A value of the wrong type warns and keeps the script's value; a number out of range is
    clamped like a value from a viewer; a parameter the runner names nothing for is untouched."""
    monkeypatch.setenv("CALIPER_RUN_DIR", str(tmp_path))
    monkeypatch.setenv("CALIPER_RUN_PARAMS", json.dumps({"a": "high", "b": 99, "c": 0.25}))
    ctl = C.Controls()
    monkeypatch.setattr(M, "PARAMETER_WARNING", "Override: " + M.PARAMETER_WARNING)
    with pytest.warns(RuntimeWarning, match="'a'") as registered:
        param = ctl.param("a", 1.0)
    assert param.value == 1.0
    with pytest.warns(RuntimeWarning) as restored:
        M._set(param, M.value(param.name))
    with pytest.raises(ValueError) as invalid:
        param.set(M.value(param.name))
    expected = M.PARAMETER_WARNING.format(name=param.name, reason=invalid.value)
    assert str(registered[0].message) == str(restored[0].message) == expected
    assert param.value == 1.0
    assert ctl.param("b", 2, min=0, max=10).value == 10
    assert ctl.param("c", 0.5).value == 0.25
    assert ctl.param("d", True).value is True
    monkeypatch.setenv("CALIPER_RUN_PARAMS", "[1, 2]")
    with pytest.warns(RuntimeWarning, match="not a JSON object"):
        assert M.current().values == {}
    monkeypatch.delenv("CALIPER_RUN_DIR")
    assert M.current() is None and ctl.param("c", 0.5).value == 0.5


LAUNCH = """
import os, subprocess, sys
script, steps, log, link, alive = sys.argv[1:6]
# The child keeps the write end of the test's pipe open until it exits.
child = subprocess.Popen([sys.executable, script, steps], stdout=subprocess.PIPE,
                         stderr=open(log, "wb"), pass_fds=(int(alive),))
assert child.stdout.readline() and os.path.exists(link)
os._exit(0)                       # as in a crash of the app: nothing ends the child
"""


@pytest.mark.skipif(not permissions.watch_parent, reason="the job object of the runner covers Windows")
def test_a_run_ends_when_the_process_that_started_it_ends(tmp_path):
    """The parent of a serving managed run exits without ending it; the run sees its new parent
    and exits, and says why in its output."""
    run_dir = tmp_path / "runs" / "orphan"
    run_dir.mkdir(parents=True)
    script, launch = tmp_path / "script.py", tmp_path / "launch.py"
    script.write_text(TRAIN_SETUP + "\nimport threading\nthreading.Event().wait()\n")
    launch.write_text(LAUNCH)
    log, link = run_dir / "output.log", run_dir / "link"
    env = dict(os.environ, PYTHONPATH=PYTHONPATH, CALIPER_SESSION="0", CALIPER_NETIO="0",
               CALIPER_RUN_ID="orphan", CALIPER_RUN_DIR=str(run_dir),
               CALIPER_RUN_LINK_FILE=str(link))
    for k in ("CALIPER_RUN_PARAMS", "CALIPER_RUN_RESUME", "CALIPER_RUN_PARENT"):
        env.pop(k, None)
    read_end, write_end = os.pipe()
    try:
        subprocess.run([sys.executable, str(launch), str(script), str(run_dir / "steps.jsonl"),
                        str(log), str(link), str(write_end)], env=env, check=True, pass_fds=(write_end,))
    finally:
        os.close(write_end)
    # The orphaned run is not a child of the test. Its end of the pipe closes when it exits,
    # whichever process reaps it.
    with os.fdopen(read_end, "rb") as alive:
        assert alive.read() == b""
    text = log.read_text(errors="replace")
    assert link.exists(), text
    assert "that started this managed run ended" in text


@pytest.mark.skipif(not permissions.watch_parent, reason="the job object of the runner covers Windows")
def test_a_run_ends_when_its_app_ended_before_the_import(tmp_path):
    """The app named by CALIPER_RUN_APP_PID ended before the script imported the managed-run code
    and before any watch(); the run exits at the import, with the reason in its output."""
    gone = subprocess.Popen([sys.executable, "-c", "pass"])
    gone.wait()
    run_dir = tmp_path / "runs" / "early"
    run_dir.mkdir(parents=True)
    script = tmp_path / "script.py"
    script.write_text("import threading\nimport caliper\ncaliper.param('lr', 0.1)\nthreading.Event().wait()\n")
    env = dict(os.environ, PYTHONPATH=PYTHONPATH, CALIPER_SESSION="0", CALIPER_NETIO="0",
               CALIPER_RUN_ID="early", CALIPER_RUN_DIR=str(run_dir),
               CALIPER_RUN_LINK_FILE=str(run_dir / "link"), CALIPER_RUN_APP_PID=str(gone.pid))
    for k in ("CALIPER_RUN_PARAMS", "CALIPER_RUN_RESUME", "CALIPER_RUN_PARENT"):
        env.pop(k, None)
    proc = subprocess.Popen([sys.executable, str(script)], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    out, _ = proc.communicate()
    text = out.decode(errors="replace")
    assert proc.returncode == M.PARENT_GONE_EXIT, text
    assert f"the process {gone.pid} that started this managed run ended" in text


@pytest.mark.skipif(not permissions.watch_parent, reason="the job object of the runner covers Windows")
def test_import_caliper_alone_ends_a_run_whose_app_ended(tmp_path):
    """A script that imports caliper and calls neither watch() nor param() still ends when the app
    named by CALIPER_RUN_APP_PID ended, with the reason in its output."""
    gone = subprocess.Popen([sys.executable, "-c", "pass"])
    gone.wait()
    run_dir = tmp_path / "runs" / "bare"
    run_dir.mkdir(parents=True)
    script = tmp_path / "script.py"
    script.write_text("import threading\nimport caliper\nthreading.Event().wait()\n")
    env = dict(os.environ, PYTHONPATH=PYTHONPATH, CALIPER_SESSION="0", CALIPER_NETIO="0",
               CALIPER_RUN_ID="bare", CALIPER_RUN_DIR=str(run_dir),
               CALIPER_RUN_LINK_FILE=str(run_dir / "link"), CALIPER_RUN_APP_PID=str(gone.pid))
    for k in ("CALIPER_RUN_PARAMS", "CALIPER_RUN_RESUME", "CALIPER_RUN_PARENT"):
        env.pop(k, None)
    proc = subprocess.Popen([sys.executable, str(script)], env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    out, _ = proc.communicate()
    text = out.decode(errors="replace")
    assert proc.returncode == M.PARENT_GONE_EXIT, text
    assert f"the process {gone.pid} that started this managed run ended" in text


IMPORT_PROBE = """
import json, sys, threading
import caliper
print(json.dumps({"managed": "caliper._managed" in sys.modules, "torch": "torch" in sys.modules,
                  "watch": any(t.name == "caliper-parent-watch" for t in threading.enumerate())}))
"""


def test_import_caliper_watches_the_app_only_when_the_app_is_named(tmp_path):
    """Without CALIPER_RUN_APP_PID, import caliper imports neither caliper._managed nor torch and
    starts no thread; with it, the import starts the watch of the app and still imports no torch."""
    env = dict(os.environ, PYTHONPATH=PYTHONPATH, CALIPER_SESSION="0", CALIPER_NETIO="0")
    for k in M._VARS + (M.ENV_APP_PID,):
        env.pop(k, None)

    def probe(env):
        done = subprocess.run([sys.executable, "-c", IMPORT_PROBE], env=env, cwd=str(tmp_path),
                              capture_output=True)
        assert done.returncode == 0, done.stderr.decode(errors="replace")
        return json.loads(done.stdout.decode().strip().splitlines()[-1])

    assert probe(dict(env, CALIPER_RUN_ID="plain", CALIPER_RUN_DIR=str(tmp_path))) == \
        {"managed": False, "torch": False, "watch": False}
    assert probe(env) == {"managed": False, "torch": False, "watch": False}
    # This process is the app: it runs while the probe looks.
    named = probe(dict(env, CALIPER_RUN_APP_PID=str(os.getpid())))
    assert named == {"managed": True, "torch": False, "watch": permissions.watch_parent}


def test_write_never_writes_through_a_link(tmp_path, monkeypatch):
    """The temporary file of _write is new (O_EXCL | O_NOFOLLOW): a link at its name is refused and
    the file that the link names is not changed; a normal write gives mode 0600."""
    victim = tmp_path / "victim.txt"
    victim.write_text("keep")
    trap = tmp_path / ".link.trap.tmp"
    trap.symlink_to(victim)
    monkeypatch.setattr(M, "_temp_name", lambda folder, base: str(trap))
    with pytest.raises(FileExistsError):
        M._write(str(tmp_path / "link"), b"http://127.0.0.1:1/")
    assert victim.read_text() == "keep"
    assert not (tmp_path / "link").exists()
    monkeypatch.undo()
    M._write(str(tmp_path / "link"), b"http://127.0.0.1:1/")
    assert (tmp_path / "link").read_bytes() == b"http://127.0.0.1:1/"
    permissions.check_mode(tmp_path / "link", 0o600)
    assert [p.name for p in tmp_path.iterdir() if p.name.endswith(".tmp")] == [trap.name]
