"""The shared-memory run that other processes attach to.

Without a viewer: the session file, attached() (near-free), alloc() aliasing
the shared segment, publish/claimed_slots, close() cleanup. With a viewer of
these tests that knows only the protocol of caliper/live.h: the end of a script
by a signal and by a close. With a viewer: a headless caliper-viewer process
(offscreen canvas, --dump-dir) attached to the same session: its heartbeat
makes attached() True and a published heatmap appears byte-exact in its
texture (caliper_core_view_readback in the viewer), CPU and MPS; killing it
turns attached() False without blocking the script.
"""
from __future__ import annotations

from contextlib import closing, contextmanager
import json
import math
import mmap
import os
import select
import signal
import socket
import struct
import subprocess
import sys
import textwrap
import threading
import time
from pathlib import Path
from urllib.parse import quote

import numpy as np
import pytest
from _platform import has_viewer, has_cuda_slots, shared_memory_names
import torch

from caliper import _ring, live
from conftest import DEVICES, reference_heatmap
from process_end import end_processes



@pytest.fixture
def root(tmp_path, monkeypatch):
    """A private data root: session files go to <root>/live."""
    monkeypatch.setenv("CALIPER_DATA_DIR", str(tmp_path))
    return tmp_path


@pytest.fixture
def tr(root):
    t = live.SessionTransport.open(script_name="unit_session.py")
    yield t
    t.close()


def heatmap_spec(h, w, device):
    return _ring.ViewSpec(kind=_ring.KIND_HEATMAP, shape=(h, w), dtype=torch.float32,
                          device=torch.device(device))


def host_floats(seg, offset_key, slot, n):
    info = seg.info()
    import ctypes
    addr = info["host_ptr"] + info[offset_key][slot]
    return np.ctypeslib.as_array((ctypes.c_float * n).from_address(addr)).copy()


def alloc_slots(t, name, spec, n=3):
    slots = []
    for i in range(n):
        p = t.alloc(name, spec, i, _ring.ROLE_PAYLOAD, spec.shape, spec.dtype)
        s = t.alloc(name, spec, i, _ring.ROLE_STATS, (_ring.STATS_FLOATS,), torch.float32)
        slots.append(_ring.Slot(i, p, s))
    return slots


def meta(slot, **kw):
    return _ring.SnapshotMeta(kind=_ring.KIND_HEATMAP, slot=slot, seq=0, stamp_ns=time.monotonic_ns(), **kw)


# ---------------------------------------------------------------------------
# without a viewer
# ---------------------------------------------------------------------------
def test_open_writes_session_file(root, tr):
    f = Path(tr.session_file)
    assert (f.stat().st_mode & 0o777) == 0o600
    d = json.loads(f.read_text())
    assert f == root / "live" / f"session-{tr.session}.json"
    assert d["protocol"] == live._ext().PROTOCOL_VERSION
    assert d["pid"] == os.getpid()
    assert d["session"] == tr.session
    assert d["script"] == "unit_session.py"
    assert d["start_unix_ms"] > 0
    assert d["views"] == []
    spec = heatmap_spec(4, 4, "cpu")
    tr.alloc("w", spec, 0, _ring.ROLE_PAYLOAD, (4, 4), torch.float32)
    d = json.loads(f.read_text())
    assert d["views"] == ["w"]
    [s] = [s for s in live.list_sessions() if s["session"] == tr.session]
    assert s["pid"] == os.getpid() and s["alive"] and s["compatible"]
    assert s["script"] == "unit_session.py" and s["view_count"] == 1 and s["viewer_pid"] == 0
    assert live.data_root() == str(root)


def test_the_session_list_names_the_script_and_counts_its_views(tr, capsys):
    # --8<-- [start:sessions]
    from caliper import live

    for entry in live.list_sessions():
        print(entry["pid"], entry["script"], entry["session"], entry["view_count"])
    # --8<-- [end:sessions]
    assert capsys.readouterr().out.split() == [str(os.getpid()), "unit_session.py", tr.session, "0"]


def test_attached_false_and_near_free(tr):
    assert tr.attached() is False
    n = 10_000
    ts = []
    f = tr.attached
    clock = time.perf_counter_ns
    for _ in range(n):
        a = clock()
        r = f()
        ts.append(clock() - a)
        assert r is False
    ts.sort()
    med_us = ts[n // 2] / 1e3
    any_attached = False
    t0 = clock()
    for _ in range(n):
        any_attached |= f()
    loop_us = (clock() - t0) / n / 1e3
    assert any_attached is False
    # The test measures and reports the per-call cost and does not gate on it.
    print(f"attached(): median {med_us:.3f} us per call (timed singly), {loop_us:.3f} us in a loop")
    assert math.isfinite(med_us) and med_us >= 0
    assert math.isfinite(loop_us) and loop_us >= 0


def test_region_checks_extent(tr):
    spec = heatmap_spec(2, 4, "cpu")
    tr.alloc("region", spec, 0, _ring.ROLE_PAYLOAD, spec.shape, spec.dtype)
    seg = tr.segment("region")
    # A byte window inside a float32 payload stays valid, as in the Metal binding.
    window = torch.from_dlpack(seg.region("payload", 0, "cpu", [4], "uint8"))
    assert window.dtype == torch.uint8 and window.shape == (4,)
    assert window.data_ptr() == seg.info()["host_ptr"] + seg.info()["slot_offsets"][0]
    for shape, dtype in (([2**62, 16], "float32"), ([9], "float32"), ([33], "uint8")):
        with pytest.raises(ValueError):
            seg.region("payload", 0, "cpu", shape, dtype)
    with pytest.raises(ValueError):
        seg.region("payload", 0, "cuda", [2, 4], "float32")
    with pytest.raises(ValueError):
        seg.region("aux", 0, "cpu", [1], "float32")


@pytest.mark.parametrize("device", DEVICES)
def test_alloc_aliases_the_segment(tr, device):
    spec = heatmap_spec(8, 16, device)
    slots = alloc_slots(tr, "w", spec)
    seg = tr.segment("w")
    assert seg.slot_count == 3
    for s in slots:
        assert s.payload.device.type == device and s.payload.shape == (8, 16)
        assert s.stats.device.type == device and s.stats.shape == (_ring.STATS_FLOATS,)
    x = torch.arange(8 * 16, dtype=torch.float32).reshape(8, 16)
    slots[1].payload.copy_(x.to(device))
    torch.aminmax(slots[1].payload, out=(slots[1].stats[0], slots[1].stats[1]))
    if device == "mps":
        torch.mps.synchronize()
    np.testing.assert_array_equal(host_floats(seg, "slot_offsets", 1, 128), x.numpy().ravel())
    np.testing.assert_array_equal(host_floats(seg, "stats_offsets", 1, 2), [0.0, 127.0])
    assert not host_floats(seg, "slot_offsets", 0, 128).any()   # other slots untouched
    # Points: (N,3) payload + (N,) aux per slot, in the same segment.
    pspec = _ring.ViewSpec(kind=_ring.KIND_POINTS, shape=(32, 3), dtype=torch.float32,
                           device=torch.device(device), aux_shape=(32,))
    aux = tr.alloc("pts", pspec, 2, _ring.ROLE_AUX, (32,), torch.float32)
    aux.copy_(torch.arange(32, dtype=torch.float32).to(device) % 4)
    if device == "mps":
        torch.mps.synchronize()
    np.testing.assert_array_equal(host_floats(tr.segment("pts"), "aux_offsets", 2, 32),
                                  np.arange(32) % 4)
    # A region larger than the view's is refused.
    with pytest.raises(ValueError):
        tr.alloc("w", spec, 0, _ring.ROLE_PAYLOAD, (9, 16), torch.float32)
    # A changed spec recreates the segment.
    tr.alloc("w", heatmap_spec(4, 4, device), 0, _ring.ROLE_PAYLOAD, (4, 4), torch.float32)
    assert tr.segment("w") is not seg and tr.segment("w").info()["host_ptr"] != seg.info()["host_ptr"]
    assert seg.info()["table_index"] == -1


def test_publish_and_claimed_slots(tr):
    spec = heatmap_spec(4, 4, "cpu")
    slots = alloc_slots(tr, "w", spec)
    seg = tr.segment("w")
    assert tr.claimed_slots("w") == () and tr.claimed_slots("nope") == ()
    tr.publish("w", slots[2], meta(2, colormap=2, vmin=-1.0, vmax=3.0,
                                   flags=_ring.FLAG_AUTO_VMIN | _ring.FLAG_RAW, stats_count=2))
    assert seg.published() == (2, 1)
    m = seg.slot_meta(2)
    ext = live._ext()
    assert m["seq"] == 1 and m["colormap"] == 2 and m["vmin"] == -1.0 and m["vmax"] == 3.0
    assert m["flags"] == ext.SNAP_AUTO_VMIN | ext.SNAP_RAW
    # A viewer's claims (as live_core.cpp leaves them).
    seg._set_claims(2, -1)
    assert tr.claimed_slots("w") == (2,)
    seg._set_claims(2, 0)          # points: current 2 (== published), superseded 0
    assert set(tr.claimed_slots("w")) == {0, 2}
    tr.publish("w", slots[1], meta(1))
    assert set(tr.claimed_slots("w")) == {0, 2}
    seg._set_claims(-1, -1)
    # Series: one slot, series_total carried.
    sspec = _ring.ViewSpec(kind=_ring.KIND_SERIES, shape=(64,), dtype=torch.float32,
                           device=torch.device("cpu"), slots=1)
    sp = tr.alloc("loss", sspec, 0, _ring.ROLE_PAYLOAD, (64,), torch.float32)
    sp[:5] = torch.arange(5.0)
    tr.publish("loss", 0, _ring.SnapshotMeta(kind=_ring.KIND_SERIES, slot=0, seq=0,
                                              stamp_ns=time.monotonic_ns(), series_total=5, stats_count=0))
    assert tr.segment("loss").slot_count == 1
    assert tr.segment("loss").slot_meta(0)["series_total"] == 5
    st = tr.stats()
    assert st["views"]["w"]["published"] == 2 and st["views"]["loss"]["seq"] == 1
    tr.count_drop("w")
    assert tr.stats()["views"]["w"]["dropped_client"] == 1


def session_files(root):
    """The files of the sessions of a data root, without the lock of their folder."""
    return sorted(p.name for p in (root / "live").iterdir() if p.name != ".lock")


def test_close_removes_the_session_files(root, tr):
    t = tr
    alloc_slots(t, "w", heatmap_spec(4, 4, "cpu"))
    assert session_files(root) == [f"session-{t.session}.{x}" for x in ("json", "lock", "sock")]
    t.close()
    t.close()   # idempotent
    assert session_files(root) == []
    assert t.attached() is False and t.session_file == ""
    assert [s for s in live.list_sessions() if s["session"] == t.session] == []


class SocketViewer:
    """A viewer that knows only the protocol of caliper/live.h and shares no code with Caliper."""

    MESSAGE = struct.Struct("=4sIIiQ")   # magic, version, type, pid, view number
    ADMITTED, BUSY, FULL, VIEW, GONE = 1, 2, 3, 4, 5
    CONTROL_STATE = struct.Struct("=28xI")   # CaliperLiveControl.state, 2 after a close

    def __init__(self, root, token):
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        # A long data folder has a link to a socket in the temporary folder.
        self.socket.connect(os.path.realpath(root / "live" / f"session-{token}.sock"))
        self.answer, self.pid, _, self.control = self.receive()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.socket.close()

    def receive(self):
        """The next message with a mapping of its segment. None at the end of the connection."""
        data, files, *_ = socket.recv_fds(self.socket, self.MESSAGE.size, 1)
        if not data:
            return None
        while len(data) < self.MESSAGE.size:
            data += self.socket.recv(self.MESSAGE.size - len(data))
        magic, version, kind, pid, number = self.MESSAGE.unpack(data)
        assert magic == b"CLIV" and version == live._ext().PROTOCOL_VERSION
        memory = None
        for fd in files:
            memory = mmap.mmap(fd, os.fstat(fd).st_size)
            os.close(fd)
        return kind, pid, number, memory

    def view(self, number):
        self.socket.sendall(self.MESSAGE.pack(b"CLIV", live._ext().PROTOCOL_VERSION, self.VIEW, 0, number))
        kind, _, answered, memory = self.receive()
        assert answered == number and kind in (self.VIEW, self.GONE)
        return memory

    def closed(self):
        return {1: False, 2: True}[self.CONTROL_STATE.unpack_from(self.control)[0]]


# A script that shows one view. One line from the test publishes the next value or closes the session.
STREAMING = r"""
import sys, time, torch
from caliper import live, _ring
t = live.SessionTransport.open(script_name="streaming.py")
spec = _ring.ViewSpec(kind=_ring.KIND_HEATMAP, shape=(4, 4), dtype=torch.float32, device=torch.device("cpu"))
def show(name, value):
    slot = t.alloc(name, spec, 0, "payload", (4, 4), torch.float32)
    slot.fill_(value)
    t.publish(name, 0, _ring.SnapshotMeta(kind=_ring.KIND_HEATMAP, slot=0, seq=0, stamp_ns=time.monotonic_ns()))
    return t.segment(name).info()["slot_offsets"][0]
print(t.session, show("first", 1.5), flush=True)
for line in sys.stdin:
    if line == "show\n":
        print(show("second", 2.5), flush=True)
    else:
        t.close()
        print("closed", flush=True)
"""


@contextmanager
def streaming_script():
    with subprocess.Popen([sys.executable, "-c", STREAMING], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, bufsize=1) as p:
        token, offset = p.stdout.readline().split()
        try:
            yield p, token, int(offset)
        finally:
            end_processes(p)


def values(memory, offset):
    return np.frombuffer(memory, np.float32, 16, offset).copy()


@pytest.mark.parametrize("sig", [signal.SIGKILL, signal.SIGTERM])
def test_a_viewer_reports_a_killed_script_as_lost_and_keeps_its_frame(root, sig):
    with streaming_script() as (p, token, offset), SocketViewer(root, token) as viewer:
        assert viewer.answer == viewer.ADMITTED
        frame = viewer.view(1)
        assert (values(frame, offset) == 1.5).all()
        # The record goes first, so no part of the report can come from it.
        (root / "live" / f"session-{token}.json").unlink()
        p.send_signal(sig)
        assert p.wait() == -sig
        assert viewer.receive() is None   # the end of the connection, without a wait for a time
        assert not viewer.closed()        # thus a loss
        assert (values(frame, offset) == 1.5).all()
        assert not any(token in name for name in shared_memory_names())
    # Nobody listed the sessions yet. The list finds only files and removes them.
    assert live.list_sessions() == []
    assert session_files(root) == []


def test_a_viewer_gets_a_later_view_and_sees_a_close_as_a_close(root):
    with streaming_script() as (p, token, _), SocketViewer(root, token) as viewer:
        [entry] = live.list_sessions()
        assert entry["viewer_pid"] == os.getpid() and entry["view_count"] == 1
        assert viewer.view(2) is None
        with SocketViewer(root, token) as second:
            assert (second.answer, second.pid) == (second.BUSY, os.getpid())
        p.stdin.write("show\n")
        offset = int(p.stdout.readline())
        frame = viewer.view(2)
        assert (values(frame, offset) == 2.5).all()
        p.stdin.write("close\n")
        assert p.stdout.readline() == "closed\n"
        assert viewer.receive() is None
        assert viewer.closed()
        assert (values(frame, offset) == 2.5).all()
        assert session_files(root) == []


def test_the_end_of_a_script_leaves_its_views_in_the_table(root, tr, monkeypatch):
    """A viewer drops a view that leaves the table, thus the close removes no view."""
    import caliper

    monkeypatch.setattr(tr, "attached", lambda: True)
    caliper._attach_transport(tr)
    try:
        with SocketViewer(root, tr.session) as viewer:
            assert caliper.show(torch.zeros(4, 4), name="kept-view", rate=0)
            assert b"kept-view\0" in viewer.control[:]
            caliper.close()
            assert viewer.receive() is None
            assert viewer.closed()
            assert b"kept-view\0" in viewer.control[:]
    finally:
        caliper.close()


@pytest.mark.skipif(not hasattr(os, "fork"), reason="needs fork")
def test_a_worker_of_a_killed_script_does_not_keep_the_session(root):
    code = STREAMING.split("for line")[0] + textwrap.dedent("""
        import os
        sys.stdin.readline()
        if os.fork() == 0:
            print("worker", flush=True)
            os.read(0, 1)
            os._exit(0)
        os.waitpid(-1, 0)
    """)
    with subprocess.Popen([sys.executable, "-W", "ignore", "-c", code], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, bufsize=1) as p:
        token = p.stdout.readline().split()[0]
        with SocketViewer(root, token) as viewer:
            # A new worker has the lock and the connection until its fork handler closes them.
            # The worker answers after the handler.
            p.stdin.write("fork\n")
            assert p.stdout.readline() == "worker\n"
            p.kill()
            p.wait()
            assert viewer.receive() is None
        assert live.list_sessions() == []
        with live.SessionTransport.open(session=token) as replacement:
            assert replacement.session == token
        p.stdin.close()   # the worker ends


# ---------------------------------------------------------------------------
# with a viewer process (headless caliper-viewer)
# ---------------------------------------------------------------------------
def viewer_output(viewer, path, read):
    """Read the next atomic dump or log entry. The headless viewer runs on macOS."""
    fd = os.open(path, os.O_RDONLY)
    try:
        with closing(select.kqueue()) as queue:
            try:
                queue.control([
                    select.kevent(fd, select.KQ_FILTER_VNODE, select.KQ_EV_ADD, select.KQ_NOTE_WRITE),
                    select.kevent(viewer.pid, select.KQ_FILTER_PROC, select.KQ_EV_ADD, select.KQ_NOTE_EXIT),
                ], 0)
            except ProcessLookupError:
                return read()
            while viewer.poll() is None:
                result = read()
                if result:
                    return result
                if queue.control(None, 1)[0].filter == select.KQ_FILTER_PROC:
                    break
            return read()
    finally:
        os.close(fd)


def attach_or_skip(tr, log):
    """The transport also ends the heartbeat wait if the viewer exits."""
    if not tr.wait_attached(float("inf")):
        pytest.skip(f"the headless viewer did not attach (no GPU?): {log.read_text()[-600:]}")


def wait_for_publication():
    """Observe the publisher going idle without a flush that could publish the slot itself."""
    import caliper

    idle = threading.Event()
    wake = caliper._ROUTES.publisher()._wake
    clear = wake.clear

    def published():
        clear()
        idle.set()

    with pytest.MonkeyPatch.context() as patch:
        with _ring.LOCK:
            if not wake.is_set():
                return
            patch.setattr(wake, "clear", published)
        idle.wait()


def flush_all():
    """Flush until no snapshot is pending."""
    import caliper
    assert caliper.flush(timeout=float("inf")) == 0


def await_message(conn, process):
    """Wait for a message from ``process`` on ``conn``. A producer that exited first fails the test."""
    from multiprocessing.connection import wait
    wait([conn, process.sentinel])
    if not conn.poll():
        pytest.fail(f"the producer exited before it sent a message, exit code {process.exitcode}")
    try:
        return conn.recv()
    except EOFError:
        pytest.fail(f"the producer exited before it sent a message, exit code {process.exitcode}")


def dump_file(name: str, ext: str) -> str:
    """The file of a view in the dump folder of the viewer: the rule of docs/python/viewer.md, View Dump."""
    return "".join(f"%{ord(c):02X}" if "A" <= c <= "Z" else quote(c, safe="") for c in name) + ext


def dumped(d: Path, name: str, seq: int):
    j = d / dump_file(name, ".json")
    if not j.exists():
        return None
    info = json.loads(j.read_text())
    if info["seq"] < seq:
        return None
    px = np.fromfile(d / info["file"], dtype=np.uint8)
    return info, px.reshape(info["height"], info["width"], 4)


# The viewer process builds only on macOS until the Linux app part of the series.
needs_viewer = pytest.mark.skipif(not has_viewer, reason="caliper-viewer builds only on macOS")


@needs_viewer
@pytest.mark.parametrize("device", DEVICES)
def test_viewer_attaches_and_draws_byte_exact(tr, tmp_path, device):
    dump = tmp_path / "dump"
    dump.mkdir()
    log = tmp_path / "viewer.log"
    v = tr.launch_viewer(args=("--headless", "--dump-dir", str(dump), "--size", "64x64",
                               "--stats"), log=str(log))
    try:
        attach_or_skip(tr, log)
        assert tr.attached() is True and tr.viewer_alive()
        assert tr.stats()["viewer_pid"] == v.pid
        H, W = 48, 64
        slots = alloc_slots(tr, "ramp", heatmap_spec(H, W, device))
        ramp = (torch.arange(W, dtype=torch.float32) / (W - 1)).repeat(H, 1)

        # 1: fixed range, written on the producer's device.
        slots[0].payload.copy_(ramp.to(device))
        if device == "mps":
            torch.mps.synchronize()   # the ring polls an Event instead; the test just waits
        tr.publish("ramp", slots[0], meta(0, colormap=0, vmin=0.0, vmax=1.0))
        got = viewer_output(v, dump, lambda: dumped(dump, "ramp", 1))
        assert got is not None, log.read_text()[-800:]
        info, px = got
        assert info["width"] == W and info["height"] == H
        if device == "mps":
            assert info["path"] == "compute-imported" and info["imported"] == 1
        assert np.array_equal(px, reference_heatmap(ramp.numpy(), "viridis", 0.0, 1.0))
        assert tr.claimed_slots("ramp") == (0,)

        # 2: autoscaled: the range comes from the slot's stats (GPU aminmax).
        torch.manual_seed(0)
        x = torch.randn(H, W) * 3 + 1
        s = slots[1]
        s.payload.copy_(x.to(device))
        torch.aminmax(s.payload, out=(s.stats[0], s.stats[1]))
        if device == "mps":
            torch.mps.synchronize()
        tr.publish("ramp", s, meta(1, colormap=2, flags=_ring.FLAG_AUTO_VMIN | _ring.FLAG_AUTO_VMAX))
        got = viewer_output(v, dump, lambda: dumped(dump, "ramp", 2))
        assert got is not None
        lo, hi = float(x.min()), float(x.max())
        assert np.array_equal(got[1], reference_heatmap(x.numpy(), "rdbu", lo, hi))
        assert viewer_output(v, log, lambda: tr.claimed_slots("ramp") == (1,))

        # The viewer dies: nothing blocks, attached() turns False, publishing
        # still works (snapshots just stop being drawn).
        v.send_signal(signal.SIGKILL)
        v.wait()
        assert not tr.viewer_alive() and tr.wait_viewer()
        # After the child exits, check the separate heartbeat of the shared session.
        tr._viewer = None
        assert tr.wait_viewer() and not tr.attached()
        tr.publish("ramp", slots[2], meta(2, vmin=0.0, vmax=1.0))
    finally:
        end_processes(v)


@needs_viewer
def test_viewer_sees_the_session_end_and_keeps_its_frames(tr, tmp_path):
    dump = tmp_path / "dump"
    dump.mkdir()
    log = tmp_path / "viewer.log"
    v = tr.launch_viewer(args=("--headless", "--dump-dir", str(dump), "--size", "32x32",
                               "--stats"), log=str(log))
    try:
        attach_or_skip(tr, log)
        slots = alloc_slots(tr, "w", heatmap_spec(8, 8, "cpu"))
        slots[0].payload.fill_(0.5)
        tr.publish("w", slots[0], meta(0, vmin=0.0, vmax=1.0))
        assert viewer_output(v, dump, lambda: dumped(dump, "w", 1))
        tr.close()                       # the script ends cleanly; never waits on the viewer
        assert v.poll() is None          # the viewer stays up
        assert viewer_output(v, log, lambda: "client=exited" in log.read_text()), log.read_text()[-800:]
        line = [ln for ln in log.read_text().splitlines() if "client=exited" in ln][-1]
        assert " views=1" in line        # it keeps what it received
    finally:
        end_processes(v)


@needs_viewer
def test_viewer_dump_names_a_file_after_each_view(tr, tmp_path):
    """The dump folder has the files of each view, for each name that the protocol permits."""
    # The second name is an encoded text, thus a different name. The next two differ only in case.
    names = ['../heat "a"', "../heat%20%22a%22", "loss/MLP", "Loss/mlp", "w"]
    dump = tmp_path / "dump"
    dump.mkdir()
    log = tmp_path / "viewer.log"
    v = tr.launch_viewer(args=("--headless", "--dump-dir", str(dump), "--size", "32x32",
                               "--stats"), log=str(log))
    try:
        attach_or_skip(tr, log)
        outside = sorted(tmp_path.iterdir())
        for i, name in enumerate(names):
            slot = alloc_slots(tr, name, heatmap_spec(2, 3 + i, "cpu"))[0]
            slot.payload.fill_(0.5)
            tr.publish(name, slot, meta(0, vmin=0.0, vmax=1.0))
            assert viewer_output(v, log, lambda name=name: tr.claimed_slots(name) == (0,))
        # The viewer writes the views in their order, thus the files of the last one come last.
        assert viewer_output(v, dump, lambda: dumped(dump, names[-1], 1))
        files = [dump_file(name, ext) for name in names for ext in (".json", ".rgba")]
        assert sorted(p.name for p in dump.iterdir()) == sorted(files)
        assert sorted(tmp_path.iterdir()) == outside
        for i, name in enumerate(names):
            info, _ = dumped(dump, name, 1)
            assert (info["width"], info["height"]) == (3 + i, 2)
            assert info["file"] == dump_file(name, ".rgba")
    finally:
        end_processes(v)


@contextmanager
def _hold_cuda_writer(stream, posix_exe):
    """Release the real stream when the pending snapshot checks finish."""
    import ctypes

    class WriterHold(ctypes.Structure):
        _fields_ = [("release_fd", ctypes.c_int), ("timeout_ms", ctypes.c_int),
                    ("released", ctypes.c_int)]

    module = Path(posix_exe).resolve().with_name("libcaliper_live_writer_hold.so")
    host_function = ctypes.CFUNCTYPE(None, ctypes.c_void_p)
    callback = host_function(("wait_for_release", ctypes.CDLL(str(module))))
    launch = ctypes.CDLL("libcuda.so.1").cuLaunchHostFunc
    launch.argtypes = (ctypes.c_void_p, host_function, ctypes.POINTER(WriterHold))
    read_fd, write_fd = os.pipe()
    with os.fdopen(read_fd, "rb"), os.fdopen(write_fd, "wb") as release:
        hold = WriterHold(read_fd, 10_000)  # The compiled helper limits the hold to 10 s.
        result = launch(stream.cuda_stream, callback, ctypes.byref(hold))
        assert result == 0
        try:
            yield release.close
        finally:
            release.close()
            stream.synchronize()  # Keep the callback, pipe and state alive until the stream drains.
            assert hold.released, "CUDA writer stalled before the test released the stream"


@pytest.fixture
def cuda_device():
    if not has_cuda_slots:
        pytest.skip("CUDA shared slots require Linux")
    dev = torch.device("cuda", torch.cuda.current_device()) if torch.cuda.is_available() else None
    if dev is None or not live.SessionTransport._supports_stream(dev):
        if os.environ.get("CALIPER_REQUIRE_GPU") == "1":
            pytest.fail("a CUDA device with both pageable access attributes is required")
        pytest.skip("no supported CUDA device")
    return dev


@pytest.fixture
def cuda_session(root, cuda_device):
    import caliper
    t = caliper.session()
    try:
        yield t
    finally:
        caliper.close()


@pytest.fixture
def demand(cuda_session):
    """Starts the demand of a reader that polls only when it gets a command.

    The session has its own `attached` again before cuda_session closes it. The test's monkeypatch ends only after
    that close, and it would put the method of the closed native client back until Python exits.
    """
    with pytest.MonkeyPatch.context() as patch:
        yield lambda: patch.setattr(cuda_session, "attached", lambda: True)


@pytest.fixture
def posix_exe():
    exe = os.environ.get("CALIPER_TEST_LIVE_POSIX_EXE")
    if not exe:
        if os.environ.get("CALIPER_REQUIRE_GPU") == "1":
            pytest.fail("set CALIPER_TEST_LIVE_POSIX_EXE to caliper_live_posix_tests")
        pytest.skip("caliper_live_posix_tests is unavailable")
    return exe


@pytest.fixture
def cpu_reader(cuda_session, posix_exe):
    proc = subprocess.Popen([posix_exe, "--read-session", live.data_root(), cuda_session.session],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    fd = proc.stdout.fileno()
    pending = bytearray()

    def receive(size=None):
        """One line, or ``size`` bytes, from the reader. A reader that exited ends the wait with EOFError."""
        while True:
            end = pending.find(b"\n") + 1 if size is None else (size if len(pending) >= size else -1)
            if end > 0 or end == size == 0:
                data = bytes(pending[:end])
                del pending[:end]
                return data
            select.select([fd], [], [])
            chunk = os.read(fd, 1 << 16)
            if not chunk:
                raise EOFError("the session reader closed its output")
            pending.extend(chunk)

    try:
        assert receive() == b"ready\n"

        def read(name):
            proc.stdin.write(name.encode() + b"\n")
            proc.stdin.flush()
            line = receive()
            if line == b"pending\n":
                return None
            seq, slot, n, aux, stats, dims, classes, total, copied = map(int, line.split())
            values = [np.frombuffer(receive(size), dtype=np.float32) for size in (n, aux, stats)]
            return (seq, slot, dims, classes, total, copied), values

        yield read
    finally:
        try:
            proc.communicate()
            assert proc.returncode == 0
        finally:
            end_processes(proc)
            proc.stdout.close()


@contextmanager
def cuda_reader(exe, token, device):
    proc = subprocess.Popen([exe, "--read-cuda", live.data_root(), token, str(device.index)],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)

    def request(command=None):
        if command is not None:
            proc.stdin.write(command.encode() + b"\n")
        select.select([proc.stdout], [], [])   # an exited reader closes its output and ends the wait
        return proc.stdout.readline().decode().split()

    try:
        ready = request()
        if not ready and proc.wait() == 77 and os.environ.get("CALIPER_REQUIRE_GPU") != "1":
            pytest.skip("POSIX test binary lacks the CUDA kernel")
        assert ready == ["ready", str(proc.pid), str(device.index)]
        yield proc.pid, request
        proc.stdin.close()
        assert proc.wait() == 0
    finally:
        end_processes(proc)
        proc.stdin.close()
        proc.stdout.close()


def _second_reader(exe, token):
    """Open a CPU reader of ``token`` in another process. True when the script admits it."""
    proc = subprocess.Popen([exe, "--read-session", live.data_root(), token], stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        out, err = proc.communicate(b"\n")
    finally:
        end_processes(proc)
    if proc.returncode == 0:
        assert out == b"ready\n"
        return True
    assert proc.returncode == 1 and b"another viewer has it" in err, err
    return False


def _mapping(pid, base):
    """The device, the inode, the size, the access and the offset of the mapping at ``base``."""
    for line in Path(f"/proc/{pid}/maps").read_text().splitlines():
        extent, mode, offset, dev, ino, *_ = line.split()
        start, end = (int(v, 16) for v in extent.split("-"))
        if start == base:
            return dev, ino, end - start, mode, int(offset, 16)
    pytest.fail("no mapping starts at the slot base")


def _mapped_slot(pid, base, info):
    # Both processes map the same inode from its first byte.
    assert info["mapping"][2:] == (info["segment_bytes"], "rw-s", 0)
    assert _mapping(pid, base) == info["mapping"]


def _publish_points(t, device, rows, value):
    import caliper

    # Independent references from the inputs, including padding and axis bounds.
    xy = np.arange(rows * 2, dtype=np.float32).reshape(rows, 2) + value
    labels = np.arange(rows, dtype=np.float32)[::-1].copy() - value
    payload = np.pad(xy, ((0, 0), (0, 1)))
    bounds = np.stack((payload.min(0), payload.max(0)), axis=1)
    stats = np.array([labels.min(), labels.max(), *bounds.flat], dtype=np.float32)
    old = t.segment("points")
    before = old.published()[1] if old else 0
    assert caliper.points(torch.tensor(xy, device=device), torch.tensor(labels, device=device), rate=0)
    seg = t.segment("points")
    wait_for_publication()
    assert seg.published()[1] > (before if seg is old else 0)
    idx, seq = seg.published()
    assert seg.slot_meta(idx)["seq"] == seq
    info = seg.info()
    info["mapping"] = _mapping(os.getpid(), info["host_ptr"])  # the test can run in another process
    slot = caliper._ROUTES.session().ring._views["points"].slots[idx]
    for tensor, key in ((slot.payload, "slot_offsets"), (slot.aux, "aux_offsets"), (slot.stats, "stats_offsets")):
        assert tensor.device == device
        assert tensor.data_ptr() == info["host_ptr"] + info[key][idx]
    return info, idx, seq, (payload, labels, stats)


def _hold(reader, frame):
    pid, request = reader
    info, idx, published, arrays = frame
    state, *fields = request("points")
    assert state == "held"
    key, seq, slot, context, base, size, *regions = map(int, fields)
    assert (seq, slot) == (published, idx)
    assert context and size == info["segment_bytes"]
    _mapped_slot(pid, base, info)
    offsets = ("slot_offsets", "aux_offsets", "stats_offsets")
    assert regions == [x for k, a in zip(offsets, arrays) for x in (base + info[k][slot], a.nbytes)]
    return (key, seq), arrays


def _finish(reader, expected):
    _, request = reader
    key, seq, *digests = map(int, request("finish"))
    identity, arrays = expected
    assert (key, seq) == identity
    assert len(digests) == 2 * len(arrays)
    for array, cpu, gpu in zip(arrays, digests[::2], digests[1::2]):
        # FNV-1a 64-bit over every byte in order, independently of either reader.
        h = 14695981039346656037
        for b in array.tobytes():
            h = ((h ^ b) * 1099511628211) % (1 << 64)
        assert cpu == h == gpu


@pytest.mark.gpu(device="cuda")
def test_cuda_reader_claims_and_replacement(cuda_session, cuda_device, posix_exe, demand):
    import caliper

    t = cuda_session
    # The fixture polls only when it gets a command. Demand that does not
    # depend on that timing keeps every publish below.
    demand()
    with cuda_reader(posix_exe, t.session, cuda_device) as reader:
        reader_pid, request = reader
        first = _hold(reader, _publish_points(t, cuda_device, 4, 1))
        old = t.segment("points")
        a, _ = old.published()
        assert old.claims() == (a, -1)
        assert request("points") == ["pending"]
        next_frame = _publish_points(t, cuda_device, 4, 11)
        # Reject the provisional claim after the handoff. Moving the old
        # slot back to current would let a writer miss it between loads.
        assert request(f"after {next_frame[2]} points") == ["pending"]
        assert old.claims() == (-1, a)
        second = _hold(reader, next_frame)
        b, _ = old.published()
        assert b != a and old.claims() == (b, a)
        # Both reads stay pending. Only the third slot is free for the writer.
        skipped = _publish_points(t, cuda_device, 4, 21)
        assert skipped[1] not in (a, b) and old.claims() == (b, a)
        assert request("points") == ["pending"]
        _finish(reader, first)
        assert old.claims() == (b, -1)
        latest = _publish_points(t, cuda_device, 4, 31)
        assert latest[1] == a
        third = _hold(reader, latest)
        assert old.claims() == (a, b)
        _finish(reader, second)
        assert old.claims() == (a, -1)

        old_base = old.info()["host_ptr"]
        old_file = _mapping(os.getpid(), old_base)[:2]
        replacement = _hold(reader, _publish_points(t, cuda_device, 5, 41))
        assert replacement[0][0] != third[0][0]
        assert old.claims() == (a, -1)
        _finish(reader, third)
        assert old.claims() == (-1, -1)
        assert not any(tuple(line.split()[3:5]) == old_file
                       for line in Path(f"/proc/{reader_pid}/maps").read_text().splitlines())
        current = t.segment("points")
        claimed = (current.published()[0], -1)
        assert current.claims() == claimed
        assert request("detach") == ["detached"] and not t._client.attached()
        # The pending read keeps its claim and the connection after its source
        # goes. No reader of this or another process is admitted, and the
        # session list names the holder.
        assert request("attach") == ["refused"]
        assert not _second_reader(posix_exe, t.session)
        [entry] = [s for s in live.list_sessions() if s["session"] == t.session]
        assert entry["viewer_pid"] == reader_pid
        assert current.claims() == claimed
        _finish(reader, replacement)
        assert current.claims() == (-1, -1)
        assert _second_reader(posix_exe, t.session)
        assert request("attach") == ["attached"]
        assert request("alive") == ["1"]
        assert caliper.series(torch.tensor(1., device=cuda_device), name="history", rate=0)
        assert request("history") == ["pending"]
        assert t.segment("history").claims() == (-1, -1)


@pytest.mark.gpu(device="cuda")
def test_a_graph_capture_stays_whole_while_the_publisher_asks_for_a_copy(
        cuda_session, cuda_device, demand, cuda_capture, held_question):
    import caliper
    demand()
    during = held_question("caliper.publish")
    assert caliper.points(torch.arange(8.0, device=cuda_device).reshape(4, 2), rate=0)
    cuda_capture(during)
    wait_for_publication()
    assert cuda_session.segment("points").published()[1] == 1


def _cuda_producer(pipe, ordinal):
    import caliper

    torch.cuda.set_device(ordinal)
    t = caliper.session(auto_launch=False)
    t.attached = lambda: True  # the reader polls only on a command
    pipe.send(t.session)
    pipe.recv()
    pipe.send(_publish_points(t, torch.device("cuda", ordinal), 4, 51))
    pipe.recv()  # wait for SIGKILL with the reader event pending


@pytest.mark.gpu(device="cuda")
def test_cuda_reader_survives_producer_death(root, cuda_device, posix_exe):
    import multiprocessing

    ctx = multiprocessing.get_context("spawn")
    parent, child = ctx.Pipe()
    producer = ctx.Process(target=_cuda_producer, args=(child, cuda_device.index))
    producer.start()
    child.close()
    try:
        token = await_message(parent, producer)
        with cuda_reader(posix_exe, token, cuda_device) as reader:
            _, request = reader
            parent.send("publish")
            frame = await_message(parent, producer)
            held = _hold(reader, frame)
            producer.kill()
            producer.join()
            assert producer.exitcode == -signal.SIGKILL
            assert request("alive") == ["0"]
            assert live.list_sessions() == []
            assert session_files(root) == []
            with live.SessionTransport.open(session=token) as replacement:
                slots = alloc_slots(replacement, "points", heatmap_spec(4, 4, "cpu"))
                slots[0].payload.fill_(7)
                replacement.publish("points", slots[0], meta(0))
                new = replacement.segment("points")
                assert request("points") == ["pending"]
                _finish(reader, held)
                assert new.claims() == (-1, -1)
    finally:
        end_processes(producer)
        parent.close()


def _start_cpu_reader(session, cpu_reader, demand, name):
    # The reader sends a heartbeat only on a command. Check receipt even if the reply was delayed.
    assert cpu_reader(name) is None
    assert session.stats()["viewer_heartbeat_age_s"] is not None
    demand()


@pytest.mark.gpu(device="cuda")
def test_cuda_snapshot_waits_for_writer_stream_and_cpu_claim(cuda_session, cuda_device, cpu_reader, demand, posix_exe):
    from concurrent.futures import ThreadPoolExecutor

    import caliper
    t = cuda_session
    _start_cpu_reader(t, cpu_reader, demand, "points")
    x = torch.arange(8, dtype=torch.float32, device=cuda_device).reshape(4, 2)
    labels = torch.arange(4, dtype=torch.float32, device="cpu")
    ring = caliper._ROUTES.session().ring
    stream = torch.cuda.Stream(device=cuda_device)
    stream.wait_stream(torch.cuda.current_stream(cuda_device))

    def submit():
        # Warm the add, upload and slot writes on this worker and stream.
        # A first kernel launch or allocation can synchronize.
        with torch.cuda.stream(stream):
            assert caliper.points(x + 0, labels, rate=0)
        seg = t.segment("points")
        wait_for_publication()
        assert seg.published()[1] == 1
        first, original = cpu_reader("points")
        assert first[0] == 1

        with torch.cuda.stream(stream), _hold_cuda_writer(stream, posix_exe) as release:
            with _ring.LOCK:
                assert caliper.points(x + 10, labels, rate=0)
                labels.fill_(99)
                idx, _, work = ring._views["points"].pending[-1]
                slot = ring._views["points"].slots[idx]
                info = seg.info()
                assert work.stream == stream and not work.event.query()
                assert idx != first[1]
                for alias, offsets in ((slot.payload, "slot_offsets"), (slot.aux, "aux_offsets"),
                                       (slot.stats, "stats_offsets")):
                    assert alias.device == cuda_device
                    assert alias.data_ptr() == info["host_ptr"] + info[offsets][idx]
                ring.poll()
            assert seg.published()[1] == 1
            visible, data = cpu_reader("points")
            assert visible == first
            for actual, expected in zip(data, original):
                assert actual.tobytes() == expected.tobytes()
            assert not work.event.query()
            release()
            wait_for_publication()
            assert seg.published() == (idx, 2)
            assert work.event.query()

    with ThreadPoolExecutor(max_workers=1) as worker:
        worker.submit(submit).result()
    (seq, idx, dims, classes, total, copied), (payload, aux, stats) = cpu_reader("points")
    assert (seq, dims, classes, total, copied) == (2, 2, 0, 0, 0)
    assert t.segment("points").claims()[0] == idx
    # read_session releases the previous claim before it reads the next command.
    assert cpu_reader("absent") is None
    assert t.claimed_slots("points") == (idx,)
    np.testing.assert_array_equal(payload.reshape(4, 3), [[10, 11, 0], [12, 13, 0], [14, 15, 0], [16, 17, 0]])
    np.testing.assert_array_equal(aux, [0, 1, 2, 3])
    np.testing.assert_array_equal(stats, [0, 3, 10, 16, 11, 17, 0, 0])

    assert caliper.series(x[1, 0], name="cuda-series", rate=0)
    series = t.segment("cuda-series")
    assert series.slot_count == 1 and series.published() == (0, 1)
    assert series.slot_meta(0)["series_total"] == 1
    np.testing.assert_array_equal(host_floats(series, "slot_offsets", 0, 1), [2])


@pytest.mark.gpu(device="cuda")
def test_cuda_close_keeps_the_last_frame_for_the_reader(cuda_session, cuda_device, demand, cpu_reader):
    import caliper
    demand()
    x = torch.full((4, 4), 3.0, device=cuda_device)
    assert caliper.show(x, name="last", rate=0)
    flush_all()
    assert cuda_session.segment("last").published()[1] == 1
    client = cuda_session._client
    seen = {}

    class ReadAtClose:
        """The reader takes its first look at the instant before the native close."""

        def __getattr__(self, name):
            return getattr(client, name)

        def close(self):
            seen["frame"] = cpu_reader("last")
            client.close()

    cuda_session._client = ReadAtClose()
    cuda_session.close()
    assert seen["frame"] is not None
    (seq, *_), (payload, _, _) = seen["frame"]
    assert seq == 1
    np.testing.assert_array_equal(payload, np.full(16, 3.0, dtype=np.float32))


@pytest.mark.gpu(device="cuda")
def test_cuda_close_in_a_fork_child_leaves_the_session(cuda_session, cuda_device, demand, cpu_reader):
    import caliper
    from caliper import _ring
    demand()
    x = torch.full((4, 4), 5.0, device=cuda_device)
    assert caliper.show(x, name="kept", rate=0)
    flush_all()
    # The child owns the module lock that its parent thread holds at the fork.
    with _ring.LOCK:
        pid = os.fork()
        if pid == 0:
            code = 1
            try:
                cuda_session.close()
                code = 0
            finally:
                os._exit(code)
    exited = None
    try:
        # Leave the child waitable until the parent reaps it below.
        exited = os.waitid(os.P_PID, pid, os.WEXITED | os.WNOWAIT)
    finally:
        if exited is None:
            end_processes(pid)
        _, status = os.waitpid(pid, 0)
    assert os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0
    assert not cuda_session.closed
    frame = cpu_reader("kept")
    assert frame is not None and frame[0][0] == 1


@pytest.mark.gpu(device="cuda")
def test_cuda_reentrant_flush_before_copy(cuda_session, cuda_device, demand):
    from torch.utils._python_dispatch import TorchDispatchMode

    import caliper
    demand()
    ring = caliper._ROUTES.session().ring
    x = torch.ones((4, 4), device=cuda_device)

    class FlushBeforeCopy(TorchDispatchMode):
        checked = False

        def __torch_dispatch__(self, func, types, args=(), kwargs=None):
            if not self.checked and func is torch.ops.aten.copy_.default:
                view = ring._views["tensor"]
                idx, _, work = view.pending[-1]
                assert caliper.flush(timeout=0) == 1
                assert cuda_session.segment("tensor").published() == (-1, 0)
                assert work.slot is view.slots[idx] and work.inputs[0] is x
                assert ring._pick("tensor", view) != idx
                self.checked = True
            return func(*args, **(kwargs or {}))

    with FlushBeforeCopy() as mode:
        assert caliper.show(x, rate=0)
    assert mode.checked
    seg = cuda_session.segment("tensor")
    wait_for_publication()
    assert seg.published()[1] == 1
    np.testing.assert_array_equal(host_floats(seg, "slot_offsets", seg.published()[0], x.numel()), 1)


@pytest.mark.gpu(device="cuda")
@pytest.mark.parametrize("action", ["replace", "close", "write_error", "record_error", "query_error"])
def test_cuda_snapshot_retirement(cuda_session, cuda_device, monkeypatch, demand, action, posix_exe):
    import weakref

    import caliper
    from caliper._convert import plan_show

    t = cuda_session
    ring = caliper._ROUTES.session().ring
    x = torch.ones((4, 4), device=cuda_device)
    stream = torch.cuda.Stream(device=cuda_device)
    stream.wait_stream(torch.cuda.current_stream(cuda_device))
    # Establish the layout before checking a delayed overwrite or retirement.
    with _ring.LOCK, torch.cuda.stream(stream):
        assert ring._take_stream("retire", cuda_device, time.perf_counter(), plan_show, (x, 0))
    old = t.segment("retire")
    wait_for_publication()
    assert old.published()[1] == 1

    def make(src, cm):
        plan = plan_show(src, cm)
        write = plan.write

        def write_then_check(slot):
            write(slot)
            if action == "write_error":
                raise RuntimeError("injected CUDA write error")

        plan.write = write_then_check
        return plan

    event_type = torch.cuda.Event

    class FaultEvent:
        def __init__(self):
            self.event = event_type()

        def record(self, stream):
            self.event.record(stream)
            if action == "record_error":
                raise RuntimeError("injected CUDA record error")

        def query(self):
            if action == "query_error":
                raise RuntimeError("injected CUDA query error")
            return self.event.query()

    retiring = action in ("replace", "close")
    with torch.cuda.stream(stream), _hold_cuda_writer(stream, posix_exe), _ring.LOCK:
        if action in ("record_error", "query_error"):
            monkeypatch.setattr(torch.cuda, "Event", FaultEvent)
        if action in ("write_error", "record_error"):
            with pytest.raises(RuntimeError, match="injected CUDA"):
                ring._take_stream("retire", cuda_device, time.perf_counter(), make, (x, 0))
        else:
            assert ring._take_stream("retire", cuda_device, time.perf_counter(), make, (x, 0))
        view = ring._views["retire"]
        idx, _, work = view.pending[-1]
        alias = weakref.ref(view.slots[idx].payload)
        del view
        assert work.stream == stream
        if action == "replace":
            assert ring.take("retire", plan_show(torch.zeros(2, 2), 0), time.perf_counter())
            assert t.segment("retire") is not old
        if action == "close":
            t.close()
            assert "retire" not in ring.views()
        if retiring:
            assert old.info()["table_index"] == -1
            assert not work.event.query()
        else:
            demand()
            assert caliper.flush(timeout=0) == 1
            assert work.failed and ring.poll() == 1
            assert ring._pick("retire", ring._views["retire"]) != idx
        assert alias() is not None and not work.done and work.inputs[0] is x
        assert old.published()[1] == 1
    wait_for_publication()
    assert work.done and work not in caliper._ROUTES.publisher()._stream
    assert old.published()[1] == 1
    if retiring:
        assert alias() is None
    if action == "replace":
        assert t.segment("retire").published()[1] == 1


@pytest.mark.gpu(device="cuda")
def test_cuda_allocation_rollback(cuda_session, cuda_device, monkeypatch):
    import caliper
    from caliper._convert import plan_show

    t = cuda_session
    with pytest.raises(ValueError, match="supported device"):
        t._client.add_view("refused", _ring.KIND_HEATMAP, "float32", [2, 2],
                           _stream_device=(int(caliper._device.of(cuda_device).kind), torch.cuda.device_count()))
    assert t.segment("refused") is None
    alloc = t.alloc

    def fail_stats(name, spec, slot, role, shape, dtype):
        if role == _ring.ROLE_STATS:
            raise RuntimeError("injected slot allocation error")
        return alloc(name, spec, slot, role, shape, dtype)

    monkeypatch.setattr(t, "alloc", fail_stats)
    with _ring.LOCK, pytest.raises(RuntimeError, match="injected slot allocation error"):
        ring = caliper._ROUTES.session().ring
        ring._take_stream("rollback", cuda_device, time.perf_counter(), plan_show,
                        (torch.zeros((2, 2), device=cuda_device), 0))
    assert t.segment("rollback") is None
    assert json.loads(Path(t.session_file).read_text())["views"] == []
    assert "rollback" not in ring.views()


@pytest.mark.gpu(device="cuda")
@pytest.mark.parametrize("netio", ["0", "1"])
def test_cuda_local_and_network_observe_one_source(cuda_session, cuda_device, monkeypatch, demand, netio):
    import caliper
    from caliper import _dataview as dv, _wire as w
    from net_helpers import views_entry
    from test_net import Client, run

    t = cuda_session
    monkeypatch.setenv("CALIPER_NETIO", netio)
    x = torch.arange(42, dtype=torch.float32, device=cuda_device).reshape(3, 7, 2)
    lab = torch.arange(7, dtype=torch.float32, device=cuda_device)
    reads = {"source": 0, "labels": 0}

    def source():
        reads["source"] += 1
        return x

    def labels():
        reads["labels"] += 1
        return lab

    def update_once():
        before = reads.copy()
        ok = caliper.update("offered")
        assert reads["source"] - before["source"] == 1
        assert reads["labels"] - before["labels"] <= 1     # a route reads them for its snapshot only
        return ok

    async def go(server):
        async with Client(server) as c:
            await views_entry(c, "offered")
            await c.subscribe(1, "offered", {"index": {"batch": 2}}, pump=update_once)
            frame = await c.expect(w.Snapshot, pump=update_once, pred=lambda m: m.sub == 1)
            np.testing.assert_array_equal(frame.data.array().reshape(7, 2), np.arange(28, 42).reshape(7, 2))
            np.testing.assert_array_equal(frame.aux.array().reshape(-1), np.arange(7))
            wait_for_publication()
            assert t.segment("offered").published()[1]
            seg = t.segment("offered")
            idx, _ = seg.published()
            np.testing.assert_array_equal(host_floats(seg, "slot_offsets", idx, 21).reshape(7, 3)[:, :2],
                                          np.arange(14).reshape(7, 2))
            # The network remains live when the local CUDA decision rejects the device.
            def refuse(actual):
                assert actual == cuda_device
                return False

            monkeypatch.setattr(t, "_supports_stream", refuse)
            wait_for_publication()
            assert not caliper._ROUTES.session().ring.has_pending()
            before = seg.published()
            x.add_(100)
            newer = await c.expect(w.Snapshot, pump=update_once,
                                   pred=lambda m: m.sub == 1 and m.data.array().ravel()[0] == 128)
            np.testing.assert_array_equal(newer.data.array().reshape(7, 2), np.arange(128, 142).reshape(7, 2))
            assert seg.published() == before

    # An idle route does not materialize or validate labels.
    foreign = next((i for i in range(torch.cuda.device_count()) if i != cuda_device.index), None)
    bad_device = torch.device("cuda", foreign) if foreign is not None else torch.device("meta")
    bad = torch.empty(7, device=bad_device)
    assert not caliper.points(x[0], bad, name="guard", dims=("point",), rate=0)
    demand()
    with pytest.raises(ValueError, match="labels on"):
        caliper.points(x[0], bad, name="guard", dims=("point",), rate=0)
    server = caliper.serve(port=0)
    try:
        assert (type(server).__name__ == "NativeServer") == (netio == "1")
        caliper.offer("offered", source, kind="points", dims=("batch", "point"),
                      data_view={"index": {"batch": 0}}, labels=labels, rate=0)
        assert reads == {"source": 1, "labels": 0}
        run(go(server))
    finally:
        server.close()
        dv.REGISTRY.clear()


@pytest.mark.gpu(device="cuda")
def test_cuda_slots_do_not_need_the_network_module(cuda_session, cuda_device, cpu_reader, demand, monkeypatch):
    import caliper

    # The live client has its own driver query. Thus the local route works without caliper._netio.
    monkeypatch.setitem(sys.modules, "caliper._netio", None)
    _start_cpu_reader(cuda_session, cpu_reader, demand, "tensor")
    x = torch.arange(6, dtype=torch.float32, device=cuda_device).reshape(2, 3)
    assert caliper.show(x, rate=0)
    seg = cuda_session.segment("tensor")
    assert seg is not None
    wait_for_publication()
    assert seg.published()[1] == 1
    (seq, *_), (payload, _, _) = cpu_reader("tensor")
    assert seq == 1
    np.testing.assert_array_equal(payload, np.arange(6, dtype=np.float32))


@pytest.mark.gpu(device="cuda")
def test_cuda_session_publishes_finite_ranges(cuda_device, demand, cpu_reader):
    import caliper

    # Only the session route tracks CUDA stream completion before a reader can claim the slot.
    demand()
    x = torch.tensor([[math.nan, -10], [20, 7]], device=cuda_device)
    assert caliper.show(x, "whole", rate=0)
    assert caliper.show(x, "zoom", rate=0, dims=("row", "col"), data_view={"index": {"row": [1, 2]}})
    # Five planes leave one empty cell in a 2 by 3 mosaic. Infinity cannot replace a finite end.
    empty = torch.full_like(x, math.inf)
    planes = torch.stack([x, x, x, x, empty])
    assert caliper.show(planes, "mosaic", rate=0)
    assert caliper.show(empty, "empty", rate=0)
    z = torch.tensor([[math.nan, math.inf], [1.0, 2.0], [3.0, 5.0]], device=cuda_device)
    assert caliper.points(z, torch.tensor([4.0, -math.inf, 6.0], device=cuda_device), name="points", rate=0)
    flush_all()

    for name in ("whole", "zoom", "mosaic"):
        _, (payload, _, stats) = cpu_reader(name)
        np.testing.assert_array_equal(stats[:2], [-10, 20])
        if name == "zoom":
            np.testing.assert_array_equal(payload, [20, 7])
    _, (_, _, stats) = cpu_reader("empty")
    assert np.isnan(stats[:2]).all()
    _, (_, _, stats) = cpu_reader("points")
    np.testing.assert_array_equal(stats, [4, 6, 1, 3, 2, 5, 0, 0])


@pytest.mark.gpu(device="cuda")
def test_cuda_points_classes_fit_the_slot_metadata(cuda_session, cuda_device, cpu_reader, demand):
    import caliper

    _start_cpu_reader(cuda_session, cpu_reader, demand, "points")
    z = torch.zeros((1, 2), dtype=torch.float32, device=cuda_device)
    labels = torch.zeros(1, dtype=torch.float32, device=cuda_device)
    # A CUDA snapshot publishes after the call returns. Thus the call itself must refuse the value.
    with pytest.raises(ValueError, match="classes"):
        caliper.points(z, labels, classes=2**31, rate=0)
    assert cuda_session.segment("points") is None
    assert caliper.points(z, labels, classes=2**31 - 1, rate=0)
    seg = cuda_session.segment("points")
    wait_for_publication()
    assert seg.published()[1] == 1
    assert seg.slot_meta(seg.published()[0])["label_count"] == 2**31 - 1
