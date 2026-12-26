"""Check canvas selection on the main thread without a native window or a GPU."""

from types import SimpleNamespace
from unittest.mock import Mock

import pytest

import caliper
from caliper import _inproc


def test_desktop_refusal_leaves_the_core_free_for_offscreen(monkeypatch, tmp_path):
    core = Mock(spec_set=["open_offscreen", "close"])
    native = SimpleNamespace(
        require_desktop_session=Mock(side_effect=RuntimeError("No desktop session")),
        Core=Mock(return_value=core),
    )
    monkeypatch.setattr(caliper, "_native", native, raising=False)

    with pytest.raises(RuntimeError, match="desktop session"):
        _inproc.Window(data_dir=str(tmp_path))
    native.Core.assert_not_called()

    with _inproc.Window(offscreen=True, sync=True, data_dir=str(tmp_path)):
        core.open_offscreen.assert_called_once()
    native.require_desktop_session.assert_called_once()
    core.close.assert_called_once()
