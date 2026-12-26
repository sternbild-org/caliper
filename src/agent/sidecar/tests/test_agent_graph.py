"""Check that the graph reads strict mode from the active turn."""

from unittest.mock import Mock

from caliper.agent._agent_graph import TurnDeps, build_agent
from caliper.agent._session_state import SessionState
from caliper.agent.provider import Settings


def test_graph_uses_current_session_mode():
    graph = build_agent([], "Test")
    session = SessionState("s", "/", Settings("test", "low"))
    deps = TurnDeps(Mock(request=Mock(session=session)))
    assert graph.deps_type is TurnDeps
    assert deps.strict
    session.disable_strict()
    assert not deps.strict
