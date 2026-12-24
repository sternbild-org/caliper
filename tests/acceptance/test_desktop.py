"""Check GPU skips, renderer reports and the log of a process without a display or a model."""
import os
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
    assert "Caliper API on" in log.api_line
    assert "Caliper API on" not in log.path.read_text() + "".join(log.lines)


@pytest.fixture
def output():
    """The two ends of the output of a process that still runs."""
    read, write = os.pipe()
    with os.fdopen(write, "w", buffering=1) as process, os.fdopen(read) as stdout:
        yield process, SimpleNamespace(stdout=stdout)


def test_log_wait_returns_when_a_later_line_arrives(tmp_path, output):
    process, app = output
    log = desktop.AppLog(app, tmp_path)

    def shown():
        # The reader gets the line only while the wait gives up the lock.
        if not log.lines:
            process.write("[ui] done\n")
        return log.lines

    assert log.wait_for("the last step", shown, RuntimeError) == ["[ui] done"]
    process.close()
    log.reader.join()


@pytest.mark.parametrize("line,ends,reason", [("[ui] stopped: no control", False, "no control"),
                                              ("link /?token=private", True, "the output ended")])
def test_log_wait_ends_with_the_ui_script_or_the_output(tmp_path, output, line, ends, reason):
    process, app = output
    log = desktop.AppLog(app, tmp_path)
    process.write(line + "\n")
    if ends:
        process.close()
    with pytest.raises(RuntimeError, match=f"the last step: .*{reason}; last lines of app.log") as failure:
        log.wait_for_line("the last step", RuntimeError)
    assert "private" not in str(failure.value)
    process.close()
    log.reader.join()


@pytest.mark.parametrize("log", ["", "[renderer] unknown"])
def test_wrong_or_missing_renderer_fails_the_suite(log):
    with pytest.raises(RuntimeError, match="Expected"):
        desktop.check_renderer(log, RuntimeError)
