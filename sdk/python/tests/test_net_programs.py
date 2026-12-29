"""The wire path of GPU programs in the script (caliper._net_programs) over caliper.serve(), with a
websockets viewer: the capabilities programs and interventions only under
caliper.watch(model, optimizer), also on an open connection, PROGRAM set and remove reaching the facade and PROGRAM_STATE
answering them, the refusals of a viewer without the capability, of a read-only server and of a
wrong hash, the refused item of a script that cannot run programs, the unrequested status on a
change, the removal of every program after the last viewer left, and the key interventions of
CONTROLS only for a viewer that announced it."""
from __future__ import annotations

import asyncio
import hashlib
import threading
from contextlib import asynccontextmanager

import pytest

import caliper
from caliper import _net_programs as NP
from caliper import _wire as w

pytest.importorskip("websockets")
from run_thread import RunThread  # noqa: E402
from test_net_attach_order import Viewer  # noqa: E402
# Pytest supplies these fixtures to the program tests for both senders.
from test_net_controls import ctl, make_server, mode, server  # noqa: E402,F401

PROGRAM_CAPS = [w.CAP_CONTROLS, w.CAP_SELECTION, w.CAP_PROGRAMS, w.CAP_INTERVENTIONS]
WGSL = "@compute @workgroup_size(64) fn main() {}\n"
SHA = hashlib.sha256(WGSL.encode()).hexdigest()
PIXELS = {"inputs": [{"var": "w", "source": "live:fc.weight"}],
          "output": {"kind": "pixels", "width": 8, "height": 8}}


class FakeFacade:
    """caliper._programs as the producer runtime gives it: install, remove, status."""

    def __init__(self):
        self.lock = threading.Lock()
        self.installed: dict = {}
        self.calls: list = []
        self.state = "compiled"
        self.removed = threading.Event()

    def install(self, program_id, declaration, wgsl, *, scene=None, sha256=""):
        with self.lock:
            self.calls.append(("install", program_id, declaration, wgsl, scene, sha256))
            self.installed[program_id] = sha256
        return self.status()[-1]

    def set_params(self, program_id, params):
        with self.lock:
            self.calls.append(("set_params", program_id, params))

    def remove(self, program_id):
        with self.lock:
            self.calls.append(("remove", program_id))
            self.installed.pop(program_id, None)
            self.removed.set()

    def status(self):
        with self.lock:
            return [{"id": k, "kind": "pixels", "state": self.state, "every": None,
                     "every_min": 1, "runs": 0, "memory_bytes": 0,
                     "memory_limit_bytes": 64 << 20, "error": None, "sha256": v}
                    for k, v in self.installed.items()]


@pytest.fixture
def watching(monkeypatch):
    """A caliper.watch(model, optimizer) is on."""
    monkeypatch.setattr(NP, "_watches", 0)
    NP.enable()
    yield
    NP.disable()


@pytest.fixture
def flows(mode):
    """The program flows run on both senders: the native server's links carry the capabilities
    programs and interventions to Python."""


@pytest.fixture
def facade(monkeypatch):
    f = FakeFacade()
    monkeypatch.setattr(NP, "_facade", lambda: f)
    return f


@asynccontextmanager
async def program_viewer(server, caps=PROGRAM_CAPS, url=None):
    async with Viewer(server, capabilities=caps, url=url) as viewer:
        viewer.welcome = await viewer.next(w.Welcome)
        await viewer.next(w.Views, lambda m: m.session is not None)
        yield viewer


def _set(rid, pid="img", sha=SHA):
    return w.Program(rid, w.PROGRAM_SET, pid, PIXELS, WGSL, sha)


def test_capabilities_only_under_watch(monkeypatch, server):
    monkeypatch.setattr(NP, "_watches", 0)

    async def go():
        async with program_viewer(server) as v:
            assert w.CAP_PROGRAMS not in v.welcome.capabilities
            assert w.CAP_INTERVENTIONS not in v.welcome.capabilities
        NP.enable()
        try:
            async with program_viewer(server) as v:
                assert {w.CAP_PROGRAMS, w.CAP_INTERVENTIONS} <= set(v.welcome.capabilities)
        finally:
            NP.disable()
    asyncio.run(go())


async def _try_program(v, rid):
    """Send a program. Return its answer, with the last capabilities of the session and each CONTROLS before it."""
    listed, controls = None, []
    await v.send(_set(rid))
    while True:
        m = await v.next((w.Sessions, w.Controls, w.Error, w.ProgramState))
        if isinstance(m, w.Sessions):
            (entry,) = m.sessions
            listed = set(entry["capabilities"])
        elif isinstance(m, w.Controls):
            controls.append(m)
        elif m.request_id == rid:
            return m, listed, controls


def _first_points(controls):
    """The intervention points of the first CONTROLS that has interventions. A later one leaves the points out while
    they stay the same, and a viewer keeps them."""
    return next(m.interventions for m in controls if m.interventions is not None)["points"]


def test_an_open_connection_follows_the_first_and_the_last_watch(monkeypatch, flows, facade, server):
    torch = pytest.importorskip("torch")
    monkeypatch.setattr(NP, "_watches", 0)
    changing = {w.CAP_PROGRAMS, w.CAP_RESOURCES, w.CAP_INTERVENTIONS}
    watches = []

    def watch(*, optimizer):
        model = torch.nn.Sequential(torch.nn.Linear(2, 2), torch.nn.ReLU())
        watches.append(caliper.watch(model, torch.optim.SGD(model.parameters(), lr=0.1) if optimizer else None))
        return watches[-1]

    async def go():
        async with program_viewer(server, [*PROGRAM_CAPS, w.CAP_RESOURCES]) as v:
            answer, _, _ = await _try_program(v, 1)
            assert answer.code == w.ERR_UNSUPPORTED
            first = watch(optimizer=True)
            answer, listed, controls = await _try_program(v, 2)
            assert isinstance(answer, w.ProgramState), answer
            assert changing <= listed
            assert _first_points(controls)
            last = watch(optimizer=False)
            first.remove()
            answer, listed, _ = await _try_program(v, 3)
            assert isinstance(answer, w.ProgramState), answer
            assert listed is None
            last.remove()
            answer, listed, controls = await _try_program(v, 4)
            assert (answer.code, answer.in_reply_to) == (w.ERR_UNSUPPORTED, int(w.MsgType.PROGRAM))
            assert not changing & listed and w.CAP_CONTROLS in listed
            if not controls or controls[-1].interventions is not None:   # the native sender answers first
                await v.next(w.Controls, lambda m: m.interventions is None)
            watch(optimizer=True)
            answer, listed, controls = await _try_program(v, 5)
            assert isinstance(answer, w.ProgramState), answer
            assert changing <= listed
            assert _first_points(controls)
    try:
        asyncio.run(go())
    finally:
        for handle in watches:
            handle.remove()


def test_set_and_remove_reach_the_facade(flows, watching, facade, server):
    async def go():
        async with program_viewer(server) as v:
            await v.send(_set(5))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 5)
            assert [x["id"] for x in st.programs] == ["img"]
            assert st.programs[0]["sha256"] == SHA and "host" not in st.programs[0]
            assert facade.calls[0] == ("install", "img", PIXELS, WGSL, None, SHA)
            await v.send(w.Program(6, w.PROGRAM_REMOVE, "img"))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 6)
            assert st.programs == [] and facade.calls[-1] == ("remove", "img")
    asyncio.run(go())


def test_script_without_runtime_refuses_the_program(flows, watching, server, monkeypatch):
    class NoRuntime(FakeFacade):
        def install(self, *a, **k):               # a facade that cannot install raises
            raise NotImplementedError("no producer runtime")
    monkeypatch.setattr(NP, "_facade", lambda f=NoRuntime(): f)

    async def go():
        async with program_viewer(server) as v:
            await v.send(_set(7))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 7)
            (item,) = st.programs
            assert item["state"] == "refused" and item["error"]["code"] == NP.UNAVAILABLE
            await v.send(w.Program(8, w.PROGRAM_REMOVE, "img"))
            assert (await v.next(w.ProgramState, lambda m: m.request_id == 8)).programs == []
    asyncio.run(go())


@pytest.fixture
def programs(monkeypatch):
    """The real caliper._programs without a device: each program compiles at once."""
    from caliper import _programs as P
    for name in ("_prepare", "_check"):
        monkeypatch.setattr(P, name, lambda *a, **k: None)
    monkeypatch.setattr(P, "_compile", lambda p: setattr(p, "state", "compiled"))
    yield P
    for item in P.status():
        P.remove(item["id"])


async def _fill(v, count=w.MAX_PROGRAMS):
    """Install the programs p0, p1 and so on. Program p<n> has the request 100 + n."""
    for n in range(count):
        await v.send(_set(100 + n, pid=f"p{n}"))
        await v.next(w.ProgramState, lambda m, n=n: m.request_id == 100 + n)


def _ids(state):
    return [x["id"] for x in state.programs]


def test_one_program_above_the_limit_gets_the_limit_error(flows, watching, programs, server):
    async def go():
        async with program_viewer(server) as v:
            await _fill(v)
            await v.send(_set(7, pid="more"))
            answer = await v.next((w.Error, w.ProgramState), lambda m: m.request_id == 7)
            assert isinstance(answer, w.Error), _ids(answer)
            assert answer.code == w.ERR_LIMIT and "at most 16 programs" in answer.message
            # A new version of an installed program needs no new place.
            await v.send(_set(8, pid="p3"))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 8)
            assert sorted(_ids(st)) == sorted(f"p{n}" for n in range(16))
            assert {x["state"] for x in st.programs} == {"compiled"}
    asyncio.run(go())


def test_a_program_takes_the_place_of_a_removed_one(flows, watching, programs, server):
    async def go():
        async with program_viewer(server) as v:
            await _fill(v)
            await v.send(w.Program(6, w.PROGRAM_REMOVE, "p0"))
            await v.send(_set(7, pid="more"))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 7)
            assert "p0" not in _ids(st) and st.programs[-1]["id"] == "more"
            assert st.programs[-1]["state"] == "compiled"
    asyncio.run(go())


def test_a_program_waits_for_the_place_of_an_output_that_another_thread_clears(flows, watching, programs, server):
    """The training thread runs the output callbacks, thus it also clears the output of p0."""
    inside, leave = threading.Event(), threading.Event()

    def callback(_):
        inside.set()
        leave.wait()

    async def go():
        async with program_viewer(server) as v:
            await _fill(v)
            p0 = programs._PROGS["p0"]
            p0.runs = 1
            drain = RunThread(lambda: programs._drain_outputs((callback, (p0,))), inside.set)
            with programs._LOCK:
                programs._OUTPUT_DRAINING = True
            drain.start()
            try:
                assert await asyncio.to_thread(inside.wait)
                await v.send(w.Program(6, w.PROGRAM_REMOVE, "p0"))
                await v.send(_set(7, pid="more"))
                await v.send(w.Program(8, w.PROGRAM_PARAMS, "p1", params={"level": 1}))
                # The jobs run in order. The answer of the last one comes first, because the program waits.
                st = await v.next((w.Error, w.ProgramState), lambda m: m.request_id in (7, 8))
                assert st.request_id == 8, st
            finally:
                leave.set()
                await asyncio.to_thread(drain.join)
            st = await v.next((w.Error, w.ProgramState), lambda m: m.request_id == 7)
            assert isinstance(st, w.ProgramState), st
            assert st.programs[-1]["id"] == "more" and st.programs[-1]["state"] == "compiled"
    asyncio.run(go())


def test_the_programs_of_a_script_without_a_runtime_also_take_places(flows, watching, server, monkeypatch):
    class NoRuntime(FakeFacade):
        def install(self, *a, **k):
            raise NotImplementedError("no producer runtime")
    monkeypatch.setattr(NP, "_facade", lambda f=NoRuntime(): f)

    async def go():
        async with program_viewer(server) as v:
            await _fill(v)
            await v.send(_set(7, pid="more"))
            answer = await v.next((w.Error, w.ProgramState), lambda m: m.request_id == 7)
            assert isinstance(answer, w.Error) and answer.code == w.ERR_LIMIT
    asyncio.run(go())


@pytest.mark.parametrize("case", ["no_capability", "no_watch", "bad_hash"])
def test_refusals(monkeypatch, mode, facade, server, case):
    if mode == "native" and case == "bad_hash":
        pytest.skip("the native server's links do not carry the capability programs yet")
    monkeypatch.setattr(NP, "_watches", 0)
    if case != "no_watch":
        NP.enable()
        cleanup = NP.disable
    else:
        cleanup = None
    caps = [w.CAP_CONTROLS] if case == "no_capability" else PROGRAM_CAPS
    want = w.ERR_BAD_REQUEST if case == "bad_hash" else w.ERR_UNSUPPORTED

    async def go():
        async with program_viewer(server, caps) as v:
            await v.send(_set(9, sha="0" * 64 if case == "bad_hash" else SHA))
            e = await v.next(w.Error)
            assert (e.code, e.in_reply_to, e.request_id) == (want, int(w.MsgType.PROGRAM), 9)
    try:
        asyncio.run(go())
    finally:
        if cleanup is not None:
            cleanup()
    assert facade.calls == []


def test_read_only_server_forbids_programs(flows, watching, facade, make_server):
    s = make_server(control=False)

    async def go():
        async with program_viewer(s) as v:
            await v.send(_set(3))
            assert (await v.next(w.Error)).code == w.ERR_FORBIDDEN
    asyncio.run(go())
    assert facade.calls == []


def test_watch_connection_installs_no_program(flows, watching, facade, server):
    async def go():
        async with program_viewer(server, url=server.stream_url) as v:
            assert v.welcome.control is False
            await v.send(_set(3))
            assert (await v.next(w.Error)).code == w.ERR_FORBIDDEN
    asyncio.run(go())
    assert facade.calls == []


def test_unrequested_state_after_a_change(flows, watching, facade, server):
    async def go():
        async with program_viewer(server) as v:
            await v.send(_set(1))
            await v.next(w.ProgramState, lambda m: m.request_id == 1)
            facade.state = "running"
            st = await v.next(w.ProgramState, lambda m: m.request_id is None
                              and m.programs and m.programs[0]["state"] == "running")
            assert st.programs[0]["id"] == "img"
    asyncio.run(go())


def test_programs_end_after_the_last_viewer(flows, watching, facade, server):
    async def go():
        async with program_viewer(server) as v:
            await v.send(_set(1))
            await v.next(w.ProgramState, lambda m: m.request_id == 1)
    asyncio.run(go())
    facade.removed.wait()
    assert ("remove", "img") in facade.calls
    assert facade.installed == {}


def test_interventions_key_only_for_its_viewers(flows, watching, server):
    iv = {"points": [{"point": "fc", "kind": "module", "module": "fc"}], "active": []}
    meta = {"run": {"state": "running", "step": 1, "steps_left": 0}, "params": [],
            "actions": [], "interventions": iv}

    async def check_broadcast(viewer, expected):
        got = await viewer.next(w.Controls, lambda m: m.run.get("step") == meta["run"]["step"])
        assert got.interventions == expected

    async def go():
        async with program_viewer(server) as a, \
                program_viewer(server, [w.CAP_CONTROLS, w.CAP_SELECTION]) as b:
            async with asyncio.TaskGroup() as tasks:
                tasks.create_task(a.next(w.Controls))
                tasks.create_task(b.next(w.Controls))
            server.producer.controls.broadcast(w.MsgType.CONTROLS, meta)
            async with asyncio.TaskGroup() as tasks:
                tasks.create_task(check_broadcast(a, iv))
                tasks.create_task(check_broadcast(b, None))
    asyncio.run(go())


# ---- the params op and the operator id -----------------------------------------------------------
def test_the_params_op_form():
    msg = w.Program(4, w.PROGRAM_PARAMS, "img", params={"level": 0.5, "k_2": 3})
    got = w.decode(w.encode(msg))
    assert (got.op, got.id, got.params) == ("params", "img", {"level": 0.5, "k_2": 3})
    assert got.declaration is None and "declaration" not in msg.to_meta() and msg.to_sections() == []


@pytest.mark.parametrize("params", [
    None, {}, [], {"a": "1"}, {"a": float("nan")}, {"a": float("inf")}, {"a": True}, {"1a": 1}, {"__x": 1},
    {"a-b": 1}, {"": 1}, {"x" * 64: 1}, {f"p{i}": 1 for i in range(17)}])
def test_the_params_op_refuses_a_bad_form(params):
    meta = {"request_id": 1, "op": "params", "id": "img"}
    if params is not None:
        meta["params"] = params
    with pytest.raises(w.MessageError):
        w.Program.from_frame(w.Frame(w.MsgType.PROGRAM, meta, []))


def test_the_params_op_takes_16_names_of_63_bytes():
    ps = {("p" * 62 + str(i % 10)) if i == 0 else f"p{i}": 1.5 for i in range(16)}
    meta = {"request_id": 1, "op": "params", "id": "img", "params": ps}
    assert w.Program.from_frame(w.Frame(w.MsgType.PROGRAM, meta, [])).params == ps
    assert w.Program.from_frame(w.Frame(w.MsgType.PROGRAM, dict(meta, params={"x" * 63: 1}), [])).params


@pytest.mark.parametrize("pid,ok", [
    ("operator.terrain.0", True), ("operator.a-b_c1.12345", True), ("operator.t.123456", False),
    ("operator.t.", False), ("operator..1", False), ("operator.T.1", False), ("operator.1a.1", False),
    ("operator.t", False), ("operator.t.x", False), ("operator." + "a" * 45 + ".1", False),
    ("operator." + "a" * 44 + ".1", True), ("img", True), ("Img", False), ("a.b", False)])
def test_the_operator_id_form(pid, ok):
    assert w._program_id(pid) is ok


def _decl(**kw):
    d = {"output": {"kind": "tensor", "shape": [4, 4]}}
    d.update(kw)
    return d


@pytest.mark.parametrize("decl,ok", [
    (_decl(), True), (_decl(params={"level": 1}, builtin="surface@1"), True),
    (_decl(builtin=""), False), (_decl(builtin="b" * 33), False), (_decl(builtin=3), False),
    (_decl(params={}), False), (_decl(params={"__x": 1}), False),
    ({"output": {"kind": "tensor", "shape": [1000, 1000]}}, True),
    ({"output": {"kind": "tensor", "shape": [1001, 1000]}}, False),
    ({"output": {"kind": "tensor", "shape": []}}, False),
    ({"output": {"kind": "tensor", "shape": [1, 1, 1, 1, 1]}}, False),
    ({"output": {"kind": "tensor", "shape": [0, 4]}}, False),
    ({"output": {"kind": "tensor"}}, False),
    ({"output": {"kind": "tensor", "shape": [4], "width": 4}}, False)])
def test_a_set_declaration_with_a_tensor_output(decl, ok):
    meta = {"request_id": 1, "op": "set", "id": "operator.t.0", "declaration": decl, "sha256": SHA}
    sec = w.Section.from_array(w.SECTION_WGSL, __import__("numpy").frombuffer(WGSL.encode(), dtype="uint8"))
    frame = w.Frame(w.MsgType.PROGRAM, meta, [sec])
    if ok:
        assert w.Program.from_frame(frame).declaration == decl
    else:
        with pytest.raises(w.MessageError):
            w.Program.from_frame(frame)


def test_the_params_op_is_applied_and_answered(mode, watching, facade, server):
    if mode == "native":
        pytest.skip("the native server's links do not carry the params op yet")

    async def go():
        async with program_viewer(server) as v:
            await v.send(w.Program(1, w.PROGRAM_SET, "operator.t.0",
                                   {"output": {"kind": "tensor", "shape": [2, 2]}, "builtin": "surface@1",
                                    "params": {"level": 1}}, WGSL, SHA))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 1)
            assert [x["id"] for x in st.programs] == ["operator.t.0"]
            await v.send(w.Program(2, w.PROGRAM_PARAMS, "operator.t.0", params={"level": 2.5}))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 2)
            assert facade.calls[-1] == ("set_params", "operator.t.0", {"level": 2.5})
            assert [x["id"] for x in st.programs] == ["operator.t.0"]
            await v.send(w.Program(3, w.PROGRAM_PARAMS, "gone", params={"level": 1}))
            st = await v.next(w.ProgramState, lambda m: m.request_id == 3)
            assert [x["id"] for x in st.programs] == ["operator.t.0"]
    asyncio.run(go())


PIN = {"name": "arcs", "version": 1, "hash": "sha256:" + "b" * 64}


def _instance(rid=9, pid="arcs", pin=PIN):
    return w.Program(rid, w.PROGRAM_SET, pid, piece=pin, manifest={"name": "arcs"},
                     bind={"a": "live:x"}, params={"k": 1.0}, panel="p1", segments=None,
                     common="fn c() {}", derive="fn d() {}", draw="fn r() {}")


class _PieceFacade:
    def __init__(self, error=None):
        self.error, self.calls = error, []

    def install_piece(self, program_id, **kw):
        if self.error:
            raise self.error
        self.calls.append((program_id, kw))


class _Link:
    caps = frozenset({w.CAP_PROGRAMS, w.CAP_RESOURCES})
    queued: list

    def __init__(self):
        self.queued = []

    def queue(self, m):
        self.queued.append(m)


class _Controls:
    def may_control(self, link):
        return True


@pytest.fixture
def port():
    port = NP.ProgramsPort(_Controls())
    yield port
    port.close()


def test_only_server_program_ports_are_live(port, server):
    from caliper import _programs

    # A refusal traceback can keep a standalone port alive when a server starts.
    controls = server.producer.controls
    live = _programs._controls_ports()
    assert controls in live
    assert all(ctl.server.producer.controls is ctl for ctl in live)
    # The program thread reads the registry directly, without a check for closed ports.
    assert port not in NP._ports
    server.close()
    assert controls.programs not in NP._ports
    assert controls not in _programs._controls_ports()


def test_an_instance_reaches_install_piece_with_its_fields(monkeypatch, port):
    f = _PieceFacade()
    monkeypatch.setattr(NP, "_facade", lambda: f)
    port._apply(_instance())
    assert f.calls == [("arcs", {"piece": PIN, "manifest": {"name": "arcs"}, "bind": {"a": "live:x"},
                                 "params": {"k": 1.0}, "panel": "p1", "segments": None,
                                 "common": "fn c() {}", "derive": "fn d() {}", "draw": "fn r() {}"})]
    assert "arcs" in port._installed and "arcs" not in port._local


@pytest.mark.parametrize("pin_hash,shown", [("sha256:" + "b" * 64, "b" * 64), ("sha256:nothex", "")])
def test_an_instance_that_the_script_cannot_run_gives_a_refused_piece_item(monkeypatch, port, pin_hash, shown):
    monkeypatch.setattr(NP, "_facade", lambda: _PieceFacade(NotImplementedError("no runtime")))
    port._apply(_instance(pin=dict(PIN, hash=pin_hash)))
    item = port._local["arcs"]
    assert item["kind"] == w.STATUS_PIECE and item["state"] == "refused"
    assert item["error"]["code"] == NP.UNAVAILABLE and item["sha256"] == shown
    assert w._status_item(item) and "arcs" not in port._installed


def test_on_program_queues_an_instance_without_a_hash_check(monkeypatch, watching, port):
    monkeypatch.setattr(port, "_start", lambda: None)
    link = _Link()
    port.on_program(link, _instance())
    assert link.queued == [] and port._jobs.qsize() == 1
