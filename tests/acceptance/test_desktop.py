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


@pytest.mark.parametrize("platform,installed,modules", [
    ("linux", False, desktop.PROGRAM_MODULES),
    ("linux", True, desktop.PROGRAM_MODULES),
    ("darwin", False, ()),
])
def test_stock_probe_uses_the_interpreter_of_the_model(tmp_path, monkeypatch, platform, installed, modules):
    args = SimpleNamespace(app=tmp_path / "bin/caliper", python="test-python")
    model = tmp_path / "share/caliper/venv/bin/python"
    if installed:
        model.parent.mkdir(parents=True)
        model.touch()
    probes = []

    def probe(command, env, **options):
        probes.append((command, env.get("PYTHONPATH")))
        return CompletedProcess(command, 1, stderr="No module named 'caliper._netio'")

    monkeypatch.delenv("PYTHONPATH", raising=False)
    monkeypatch.setattr(desktop.sys, "platform", platform)
    monkeypatch.setattr(desktop.subprocess, "run", probe)
    with pytest.raises(RuntimeError, match="No module named 'caliper._netio'"):
        desktop.check_stock_gpu(args, RuntimeError)
    python, path = (model.resolve(), None) if installed else ("test-python", desktop.SDK)
    assert probes == [([python, desktop.__file__, *modules], path)]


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


def test_browser_log_gives_each_result_and_names_the_last_step(tmp_path, output):
    process, helper = output
    log = desktop.BrowserLog(helper, tmp_path / "browser.log")
    process.write('[step] open the page\n{"run": 1}\n[step] wait for the cover\n'
                  'Error: http://127.0.0.1/?token=private\n{"run": 2}\n')
    process.close()
    log.reader.join()
    assert [log.next_result(RuntimeError), log.next_result(RuntimeError)] == [{"run": 1}, {"run": 2}]
    assert log.seen["last step"] == "[step] wait for the cover"
    assert "private" not in log.path.read_text() + str(log.seen)
    with pytest.raises(RuntimeError, match="ended without a result"):
        log.next_result(RuntimeError)


@pytest.mark.parametrize("log", ["", "[renderer] unknown"])
def test_wrong_or_missing_renderer_fails_the_suite(log):
    with pytest.raises(RuntimeError, match="Expected"):
        desktop.check_renderer(log, RuntimeError)
