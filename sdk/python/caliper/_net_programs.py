"""The wire path of GPU programs in the script (``design/gpu-programs.md``, Wire Path).

A viewer that announced the capability ``programs`` sends PROGRAM to install, replace or remove
one program. This module checks the message, gives it to the facade ``caliper._programs`` and
answers with PROGRAM_STATE, the status item of each program. The script announces ``programs``
and ``interventions`` only while a ``caliper.watch(model, optimizer)`` is on (:func:`enable`), and
each open connection learns a change in a new session list.

THREADS. A PROGRAM arrives on the server's thread (the asyncio loop of the Python sender, the pump
thread of the native sender). The checks run there, and the install or the removal runs in order
on one daemon thread, ``caliper.programs``, so that a compile never holds the network. The answers
go back through the controls port's queue (``ControlsPort.post``) and leave on the server's
thread. The training thread never waits on this module.

STATE. The thread also looks at the facade's status every ``1 / PROGRAM_STATE_RATE_HZ`` seconds
while a program is installed. It sends an unrequested PROGRAM_STATE to each attached viewer with
``programs`` when a state changed, and at that rate while a program runs. When no viewer with
``programs`` stays connected for ``LINGER_S`` seconds, it removes every program, because nobody
can see their outputs and the app sends each program again when it attaches.

FAILURE STAYS LOCAL. A facade that cannot load the runtime, or raises for any reason, makes a
refused status item with the code ``program.unavailable``; nothing here raises into the server.

LIMIT. A script has places for ``MAX_PROGRAMS`` programs, and a refused program also takes one. The
status list has no item for one more, thus its PROGRAM gets the error ``limit``. A removed program
keeps its place until its output is clear. When the training thread clears it, a program that needs
the place waits here, and its answer comes after that.
"""
from __future__ import annotations

import hashlib
import queue
import threading
import time
import weakref

from . import _device, _wire
from ._codes_gen import PROGRAM_UNAVAILABLE
from ._limits_gen import PY_PROGRAMS_LINGER_S as LINGER_S
from ._programs_types import _ProgramsFull

__all__ = ["enable", "disable", "enabled", "capabilities", "renewed", "ProgramsPort", "LINGER_S"]

UNAVAILABLE = PROGRAM_UNAVAILABLE
_PERIOD_S = 1.0 / _wire.PROGRAM_STATE_RATE_HZ

CAPS = frozenset((_wire.CAP_INTERVENTIONS, _wire.CAP_PROGRAMS, _wire.CAP_RESOURCES))   # what a watch turns on

_lock = threading.Lock()           # one order for a change of _watches at every server
_watches = 0                       # the watch(model, optimizer) calls that are on
_ports: "weakref.WeakSet[ProgramsPort]" = weakref.WeakSet()


def _register(controls) -> None:
    """Publish the port after attachment because readers need the server and its producer."""
    with _lock:
        _ports.add(controls.programs)
        controls.server._programs_changed()


def _tell_servers() -> None:
    for port in list(_ports):
        port.controls.server._programs_changed()


def enable() -> None:
    """A ``caliper.watch(model, optimizer)`` started: announce ``programs`` and
    ``interventions`` to each peer, also to those with an open connection."""
    global _watches
    with _lock:
        _watches += 1
        if _watches == 1:
            _tell_servers()


def disable() -> None:
    """A ``caliper.watch(model, optimizer)`` ended; the last one stops the announcement."""
    global _watches
    with _lock:
        if _watches == 0:
            return
        _watches -= 1
        if _watches == 0:
            _tell_servers()


def enabled() -> bool:
    """Whether the script announces ``programs`` and ``interventions``."""
    return _watches > 0


def capabilities() -> list:
    """The capabilities of this module that a producer announces now."""
    return sorted(CAPS) if enabled() else []


def renewed(announced) -> list:
    """The capabilities ``announced`` before, with the present state of those of this module."""
    return sorted([c for c in announced if c not in CAPS] + capabilities())


def _facade():
    from . import _programs
    return _programs


def _refused(program_id: str, kind: str, code: str, message: str, sha256: str = "") -> dict:
    return {"id": program_id, "kind": kind, "state": "refused", "every": None,
            "every_min": None, "last_pass_ms": None, "median_pass_ms": None, "last_cost_ms": None, "step_ms": None,
            "overhead_share": None, "passes_per_s": None,
            "last_step": None, "runs": 0, "memory_bytes": 0, "memory_limit_bytes": 0,
            "error": {"code": code, "message": message[:_wire.TEXT_MAX], "line": 0,
                      "column": 0},
            "warning": None,
            "sha256": sha256}


def _step() -> int | None:
    try:
        from . import _controls
        n = int(_controls.CONTROLS.n)
    except Exception:
        return None
    return n if 0 <= n <= _wire._SAFE_INT else None


def _item_states(items: list) -> list:
    return [(x["id"], x["state"], (x.get("warning") or {}).get("code"),
             x.get("failed_passes"), x.get("last_failure")) for x in items]


class ProgramsPort:
    """The wire path of programs for one server, beside its controls port.

    Args:
        controls: The server's ``caliper._net_controls.ControlsPort``, whose queue and thread
            carry the answers.
    """

    def __init__(self, controls):
        self.controls = controls
        self._jobs: queue.Queue = queue.Queue()
        self._thread: threading.Thread | None = None
        self._local: dict = {}                    # id -> a status item refused here
        self._installed: set = set()              # ids given to the facade
        self._held: list = []                     # (link, message) that wait for a place, oldest first
        self._last_sent = None                    # the states of the last unrequested message
        self._next_tick = 0.0
        self._alone_since = None                  # no viewer with programs since then
        self.closed = False                       # close() ran; no new job starts the thread
        self.counters = {"programs_in": 0, "states_out": 0, "refused": 0}

    # -- the server's thread ------------------------------------------------------------
    def on_program(self, link, msg: _wire.Program) -> None:
        """A PROGRAM from ``link``: refuse it at once, or queue it for the program thread."""
        self.counters["programs_in"] += 1
        code, text = None, None
        if _wire.CAP_PROGRAMS not in link.caps or not enabled():
            code, text = _wire.ERR_UNSUPPORTED, ("a PROGRAM needs the capability programs in "
                                                 "HELLO and caliper.watch(model, optimizer)")
        elif not self.controls.may_control(link):
            code, text = _wire.ERR_FORBIDDEN, "this server does not allow control"
        elif msg.op == _wire.PROGRAM_SET and msg.piece is None and (
                hashlib.sha256(msg.wgsl.encode("utf-8")).hexdigest() != msg.sha256):
            code, text = _wire.ERR_BAD_REQUEST, "'sha256' is not the SHA-256 of 'wgsl'"
        if code is not None:
            self.counters["refused"] += 1
            link.queue(_wire.Error(code, text, in_reply_to=int(_wire.MsgType.PROGRAM),
                                   request_id=msg.request_id))
            return
        self._jobs.put((link, msg))
        self._start()

    def on_attach(self, link) -> None:
        """``link`` was attached: it learns which programs run, so that the app can remove the
        ones its blueprint no longer holds."""
        if _wire.CAP_PROGRAMS in link.caps and enabled():
            self._jobs.put((link, None))
            self._start()

    # -- the program thread -------------------------------------------------------------
    def _start(self) -> None:
        if not self.closed and (self._thread is None or not self._thread.is_alive()):
            self._thread = threading.Thread(target=self._run, name="caliper.programs",
                                            daemon=True)
            self._thread.start()

    def _run(self) -> None:
        while True:
            try:
                job = self._jobs.get(timeout=_PERIOD_S if self._installed or self._held else 5.0)
            except queue.Empty:
                job = None
            _device.permit_captures()                # the removal of a program unloads its kernel
            if job is None:
                self._take_held()
                if self._installed or self._local:
                    self._tick()
                continue
            link, msg = job
            if self.closed:                          # the installs that still wait compile nothing
                self._remove_all()
                return
            try:
                if msg is None:
                    self._answer(link, None)
                else:
                    self._take(link, msg)
            except Exception:                        # a bug: never into the server
                self.counters["refused"] += 1
            self._take_held()
            self._tick()

    def _take(self, link, msg: _wire.Program) -> None:
        """Apply one PROGRAM and answer it, or hold it until the place of a removed program is free."""
        ended = []
        if msg.op == _wire.PROGRAM_PARAMS:
            if any(held.id == msg.id for _, held in self._held):
                self._held.append((link, msg))       # the values follow the program that waits
                return
        else:                                        # it replaces what waits for the same id
            ended = [x for x in self._held if x[1].id == msg.id]
            self._held = [x for x in self._held if x[1].id != msg.id]
        try:
            self._apply(msg)
        except _ProgramsFull as full:
            if full.clearing:
                self._held.append((link, msg))
            else:
                self._refuse_over_limit(link, msg)
        else:
            self._answer(link, msg.request_id)
        for other, old in ended:
            self._answer(other, old.request_id)

    def _take_held(self) -> None:
        held, self._held = self._held, []
        for link, msg in held:
            try:
                self._take(link, msg)
            except Exception:                        # a bug: never into the server
                self.counters["refused"] += 1

    def _refuse_over_limit(self, link, msg: _wire.Program) -> None:
        self.counters["refused"] += 1
        error = _wire.Error(_wire.ERR_LIMIT, f"at most {_wire.MAX_PROGRAMS} programs installed",
                            in_reply_to=int(_wire.MsgType.PROGRAM), request_id=msg.request_id)
        self.controls.post(link, _wire.encode_frame(_wire.MsgType.ERROR, error.to_meta()), _wire.CAP_PROGRAMS)

    def _apply(self, msg: _wire.Program) -> None:
        self._local.pop(msg.id, None)
        if msg.op == _wire.PROGRAM_REMOVE:
            self._installed.discard(msg.id)
            try:
                _facade().remove(msg.id)
            except Exception:
                pass
            return
        if msg.op == _wire.PROGRAM_PARAMS:
            self._set_params(msg)
            return
        listed = [x["id"] for x in self.items()]
        if msg.id not in listed and len(listed) >= _wire.MAX_PROGRAMS:
            raise _ProgramsFull("the status list has no place", clearing=False)
        if msg.piece is not None:
            try:
                _facade().install_piece(msg.id, piece=msg.piece, manifest=msg.manifest, bind=msg.bind,
                                        params=msg.params, panel=msg.panel, segments=msg.segments,
                                        common=msg.common or "", derive=msg.derive or "", draw=msg.draw or "")
            except _ProgramsFull:
                self._installed.discard(msg.id)
                raise
            except Exception as e:
                self._installed.discard(msg.id)
                pin = str((msg.piece or {}).get("hash") or "").removeprefix("sha256:")
                if not _wire._sha256_hex(pin):
                    pin = ""
                self._local[msg.id] = _refused(msg.id, _wire.STATUS_PIECE, UNAVAILABLE,
                                               f"The script cannot run pieces: {e}", pin)
                return
            self._installed.add(msg.id)
            return
        decl = msg.declaration
        kind = _wire.STATUS_OPERATOR if decl.get("builtin") else decl["output"]["kind"]
        try:
            _facade().install(msg.id, decl, msg.wgsl, scene=msg.scene, sha256=msg.sha256)
        except _ProgramsFull:
            self._installed.discard(msg.id)
            raise
        except Exception as e:                       # NotImplementedError until the runtime is built
            self._installed.discard(msg.id)
            self._local[msg.id] = _refused(msg.id, kind, UNAVAILABLE,
                                           f"The script cannot run GPU programs: {e}",
                                           msg.sha256)
            return
        self._installed.add(msg.id)

    def _set_params(self, msg: _wire.Program) -> None:
        """A params op: new values for the uniform of an installed program, read at its next
        pass. The facade ignores an id that no program holds, as for a removal, and the answer then
        shows the programs without it."""
        try:
            _facade().set_params(msg.id, msg.params)
        except Exception:
            pass                                     # a bad name shows in the status, not here

    def items(self) -> list:
        """The status items to send: the facade's, then the ones refused here, at most
        ``MAX_PROGRAMS``, each valid on the wire."""
        try:
            items = [dict(x) for x in _facade().status()] if self._installed else []
        except Exception:
            items = []
        seen = {x.get("id") for x in items}
        items += [x for k, x in self._local.items() if k not in seen]
        out, ids = [], set()
        for x in items:
            x.pop("host", None)
            if _wire._status_item(x) and x["id"] not in ids and len(out) < _wire.MAX_PROGRAMS:
                ids.add(x["id"])
                out.append(x)
        return out

    def _state(self, request_id) -> tuple:
        items = self.items()
        step_ms = next((x["step_ms"] for x in items if x.get("step_ms") is not None), None)
        meta = _wire.ProgramState(items, request_id, _step(), step_ms).to_meta()
        return meta, items

    def _answer(self, link, request_id) -> None:
        meta, items = self._state(request_id)
        self.controls.post(link, _wire.encode_frame(_wire.MsgType.PROGRAM_STATE, meta),
                           _wire.CAP_PROGRAMS)
        self.counters["states_out"] += 1
        self._last_sent = _item_states(items)

    def _tick(self) -> None:
        """At most ``PROGRAM_STATE_RATE_HZ`` times a second: an unrequested PROGRAM_STATE on a
        change of a state or while a program runs, and the removal of every program once no
        viewer with ``programs`` stayed connected for ``LINGER_S``."""
        now = time.monotonic()
        if now < self._next_tick:
            return
        self._next_tick = now + _PERIOD_S
        if not self._watched():
            if self._alone_since is None:
                self._alone_since = now
            elif now - self._alone_since >= LINGER_S:
                self._remove_all()
            return
        self._alone_since = None
        meta, items = self._state(None)
        states = _item_states(items)
        if states != self._last_sent or any(x["state"] == "running" for x in items):
            self.controls.post(None, _wire.encode_frame(_wire.MsgType.PROGRAM_STATE, meta),
                               _wire.CAP_PROGRAMS)
            self.counters["states_out"] += 1
            self._last_sent = states

    def _watched(self) -> bool:
        for port in list(_ports):
            links = list(getattr(port.controls.server.producer, "links", ()))
            if any(_wire.CAP_PROGRAMS in ln.caps and not ln.closed for ln in links):
                return True
        return False

    def _remove_all(self) -> None:
        for pid in list(self._installed):
            try:
                _facade().remove(pid)
            except Exception:
                pass
        self._installed.clear()
        self._held.clear()
        self._local.clear()
        self._last_sent = None

    def close(self) -> None:
        """Remove the programs of this server and wait for the end of the program thread.

        The wait takes as long as the compile in progress. Python ends a daemon thread that comes
        back from such a call during the exit. That thread is then in a C++ destructor, and on Linux
        this ends the process with ``std::terminate``."""
        self.closed = True
        # _watched reads every registered port, and a caller can keep a closed server alive.
        with _lock:
            _ports.discard(self)
        if self._thread is not None:
            self._jobs.put((None, None))             # wakes the thread
            self._thread.join()
