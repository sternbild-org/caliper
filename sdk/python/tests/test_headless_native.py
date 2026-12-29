"""Check canvas selection on the main thread without a native window or a GPU."""

import os
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

import pytest

import caliper
from caliper import _inproc, _net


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


def test_test_run_opens_no_core_in_the_app_data_folder_of_the_person(monkeypatch, tmp_path):
    native = SimpleNamespace(Core=Mock())
    monkeypatch.setattr(caliper, "_native", native, raising=False)
    monkeypatch.setenv("HOME", str(tmp_path))
    monkeypatch.setenv("APPDATA", str(tmp_path))
    monkeypatch.delenv("XDG_DATA_HOME", raising=False)
    folder = _net._platform.host().app_folder(str(tmp_path), os.environ, os.getcwd)
    monkeypatch.setenv("CALIPER_DATA_DIR", folder)
    with pytest.raises(_net.AppDataRefused, match="was given a data folder inside your app-data folder"):
        _inproc.Window(offscreen=True, sync=True)
    native.Core.assert_not_called()


def test_empty_data_folder_variable_gives_the_core_a_temporary_folder(monkeypatch, tmp_path):
    core = Mock(spec_set=["open_offscreen", "close"])
    native = SimpleNamespace(Core=Mock(return_value=core))
    monkeypatch.setattr(caliper, "_native", native, raising=False)
    monkeypatch.setattr(_inproc.tempfile, "tempdir", str(tmp_path))
    monkeypatch.setenv("CALIPER_DATA_DIR", "")
    with _inproc.Window(offscreen=True, sync=True):
        folder = Path(native.Core.call_args.args[0])
        assert folder.is_dir() and folder.parent == tmp_path
    assert not folder.exists()
