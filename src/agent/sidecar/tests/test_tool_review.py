"""Check the lifetime of the app review decision."""

import asyncio
from unittest.mock import AsyncMock, Mock

from caliper.agent._tool_review import ToolReview
from caliper.agent.caliper_api import ToolOutput
from caliper.agent.tools import Command


def test_app_review_once_per_turn():
    api = Mock(call=AsyncMock(return_value=ToolOutput(True, "ok", {"destructive": True})))
    conn = Mock(request=AsyncMock())
    review = ToolReview(conn, api, Mock(), Mock())
    command = Command("test.remove", "", {}, {}, True, True, False)

    async def run():
        await review.run_tool(command, {}, "first", "group1", Mock())
        await review.run_tool(command, {}, "second", "group1", Mock())
        review.reset()
        await review.run_tool(command, {}, "third", "group2", Mock())

    asyncio.run(run())
    conn.request.assert_not_awaited()
    assert [(call.args[0], call.args[2]) for call in api.call.await_args_list] == [
        ("review.status", "group1"),
        ("test.remove", "group1"),
        ("test.remove", "group1"),
        ("review.status", "group2"),
        ("test.remove", "group2"),
    ]
