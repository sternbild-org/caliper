"""An offscreen canvas has a size and scale but no window event loop."""

import pytest

import caliper


@pytest.mark.gpu
def test_offscreen_attachment_and_window_guards(offscreen256):
    core = caliper._native_core()
    assert core.offscreen and not core.has_window
    assert (core.width, core.height, core.content_scale) == (256, 256, 1.0)
    assert core.window_number == -1
    with pytest.raises(RuntimeError, match="already attached"):
        core.open_offscreen(320, 240)
    with pytest.raises(RuntimeError, match="needs a window"):
        core.run_event_loop()
    assert (core.width, core.height) == (256, 256)
