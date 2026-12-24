"""Check which edit the pane shows after a review."""

import asyncio
from unittest.mock import AsyncMock, Mock

from caliper.agent._tool_result import report
from caliper.agent.caliper_api import ToolOutput


def test_denial_omits_unrelated_blueprint_changes():
    api = Mock(blueprint_text=AsyncMock())
    sink = Mock()
    out = ToolOutput(True, "Denied", {"response": {"error": "denied"}})
    result = asyncio.run(report(sink, api, Mock(), "edit", out, ("old", "test.toml"), True))

    assert result == "Denied"
    api.blueprint_text.assert_not_awaited()
    call_id, status, content = sink.finish.call_args.args
    assert (call_id, status) == ("edit", "completed")
    assert [part["type"] for part in content] == ["content"]
