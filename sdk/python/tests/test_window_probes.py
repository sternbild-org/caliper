"""A refused probe leaves no result or window state on an offscreen core."""

import pytest

import caliper


@pytest.mark.gpu
def test_offscreen_probe_records_nothing(offscreen256):
    core = caliper._native_core()
    with pytest.raises(RuntimeError, match="needs a window"):
        core.post_probe(0)
    assert core.probe_results(reset=True) == []
    assert core.occlusion_log() == []
