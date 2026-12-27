"""Self-tests of the headless harness.

Run from the repository root with `python -m pytest tests/interface/headless`. Screenshots
go to `$CALIPER_HEADLESS_DIR/shots` (see README.md), never into the repository.
"""

from __future__ import annotations

import json
import shutil
import tempfile
from pathlib import Path

import nbformat
import pytest
from nbformat.v4 import new_code_cell, new_notebook

from tests.support.headless.browser import (
    HeadedBrowserRefused,
    launch,
    probe_webgpu,
    work_dir,
)
from tests.support.headless.notebook import (
    NotebookCellError,
    _alive,
    _children,
    notebook_session,
    run_notebook,
    screenshot_notebook,
)
from tests.support.headless.screenshot import png_difference, png_stats

HERE = Path(__file__).resolve().parents[2] / "support" / "headless"
SELFTEST = HERE / "mock_widget" / "selftest.ipynb"
CANVAS = ".mock-view canvas"  # inside the widget's open shadow root
RECEIVED = "() => Number(__caliperHarness.deepQueryAll('.mock-view')[0].dataset.received || 0)"
REPORTED = "() => Number(__caliperHarness.deepQueryAll('.mock-view')[0].dataset.reported || 0)"


@pytest.fixture(scope="session")
def shots() -> Path:
    path = work_dir() / "shots"
    path.mkdir(parents=True, exist_ok=True)
    return path


@pytest.fixture
def page_dir() -> Path:
    """A fresh folder for test pages and notebooks, inside the work directory."""
    path = Path(tempfile.mkdtemp(prefix="pages-", dir=work_dir()))
    yield path
    shutil.rmtree(path, ignore_errors=True)


def test_headed_browser_is_refused():
    with pytest.raises(HeadedBrowserRefused):
        with launch(headless=False):
            pass
    with pytest.raises(HeadedBrowserRefused):
        with launch(extra_args=["--headless=false"]):
            pass


@pytest.mark.parametrize("mode,software", [("metal", False), ("swiftshader", True)])
def test_probe_webgpu_finds_an_adapter(mode, software):
    result = probe_webgpu(mode)
    assert result["mode"] == mode
    assert result["adapter"] and result["device"], result
    assert result["software"] is software, result


def test_probe_webgpu_canvas2d_mode_hides_webgpu():
    result = probe_webgpu("canvas2d")
    assert result["has_gpu"] is False and result["adapter"] is False, result


def _write_notebook(path: Path, *sources: str) -> Path:
    nb = new_notebook(cells=[new_code_cell(s) for s in sources])
    nb.metadata["kernelspec"] = {"name": "python3", "display_name": "Python 3", "language": "python"}
    nbformat.write(nb, path)
    return path


def test_run_notebook_runs_a_trivial_notebook(page_dir):
    path = _write_notebook(page_dir / "trivial.ipynb", "x = 6 * 7", "print(x)")
    nb = run_notebook(path)
    assert nb.cells[1].outputs[0]["text"].strip() == "42"


def test_run_notebook_reports_the_failing_cell(page_dir):
    path = _write_notebook(page_dir / "failing.ipynb", "y = 1", "y / 0", "print('never')")
    with pytest.raises(NotebookCellError) as info:
        run_notebook(path)
    assert info.value.cell == 1 and info.value.ename == "ZeroDivisionError"
    assert "y / 0" in info.value.traceback


def test_notebook_session_fails_fast_and_cleans_up(page_dir):
    # The final cell cannot finish. The session must surface the preceding error.
    path = _write_notebook(page_dir / "failing.ipynb", "from threading import Event", "1 / 0", "Event().wait()")
    with pytest.raises(NotebookCellError) as info:
        with notebook_session(path, work=page_dir) as session:
            server = session.server
            kernels = _children(server.process.pid)
            session.wait(idle=True)
    assert info.value.cell == 1 and info.value.ename == "ZeroDivisionError"
    assert server.process.poll() is not None
    assert kernels and not any(_alive(k) for k in kernels)
    # After an error the session folder is kept for its server log.
    assert any(str(server.state) in note for note in info.value.__notes__)
    assert (server.state / "server.log").exists()


def test_screenshot_notebook_shows_the_widget(shots):
    result = screenshot_notebook(SELFTEST, shots / "selftest.png", nonblank=CANVAS, outputs=True,
                                 env={"MOCK_LOOP_SECONDS": "inf"})
    assert result.stats and all(s.nonblank() for s in result.stats), result.stats
    assert result.pngs[0].exists() and png_stats(result.pngs[0]).nonblank()
    widget_outputs = [p for p in result.pngs[1:] if "cell1" in p.name]
    assert widget_outputs and png_stats(widget_outputs[0]).nonblank()


def test_widget_stays_live_while_a_later_cell_runs(shots):
    with notebook_session(SELFTEST, env={"MOCK_LOOP_SECONDS": "inf"}) as session:
        session.wait("() => __caliperHarness.deepQueryAll('canvas')"
                     ".some(c => c.getRootNode() instanceof ShadowRoot)")
        session.wait(nonblank=CANVAS)
        # Cell 2 is the loop; take both shots while it is running.
        session.wait(lambda page: any(c["running"] and c["index"] == 2
                                      for c in session.state()["cells"]))
        first = session.page.locator(CANVAS).screenshot(path=str(shots / "live-a.png"))
        # The next received frame must update the live canvas.
        got = session.page.evaluate(RECEIVED)
        session.wait(f"() => ({RECEIVED})() > {got}")
        second = session.page.locator(CANVAS).screenshot(path=str(shots / "live-b.png"))
        assert session.state()["cells"][2]["running"], "the loop ended before the second shot"
        assert png_stats(first).nonblank() and png_stats(second).nonblank()
        assert png_difference(first, second) > 0.0
        session.screenshot(shots / "live-notebook.png")

        webgpu = session.probe_webgpu()
        csp = session.headers.get("content-security-policy", "")

        # The widget reports its count to the server once a second; the loop
        # stops once it has sent one, and the server closes before its report.
        session.wait(f"() => ({REPORTED})() > 0")
        (session.server.root / "stop-loop").write_text("")
        session.wait(idle=True)
        report = json.loads((session.server.root / "mock_stream_report.json").read_text())

    assert webgpu["adapter"] and webgpu["device"], webgpu
    # JupyterLab's only policy is frame-ancestors; it does not restrict sockets.
    assert "connect-src" not in csp and "default-src" not in csp, csp
    [connection] = report["connections"]
    # The socket to another loopback port carries the JupyterLab page's origin.
    assert connection["origin"] == session.server.url
    assert 0 < connection["received"] <= report["frames_generated"], report
    assert connection["webgpu"]["adapter"] is True
