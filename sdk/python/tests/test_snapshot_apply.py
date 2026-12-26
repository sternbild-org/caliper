"""Automatic ranges report absent statistics and retain separate fault counts."""

import pytest

import caliper


@pytest.mark.gpu
def test_missing_range_statistics_and_reset(offscreen256):
    from caliper import _native

    core = caliper._native_core()
    payload = _native.SharedBuffer(4)
    core.publish_live(
        "range", _native.KIND_HEATMAP, 0, payload, [1, 1], "float32",
        aux=None, aux_n=0, stats=None, stats_count=0, colormap=_native.CMAP_VIRIDIS,
        vmin=0.0, vmax=1.0, flags=_native.LIVE_APPLY_AUTO_VMIN | _native.LIVE_APPLY_AUTO_VMAX,
        series_total=0, points_dims=0, label_count=0, seq=1, stamp_ns=0,
    )
    counts = core.render_stats(reset=True)
    assert counts["stats_unreadable"] == counts["nonfinite_range"] == 1
    assert counts["drawn"] == 1
    after = core.render_stats()
    assert after["stats_unreadable"] == after["nonfinite_range"] == 0
