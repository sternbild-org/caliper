"""Check the close reason when a process receives a signal or exits."""

import signal
import sys
from unittest.mock import Mock, call

import pytest

import caliper
from caliper import _net, _process_end, _wire


@pytest.fixture
def producer(monkeypatch):
    server = object.__new__(_net.NetServer)
    server._end_reason = None
    server._end = Mock()
    monkeypatch.setattr(_net, "_producer", server)
    return server


def test_signal_preserves_cancellation_after_the_stack_unwinds(producer):
    with pytest.raises(SystemExit) as stopped:
        _process_end._terminate(signal.SIGTERM, None)
    assert stopped.value.code == 128 + signal.SIGTERM
    producer.close()
    producer._end.assert_called_once_with(_wire.BYE_CANCELLED)


def test_signal_during_a_drain_only_requests_an_abort(producer):
    producer._end_reason = _wire.BYE_NORMAL
    producer._request_abort = Mock()
    _process_end._terminate(signal.SIGTERM, None)
    producer._request_abort.assert_called_once_with()
    producer._end.assert_not_called()


def test_exit_sends_the_uncaught_error_before_abort(producer, monkeypatch):
    monkeypatch.setattr(sys, "last_exc", ValueError("bad input"), raising=False)
    monkeypatch.setattr(caliper, "close", producer.close)
    _process_end._exit()
    assert producer._end.call_args_list == [
        call(_wire.BYE_ERROR, "bad input"),
        call(_wire.BYE_SHUTDOWN, abort=True),
    ]
