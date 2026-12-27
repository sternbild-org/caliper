"""A synchronous points snapshot holds its slot until the producer retires it."""

import pytest
import torch

import caliper


@pytest.mark.gpu
def test_retire_points_releases_the_current_slot(offscreen256):
    core = caliper._native_core()
    caliper.points(torch.tensor([[0.0, 1.0], [1.0, 0.0]]), name="claim", rate=0)
    slot = core.reading_slot("claim")
    assert slot >= 0
    assert core.reading_slots("claim") == [slot]
    assert core.render_stats(reset=True)["published"] == 1
    assert core.reading_slots("claim") == [slot]
    caliper.remove("claim")
    assert core.reading_slots("claim") == []
    assert core.reading_slot("claim") == -1
