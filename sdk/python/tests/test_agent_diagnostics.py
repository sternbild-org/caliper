"""Check the reasons that Caliper AI sends to the pane and the model."""

import asyncio
import json
from unittest.mock import Mock

import pytest
from pydantic_ai.exceptions import ToolFailed

from caliper._codes_gen import AGENT_NO_TOOLS
from caliper.agent import _tool_result
from caliper.agent._model_request import NoTools
from caliper.agent.acp import RpcError
from caliper.agent.agent import Agent
from caliper.agent.loop import SessionState, TurnRunner
from caliper.agent.provider import Capabilities, Settings
from caliper.agent.tools import Command, ToolSpec


def test_session_refusal_and_turn_report_the_same_missing_capability(monkeypatch, tmp_path):
    monkeypatch.setattr(NoTools, "MESSAGE", "Unsupported tools for {model}")
    provider, conn = Mock(), Mock()
    provider.capabilities.return_value = Capabilities(tools=False)
    settings = Settings("sample", "low")
    agent = Agent(conn, provider, "", [], Mock(), Mock(), default_model=settings.model, default_effort=settings.effort)
    with pytest.raises(RpcError) as refused:
        asyncio.run(agent.on_request("session/new", {"cwd": str(tmp_path)}))
    assert refused.value.data["code"] == AGENT_NO_TOOLS
    assert refused.value.message == NoTools.MESSAGE.format(model=settings.model)

    session = SessionState("session", str(tmp_path), settings)
    turn = TurnRunner(conn, provider, Mock(), Mock(), {}, session)
    turn.request.say_no_tools(settings.model)
    status, message = [call.args[1]["update"] for call in conn.notify.call_args_list]
    assert status["_meta"]["caliper"]["model"] == settings.model
    assert status["content"]["text"] == message["content"]["text"] == refused.value.message


@pytest.mark.parametrize("handoff", [False, True])
def test_invalid_arguments_report_the_model_error_in_the_failed_call(monkeypatch, handoff):
    monkeypatch.setattr(_tool_result, "INVALID_ARGUMENTS", "Invalid input ({problem})")
    session = SessionState("session", "/", Settings("sample", "low"))
    conn, ctx = Mock(), Mock(tool_call_id="call")
    turn = TurnRunner(conn, Mock(), Mock(), Mock(), {}, session)
    with pytest.raises(ToolFailed) as failed:
        if handoff:
            asyncio.run(turn.inline.handoff({}, ctx))
        else:
            command = Command("sample.read", "", {"required": ["id"]}, {}, False, False, False)
            asyncio.run(turn.run_tool(ToolSpec("sample_read", command, command.args), {}, ctx))
    problem = json.loads(failed.value.message)["problem"]
    update = conn.notify.call_args.args[1]["update"]
    assert update["toolCallId"] == ctx.tool_call_id and update["status"] == "failed"
    assert update["content"][0]["content"]["text"] == _tool_result.INVALID_ARGUMENTS.format(problem=problem)
