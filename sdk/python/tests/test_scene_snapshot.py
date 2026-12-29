"""Check the extent of a snapshot after the caller reuses its arrays."""

import math

import pytest
import torch
from conftest import DEVICES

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


NAN, INF = math.nan, math.inf


@pytest.mark.parametrize("device", DEVICES)
def test_ranges_of_a_batch_cover_the_finite_values(device):
    state = SceneState("room", "3d", "+y", "m", None)
    positions = torch.tensor([[1.0, INF, NAN], [NAN, 2.0, NAN], [3.0, -INF, INF], [-4.0, 5.0, -INF]], device=device)
    values = torch.tensor([NAN, 4.0, -INF, 6.0], device=device)
    spec = _Spec(_wire.PART_POINTS, positions, None, values, 0, None, None, {}, first="positions")

    batch = _snapshot(state, "cloud", spec, static=False)

    for event in batch.events:
        event.synchronize()
    assert batch.stats[0].tolist() == [4, 6]
    assert batch.stats[1].tolist()[:4] == [-4, 3, 2, 5]
    assert batch.stats[1][4:].isnan().all()              # no finite z


@pytest.mark.parametrize("device", DEVICES)
@pytest.mark.parametrize("depths, ends", [([[0.0, 2.0], [NAN, 6.0]], [1, 3]), ([[0.0, INF], [NAN, 0.0]], None)])
def test_range_of_a_depth_image_covers_the_finite_depths(device, depths, ends):
    state = SceneState("room", "3d", "+y", "m", None)
    pixels = torch.tensor(depths, device=device)
    spec = _Spec(_wire.PART_IMAGE, None, None, None, 0, None, None, {"scale": 0.5}, extra={"pixels": pixels}, depth=True)

    batch = _snapshot(state, "camera/depth", spec, static=False)

    for event in batch.events:
        event.synchronize()
    if ends is None:
        assert not batch.stats[0].isfinite().any()
    else:
        assert batch.stats[0].tolist() == ends
