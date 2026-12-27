"""The first periodic frame publishes a heartbeat without a producer."""

import pytest

import caliper


@pytest.mark.gpu
def test_heartbeat_publishes_on_an_empty_canvas(offscreen256):
    core = caliper._native_core()
    core.frame_stats(reset=True)
    core.start_render_thread(heartbeat=True)
    while not core.render_stats()["frames"]:
        core.frame()
    assert core.render_stats()["errors"] == 0
    # The heartbeat is the only host tensor on this canvas.
    assert core.frame_stats()["copy_bytes"] > 0
