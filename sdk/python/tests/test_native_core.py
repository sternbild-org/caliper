"""Both texture readbacks return independent arrays that survive shutdown."""

import numpy as np
import pytest
import torch

import caliper


@pytest.mark.gpu
def test_readback_lifetime_and_texture_requirement(offscreen256):
    core = caliper._native_core()
    image = torch.arange(8 * 12 * 4).to(torch.uint8).reshape(8, 12, 4)
    caliper.show(image, name="rgba")
    embedded = core.view_readback("rgba")
    live = core.live_view_readback("rgba")

    caliper.series(1.0, "curve")
    with pytest.raises(RuntimeError, match="view has no texture"):
        core.live_view_readback("curve")
    caliper.close()
    assert core.closed
    assert not np.shares_memory(embedded, live)
    np.testing.assert_array_equal(embedded, image.numpy())
    np.testing.assert_array_equal(live, image.numpy())
