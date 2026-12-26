"""Check the life of a tool call in the pane."""

from unittest.mock import Mock

from caliper.agent._pane_events import AcpSink


def test_a_repeated_start_and_cleanup_close_each_open_call_once():
    connection = Mock()
    pane = AcpSink(connection, "session")
    pane.tool_started("first", "read")
    pane.tool_started("first", "read")
    pane.finish("first", "completed")
    pane.tool_started("second", "edit")
    pane.fail_open_calls("Cancelled.")
    updates = [call.args[1]["update"] for call in connection.notify.call_args_list]
    assert [(update["toolCallId"], update["status"]) for update in updates] == [
        ("first", "pending"),
        ("first", "completed"),
        ("second", "pending"),
        ("second", "failed"),
    ]
