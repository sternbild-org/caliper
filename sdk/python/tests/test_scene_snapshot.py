"""Check the extent of a snapshot after the caller reuses its arrays, and the items that the budget keeps."""

import json
from pathlib import Path

import pytest
import torch

from caliper import _wire
from caliper._scene_records import _Spec
from caliper._scene_snapshot import _snapshot
from caliper._scene_state import SceneState

BUDGET = json.loads((Path(__file__).resolve().parents[3] /
                     "tests/support/fixtures/wire_v3/v3_2/scene_budget.json").read_text())


@pytest.mark.parametrize("with_values", [False, True], ids=["colors", "values"])
@pytest.mark.parametrize("case", BUDGET, ids=lambda case: f"{case['part']}-{case['count']}")
def test_the_default_budget_keeps_the_items_of_the_wire_vectors(case, with_values):
    points, segments = case["part"] == "points", case["part"] == "segments"
    # Each array holds the number of its row.
    row = torch.arange(case["count"] * (2 if segments else 1))
    colors = torch.stack([row % 256, row // 256 % 256, row // 65536, torch.full_like(row, 255)], 1).to(torch.uint8)
    extra = {"radii": row + 1.0, "class_ids": row.to(torch.int32)} if points else \
        {} if segments else {"strip_lengths": [len(row)]}
    spec = _Spec(_wire.PART_POINTS if points else _wire.PART_LINES, row[:, None].expand(-1, 3).float(),
                 None if with_values else colors, row.float() if with_values else None, 0, None, None,
                 {} if points else {"mode": case["part"]}, extra=extra)
    batch = _snapshot(SceneState("room", "3d", "+y", "m", None), "cloud", spec, static=False)

    arrays = {name: torch.as_tensor(t).long() for name, t in batch.tensors.items()}
    kept = arrays["positions"][:, 0]
    items = kept[::2] // 2 if segments else kept
    assert torch.equal(items, torch.arange(case["size"]) * case["count"] // case["size"])
    assert torch.equal(arrays["positions"], kept[:, None].expand(-1, 3))
    last = 2 * case["last_item"] + 1 if segments else case["last_item"]
    assert batch.stats[1].tolist() == [0, last] * 3
    if segments:
        assert torch.equal(kept, torch.stack([2 * items, 2 * items + 1], 1).reshape(-1))
    if with_values:
        assert torch.equal(arrays["values"], kept)
        assert batch.stats[0].tolist() == [0, last]
    else:
        assert torch.equal(arrays["colors"] @ torch.tensor([1, 256, 65536, 0]), kept)
    if points:
        assert torch.equal(arrays["radii"], kept + 1) and torch.equal(arrays["class_ids"], kept)
    assert len(items) == case["size"] and batch.axes == case["axes"]
    assert items[::10_000].tolist() == case["each_10000th_item"]
    assert (items[-1], items.sum()) == (case["last_item"], case["sum_of_items"])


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
