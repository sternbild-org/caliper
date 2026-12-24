"""Check GPU skips and renderer reports without a display or a model."""
from io import StringIO
from subprocess import CompletedProcess
from types import SimpleNamespace

import pytest

from platforms import desktop


def test_host_device_reports_no_supported_gpu(monkeypatch):
    from caliper.examples import mnist

    monkeypatch.setattr(mnist, "resolve_device", lambda name: SimpleNamespace(type="cpu"))
    with pytest.raises(desktop.NoGpu, match="no GPU supported by a Caliper device adapter"):
        desktop.model_device()


def test_broken_interpreter_fails_the_suite(monkeypatch):
    result = CompletedProcess([], 1, stderr="Missing model dependency")
    monkeypatch.setattr(desktop.subprocess, "run", lambda *args, **kwargs: result)
    with pytest.raises(RuntimeError, match="Missing model dependency"):
        desktop.check_gpu("python", {}, RuntimeError)


@pytest.mark.parametrize("platform,renderer", [("linux", "vulkan"), ("darwin", "metal")])
def test_api_file_already_exists_when_driver_checks_renderer(tmp_path, monkeypatch, platform, renderer):
    monkeypatch.setattr(desktop.sys, "platform", platform)
    api = tmp_path / "data/api.json"
    api.parent.mkdir()
    api.touch()
    app = SimpleNamespace(stdout=StringIO(f"[renderer] {renderer}\n[api] Caliper API on loopback\n[ui] stopped: no control\n"))
    log = desktop.AppLog(app, tmp_path)
    log.reader.join()
    assert log.wait_for_api(RuntimeError) == api
    assert log.ui_stopped == "[ui] stopped: no control"


@pytest.mark.parametrize("log", ["", "[renderer] unknown"])
def test_wrong_or_missing_renderer_fails_the_suite(log):
    with pytest.raises(RuntimeError, match="Expected"):
        desktop.check_renderer(log, RuntimeError)
