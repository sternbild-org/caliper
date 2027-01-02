"""Activation patch recovery over Backend batched ``hook_resid_pre`` sweeps."""
from __future__ import annotations

from typing import TypedDict

import torch

from ._publish import PATCH_GRID, _publication_scope

# Each cell needs a full prompt in the batch. Bound the activation storage per forward pass.
PATCH_BATCH_SIZE = 32


class SweepMeasurements(TypedDict):
    """Values that a caller can read without the device tensor."""

    clean_metric: float
    corrupted_metric: float
    normalizer: float
    recovery: list[list[float]]
    layers: int
    positions: int


class SweepResult(SweepMeasurements):
    """The backend also supplies the tensor for publication."""

    grid: torch.Tensor


def patch_sweep(backend, interventions, *, clean_prompt: str, corrupted_prompt: str, metric: dict, guard=None) -> dict:
    """Patch each ``hook_resid_pre`` cell in batches and publish ``patch.grid``."""
    if type(metric) is not dict or set(metric) != {"positive_token", "negative_token"}:
        raise ValueError("metric requires two distinct vocabulary token IDs")
    with _publication_scope(backend.model):
        res = backend.patch_sweep(
            clean_prompt,
            corrupted_prompt,
            positive_token=metric["positive_token"],
            negative_token=metric["negative_token"],
            batch_size=PATCH_BATCH_SIZE,
            guard=guard,
        )
        from . import publish
        publish(PATCH_GRID, res["grid"].to(backend.device))
        reply = {key: res[key] for key in SweepMeasurements.__annotations__}
        reply["binding"] = "live:" + PATCH_GRID
        return reply
