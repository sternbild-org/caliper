"""Check the extent of a snapshot after the caller reuses its arrays."""

import torch

from caliper import _wire
from caliper._scene_records import _Spec
from caliper._scene_snapshot import _snapshot
from caliper._scene_state import SceneState


def test_arrow_snapshot_keeps_the_origins_and_bounds_of_both_ends():
    state = SceneState("room", "3d", "+y", "m", None)
    origins = torch.tensor([[1.0, 2.0, 3.0]])
    vectors = torch.tensor([[-4.0, 5.0, 0.0]])
    spec = _Spec(_wire.PART_ARROWS, origins, None, None, 0, None, None, {},
                 first="origins", extra={"vectors": vectors})

    batch = _snapshot(state, "wind", spec, static=False)
    origins.zero_()
    vectors.zero_()

    assert batch.tensors["origins"].tolist() == [[1, 2, 3]]
    assert batch.tensors["vectors"].tolist() == [[-4, 5, 0]]
    assert batch.stats[1].tolist() == [-3, 1, 2, 7, 3, 3]
