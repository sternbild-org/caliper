"""The periodic owner takes over the synchronous canvas and its claims."""

import pytest
import torch

import caliper


@pytest.mark.gpu
def test_periodic_start_keeps_the_current_payload(offscreen256):
    core = caliper._native_core()
    caliper.points(torch.tensor([[0.0, 1.0], [1.0, 0.0]]), name="sync", rate=0)
    claimed = core.reading_slots("sync")
    assert claimed and not core.rendering
    core.start_render_thread()
    assert core.rendering
    core.frame()
    assert core.reading_slots("sync") == claimed
    with pytest.raises(RuntimeError, match="already running"):
        core.start_render_thread()
    assert core.render_stats()["errors"] == 0
