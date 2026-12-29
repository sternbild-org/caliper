"""Scene registry, admission and retained records."""
from __future__ import annotations

import math
import threading
import time

from . import _wire
from ._scene_records import Batch, Classes, Clear, Transform

DEFAULT_RATE_HZ = 60.0
SCENES: dict[str, "SceneState"] = {}     # name -> SceneState; _lock guards this mapping, and
                                         # each SceneState.lock guards its retained state
_lock = threading.Lock()


class SceneState:
    """State of one scene.

    The caller holds the lock for admission, then releases it for the snapshot.
    The caller takes the lock again to assign the sequence number and publish.
    The network thread takes the same lock to copy retained references at join.
    Tensor work and the conversion of host arrays stay outside the lock.
    """

    def __init__(self, name: str, space: str, up: str, units: str, rate, view_camera=None):
        self.lock = threading.Lock()
        self.name = name
        self.space = space
        self.dims = 3 if space == _wire.SPACE_3D else 2
        self.up = up
        self.units = units
        self.rate = rate
        self.view_camera = view_camera
        self.interval = _interval(rate if rate is not None else DEFAULT_RATE_HZ)
        self.version = 0                  # grows when up, units, rate or view_camera change
        self.seq = 0                      # the scene's message counter
        self.static: dict = {}            # (path, part) -> Batch, the retained static batches
        self.cameras: dict = {}           # path -> Batch of the camera part, retained
        self.transforms: dict = {}        # path -> Transform, retained
        self.classes: Classes | None = None
        self.kinds: dict = {}             # path -> the parts it holds (a camera excludes primitives)
        self.last: dict = {}              # (path, part) -> (perf_counter, step) of its last snapshot
        self.batches: set = set()         # (path, part) logged so far
        self.entities: set = {""}         # the root, the paths logged so far and their ancestors
        self.counters: dict = {}

    def info(self) -> dict:
        out = {"space": self.space, "up": self.up, "units": self.units}
        if self.view_camera is not None:
            out["view_camera"] = self.view_camera
        return out

    def count(self, key: str) -> None:
        self.counters[key] = self.counters.get(key, 0) + 1

    def next_seq(self) -> int:
        self.seq += 1
        return self.seq

    def under_camera(self, path: str) -> bool:
        """Whether a proper ancestor of ``path`` holds a camera: its children
        live in the camera's 2-D pixel space."""
        if not self.cameras or not path:
            return False
        segs = path.split("/")
        return any("/".join(segs[:k]) in self.cameras for k in range(1, len(segs)))

    def dims_at(self, path: str) -> int:
        return 2 if self.dims == 2 or self.under_camera(path) else 3

    def admit(self, path: str, part: str) -> None:
        """Count a new entity part against the scene's limits."""
        key = (path, part)
        if key not in self.batches:
            if len(self.batches) >= _wire.MAX_BATCHES:
                raise ValueError(f"{len(self.batches) + 1} batches, more than {_wire.MAX_BATCHES} in scene "
                                 f"{self.name!r}")
            self._admit_entity(path)
            self.batches.add(key)
        self.kinds.setdefault(path, set()).add(part)

    def _admit_entity(self, path: str) -> None:
        """Count `path` and its ancestors, as the entity tree of the app does. A clear gives no entity back."""
        if path in self.entities:
            return
        segs = path.split("/")
        entities = self.entities.union("/".join(segs[:k]) for k in range(1, len(segs) + 1))
        if len(entities) > _wire.MAX_ENTITIES:
            raise ValueError(f"{len(entities)} entities with the root and each ancestor, more than "
                             f"{_wire.MAX_ENTITIES} in scene {self.name!r}")
        self.entities = entities

    def apply_clear(self, c: Clear) -> None:
        """A clear removes what the producer keeps of the entities it reaches:
        stamped parts always, static ones only when the clear is static."""
        for key in [k for k, b in self.static.items() if c.removes(k[0], True)]:
            del self.static[key]
        for path in [p for p, b in self.cameras.items() if c.removes(p, b.static)]:
            del self.cameras[path]
        for path in [p for p, t in self.transforms.items() if c.removes(p, t.static)]:
            del self.transforms[path]
        for path in [p for p in self.kinds if c.reaches(p)]:
            parts = self.kinds[path]
            keep = {part for part in parts if (path, part) in self.static or
                    (part == _wire.PART_CAMERA and path in self.cameras)}
            if keep:
                self.kinds[path] = keep
            else:
                del self.kinds[path]
        for key in [k for k in self.batches if c.reaches(k[0]) and k not in self.static and
                    not (k[1] == _wire.PART_CAMERA and k[0] in self.cameras)]:
            self.batches.discard(key)

    def retain_transform(self, path, static, m, events) -> Transform:
        self._admit_entity(path)
        tr = Transform(self.name, path, self.next_seq(), time.monotonic_ns(), static, m, events)
        self.transforms[path] = tr
        return tr

    def retain_camera(self, path, static, params) -> Batch:
        self.admit(path, _wire.PART_CAMERA)
        b = Batch(self.name, path, _wire.PART_CAMERA, self.next_seq(), time.monotonic_ns(), static,
                  params, {}, None, arrays={})
        self.cameras[path] = b
        return b

    def retain_classes(self, static, classes) -> Classes:
        k = Classes(self.name, self.next_seq(), time.monotonic_ns(), static, classes)
        self.classes = k
        return k

    def retain_batch(self, batch: Batch) -> None:
        # A clear can run while the caller copies tensors outside the lock.
        key = (batch.path, batch.part)
        self.batches.add(key)
        self.kinds.setdefault(batch.path, set()).add(batch.part)
        self.static[key] = batch

    def take_interval(self, key, iv, now, step) -> bool:
        last, last_step = self.last.get(key, (-math.inf, None))
        # The step that ends in a hold takes one snapshot at any rate, as the views do (NetRing.open_pass).
        if now - last < (self.interval if iv is None else iv) and not (_holds_next() and step != last_step):
            self.count("rate_limited")
            return False
        self.last[key] = (now, step)
        return True


def _interval(rate) -> float:
    if isinstance(rate, bool) or not isinstance(rate, (int, float)):
        raise TypeError(f"rate must be a number of snapshots per second or None, got {rate!r}")
    rate = float(rate)
    if not rate >= 0 or math.isinf(rate):
        raise ValueError(f"rate must be a finite number >= 0, got {rate!r}")
    return 1.0 / rate if rate > 0 else 0.0


def _holds_next() -> bool:
    from ._net_ring import _run_controls
    return _run_controls().holds_next()


def _state_for(name, space, up, units, rate, vc) -> SceneState:
    with _lock:
        st = SCENES.get(name)
        if st is None:
            st = SCENES[name] = SceneState(name, space, up, units, rate, vc)
        else:
            if st.space != space:
                raise ValueError(f"scene {name!r} is {st.space}; a scene keeps its space")
            new_vc = st.view_camera if vc is None else vc
            with st.lock:
                if (st.up, st.units, st.rate, st.view_camera) != (up, units, rate, new_vc):
                    st.up, st.units, st.rate, st.view_camera = up, units, rate, new_vc
                    st.interval = _interval(rate if rate is not None else DEFAULT_RATE_HZ)
                    st.version += 1
    return st


def forget(name: str) -> None:
    """caliper.remove(name): drop the scene and what it retains. A later call
    on its Scene object makes it again, empty, as a view call makes its view."""
    with _lock:
        st = SCENES.pop(name, None)
    if st is not None:
        with st.lock:
            st.static, st.last, st.batches, st.entities = {}, {}, set(), {""}
            st.cameras, st.transforms, st.classes, st.kinds = {}, {}, None, {}


def _live(st: SceneState) -> None:
    """A call on a scene that caliper.remove dropped makes it again."""
    if SCENES.get(st.name) is not st:
        with _lock:
            if SCENES.setdefault(st.name, st) is not st:
                raise ValueError(f"scene {st.name!r} was removed and made again; log to the "
                                 "Scene object that caliper.scene returns now")
