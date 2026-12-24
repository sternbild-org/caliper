"""Check what the app receives after a handoff."""

import asyncio
from unittest.mock import Mock

from caliper.agent._session_state import SessionState
from caliper.agent.inline_chat import WidgetSpec
from caliper.agent.loop import InlineTurn
from caliper.agent.provider import Settings


def test_handoff_and_limit_stay_with_the_turn():
    session = SessionState("s", "/", Settings("test", "low"), widget=WidgetSpec({}, (), "preview"))
    turn = InlineTurn(session, Mock(), Mock())
    args = {"kind": "explanation", "reason": "Explain  this."}
    asyncio.run(turn.handoff(args, Mock(tool_call_id="call")))
    turn.reach_limit()
    assert turn.widget_outcome() == {
        "preview": "preview",
        "edits": 0,
        "handoff": {"kind": "explanation", "reason": "Explain this."},
        "limit": True,
    }
    assert InlineTurn(session, Mock(), Mock()).widget_outcome() == {
        "preview": "preview", "edits": 0, "handoff": None, "limit": False
    }
