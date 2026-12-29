"""Check a piece update while another command holds the workspace files."""
from io import StringIO
from unittest.mock import Mock, call

from programmable_graphics.driver import Run


def test_piece_update_follows_the_holder_without_its_private_result(tmp_path):
    mcp = Mock()
    mcp.call.side_effect = [
        {"isError": True, "content": [{"text": '{"error":{"code":"command.busy","job":6}}'}]},
        {"structuredContent": {"version": 1}},
    ]
    mcp.body.side_effect = [
        {"lost": False, "cursor": 9, "session": "fixture-session", "events": [{"state": "started"}]},
        {"lost": False, "cursor": 10, "session": "fixture-session", "events": [{"state": "done"}]},
    ]
    run = Run(Mock(mcp=mcp), tmp_path / "approvals", StringIO())
    piece = {"piece": {"name": "grid"}}
    assert run.call("piece_update", piece) == {"version": 1}
    assert mcp.method_calls == [
        call.call("piece_update", piece),
        call.body("events_wait", {"snapshot": True, "job": 6}),
        call.body("events_wait", {"cursor": 9, "session": "fixture-session", "job": 6, "follow": True}),
        call.call("piece_update", piece),
    ]
