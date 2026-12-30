"""Check the public server arguments and propagation of a refusal."""

from unittest.mock import Mock

import pytest

from caliper import _net, _server_calls


def test_listener_keeps_the_control_choice(monkeypatch):
    start = Mock()
    monkeypatch.setattr(_net, "serve", start)
    assert _server_calls.serve() is start.return_value
    start.assert_called_once_with(0, control=True)
    _server_calls.serve(0, control=False)
    start.assert_called_with(0, control=False)


def test_connection_refusal_reaches_the_caller(monkeypatch):
    refusal = ValueError("refused")
    connect = Mock(side_effect=refusal)
    monkeypatch.setattr(_net, "connect", connect)
    with pytest.raises(ValueError) as caught:
        _server_calls.connect()
    assert caught.value is refusal
    connect.assert_called_once_with(None)


def test_notebook_call_passes_the_selected_view_and_height(monkeypatch):
    pytest.importorskip("anywidget")
    from caliper import _widget

    display = Mock()
    source = object()
    monkeypatch.setattr(_widget, "_stream_url", lambda: source)
    monkeypatch.setattr(_widget, "CaliperWidget", display)
    assert _server_calls.widget("loss", "series", height=240) is display.return_value
    display.assert_called_once_with(src=source, view="loss", kind="series", height=240)
