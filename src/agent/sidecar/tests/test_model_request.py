"""Check how the request handles a refusal of strict schemas."""

import asyncio
from types import SimpleNamespace
from unittest.mock import Mock

import pytest
from pydantic_ai import RetryModelRequest
from pydantic_ai.exceptions import ModelHTTPError

from caliper._codes_gen import AGENT_BAD_REQUEST
from caliper.agent._model_request import ModelRequest
from caliper.agent._session_state import SessionState
from caliper.agent.provider import AgentError, Settings


def test_strict_refusal_allows_only_one_schema_change():
    session = SessionState("id", "/", Settings("test", "low"))
    request = ModelRequest(session, Mock(), Mock())
    context = SimpleNamespace(messages=[])
    error = ModelHTTPError(400, "test", {"message": "strict schemas unsupported"})
    with pytest.raises(RetryModelRequest):
        asyncio.run(request.on_error(context, error))
    assert not session.strict
    with pytest.raises(AgentError) as refused:
        asyncio.run(request.on_error(context, error))
    assert refused.value.code == AGENT_BAD_REQUEST
