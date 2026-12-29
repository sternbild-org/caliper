"""Check stock launch events and exit diagnostics without a window or a model."""

from concurrent.futures import Future
from io import StringIO
from unittest.mock import Mock, call

import numpy as np
import pytest

from agent_instrument import Session
from finished_stock import Fail, before_app_exit, check_digit_trace, stock_app_log, wait_stock_run


def test_stock_run_waits_for_attachment_after_the_runner_connects(tmp_path):
    run = dict(id="mnist", managed=True, state="running", attached=False)
    session = Mock(cursor=0, event_session=None)
    session.runs.side_effect = [
        {}, {"mnist": run}, {"mnist": dict(run, attached=True)},
    ]
    session.call.side_effect = [
        {"cursor": 1, "session": "fixture-session", "events": [{"change": "runner", "state": "running"}]},
        {"cursor": 2, "session": "fixture-session", "events": [{"change": "attach", "attached": True}]},
    ]
    assert wait_stock_run(session, tmp_path) == dict(run, attached=True)
    assert session.call.call_args_list == [
        call("events_wait", {"kinds": ["run"]}),
        call("events_wait", {"cursor": 1, "session": "fixture-session", "kinds": ["run"]}),
    ]


@pytest.mark.parametrize("state,code", [("exited", 0), ("failed", 1)])
def test_stock_exit_takes_precedence_over_a_stale_attachment(tmp_path, state, code):
    run = dict(id="mnist", managed=True, state=state, attached=True, exit_code=code)
    session = Mock()
    session.runs.return_value = {"mnist": run}
    (tmp_path / "mnist").mkdir()
    (tmp_path / "mnist/output.log").write_text("stream ?token=private\nno checkpoint")
    with pytest.raises(Fail) as failure:
        wait_stock_run(session, tmp_path)
    message = str(failure.value)
    assert f"{state} before start (exit {code})" in message
    assert "no checkpoint" in message and "private" not in message
    session.call.assert_not_called()


def test_stock_exit_event_reports_the_runner_error_before_attachment(tmp_path):
    run = dict(id="mnist", managed=True, state="starting", attached=False)
    session = Mock(cursor=0, event_session=None)
    session.runs.side_effect = [
        {"mnist": run},
        {"mnist": dict(run, state="failed", exit_code=1, error="missing script")},
    ]
    session.call.return_value = {
        "cursor": 1, "session": "fixture-session", "events": [{"change": "runner", "state": "failed"}],
    }
    with pytest.raises(Fail, match=r"failed before start \(exit 1\): missing script"):
        wait_stock_run(session, tmp_path)
    session.call.assert_called_once_with("events_wait", {"kinds": ["run"]})


def test_stock_app_exit_reports_stderr_before_the_workspace_opens(tmp_path):
    app = Mock(stderr=StringIO("renderer unavailable\n"))
    app.wait.return_value = 1
    opened, done = Future(), Future()
    log = tmp_path / "app.log"
    done.set_result(stock_app_log(app, log, opened))
    with pytest.raises(Fail, match=r"exited \(1\) before start\nrenderer unavailable"):
        before_app_exit(opened, done, log)


def test_stock_setup_failure_stops_the_wait_while_the_app_is_open(tmp_path):
    app = Mock(stderr=StringIO("[ui] stopped: setup failed: Python unavailable\n"))
    with pytest.raises(Fail, match="setup failed: Python unavailable"):
        stock_app_log(app, tmp_path / "app.log", Future())
    app.wait.assert_not_called()


def test_spatial_pass_ends_when_the_held_model_changes():
    from finished_stock import wait_spatial_measurements

    session = Session(Mock(last_answer=None), None, None, None)
    session.call = Mock(side_effect=[
        {"states": []}, {"attached": True, "state": "paused", "step": 1},
        {"cursor": 1, "session": "fixture-session", "events": [{"kind": "run"}]},
        {"states": []}, {"attached": True, "state": "running", "step": 2},
    ])
    with pytest.raises(Fail, match="lost the held model"):
        wait_spatial_measurements(session, 1)
    assert session.cursor == 1


def test_digit_trace_permits_the_step_of_each_pause():
    trace = np.array(sorted({0, 1, *range(2, 401, 2), 17, 29}), dtype=np.float64)
    check_digit_trace(trace, (17, 29))
    with pytest.raises(Fail, match=r"missing \[\], extra \[17\.0\]"):
        check_digit_trace(trace, (29,))
    with pytest.raises(Fail, match=r"missing \[2\], extra \[\]"):
        check_digit_trace(np.delete(trace, 2), (17, 29))
