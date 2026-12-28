"""Scene records for the caller and the network thread."""
from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any


@dataclass(eq=False)
class Batch:
    """One SCENE_UPDATE: a snapshot of one primitive of one entity, or a
    camera (no arrays). ``tensors`` holds the wire arrays in host memory
    (pinned for a device source, written by queued copies, which end with
    ``events``); ``stats`` the device-computed pieces of the stats array
    ([values (2,) or None, bounds (2 * D,) or None, D], or [range (2,), None, 0]
    for a depth image, or None); ``cast`` the numpy dtypes some arrays take on
    the host once copied. The network thread reads them once ``ready()`` and
    fills ``arrays``."""
    scene: str
    path: str
    part: str
    seq: int
    stamp_ns: int
    static: bool
    params: dict
    tensors: dict
    stats: list | None
    axes: list | None = None
    events: tuple = ()
    nbytes: int = 0
    cast: dict = field(default_factory=dict)
    arrays: dict | None = None            # name -> numpy, once finished (network thread)
    refused: bool = False                 # finished and found invalid: never sent
    step: int | None = None               # the run's step at the call (the step of a piece form's RESOURCE)
    packed: Any = None                    # the piece form's resources, packed once (caliper._scene_pieces)
    by_pass: bool = False                 # the output of a program, which a pass gives (NetRing.sending)

    def ready(self) -> bool:
        return all(e.query() for e in self.events)

    def publish(self, step: int | None, seq: int, by_pass: bool) -> None:
        """The caller thread sets ``step``, ``seq`` and ``by_pass`` under the scene lock."""
        self.step = step
        self.seq = seq
        self.by_pass = by_pass

    def refuse(self) -> None:
        """The network thread sets ``refused`` to True."""
        self.refused = True

    def complete(self, arrays: dict, stats: list | None = None) -> None:
        """The network thread sets ``params["stats"]`` if supplied, then sets ``arrays``."""
        if stats is not None:
            self.params["stats"] = stats
        self.arrays = arrays

    def replace_image(self, pixels: Any, form: str) -> None:
        """The network thread replaces ``arrays`` and ``params`` for the decoded image."""
        self.arrays = {"pixels": pixels}
        self.params = {k: v for k, v in self.params.items() if k != "format"}
        self.params["form"] = form

    def keep_packed(self, packed: tuple) -> None:
        """The network thread sets ``packed`` for reuse across links."""
        self.packed = packed


@dataclass(eq=False)
class Transform:
    """One entity transform: ``matrix`` is the 4 x 4 matrix stored
    column-major, (16,) f32 in host memory (pinned and written by a queued
    copy, which ends with ``events``, when it was composed on a device);
    ``values`` the numpy copy once finished."""
    scene: str
    path: str
    seq: int
    stamp_ns: int
    static: bool
    matrix: Any
    events: tuple = ()
    values: Any = None

    def ready(self) -> bool:
        return all(e.query() for e in self.events)

    def complete(self, values: Any) -> None:
        """The network thread sets ``values`` from the completed matrix."""
        self.values = values


@dataclass(eq=False)
class Classes:
    """A scene's class table: ``classes`` are {id, label, color}, ascending."""
    scene: str
    seq: int
    stamp_ns: int
    static: bool
    classes: list

    def ready(self) -> bool:
        return True


@dataclass(eq=False)
class Clear:
    """A clear of entity ``path``, its subtree too with ``recursive``."""
    scene: str
    seq: int
    stamp_ns: int
    path: str
    recursive: bool
    static: bool

    def ready(self) -> bool:
        return True

    def reaches(self, path: str) -> bool:
        if path == self.path:
            return True
        return self.recursive and (self.path == "" or path.startswith(self.path + "/"))

    def removes(self, path: str, static: bool) -> bool:
        """Whether this clear removes a part at ``path``: static parts only when
        the clear is static too."""
        return self.reaches(path) and (self.static or not static)


@dataclass(eq=False)
class _Spec:
    """A checked primitive call: what the snapshot needs, all host metadata.
    ``positions`` is the first array of the part (``first`` names it on the
    wire); ``extra`` the part's other arrays."""
    part: str
    positions: Any
    colors: Any
    values: Any
    cmap: int
    vmin: Any
    vmax: Any
    params: dict
    extra: dict = field(default_factory=dict)
    first: str = "positions"
    per_item: bool = False                # lines: colours per strip or per edge
    half_sizes: Any = None                # boxes
    corners: Any = None                   # 2-D boxes given as corners
    encoded: bytes | None = None          # an encoded image
    depth: bool = False
    segmentation: bool = False
