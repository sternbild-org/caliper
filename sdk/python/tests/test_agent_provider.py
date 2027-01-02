"""Check provider names and defaults at the command line and in sessions."""

import asyncio
from dataclasses import replace
from unittest.mock import Mock

import pytest
from pydantic_ai.exceptions import ModelHTTPError

from caliper._codes_gen import AGENT_BAD_REQUEST
from caliper._names_gen import PRODUCT_TITLES
from caliper.agent import claude, cli, presets, provider
from caliper.agent._model_request import ModelRequest
from caliper.agent._session_state import SessionState
from caliper.agent.agent import Agent
from caliper.agent.ollama_native import native_context
from caliper.agent.scripted import ScriptedProvider


def _help(capsys, *args):
    with pytest.raises(SystemExit) as result:
        cli.main([*args, "--help"])
    assert result.value.code == 0
    return " ".join(capsys.readouterr().out.split())


def test_help_uses_the_default_model_and_provider(monkeypatch, capsys):
    assert claude.ClaudeProvider.default_model == claude.DEFAULT_MODEL == provider.DEFAULT_MODEL
    assert ScriptedProvider.name == claude.ClaudeProvider.name == provider.CLAUDE_API_NAME
    monkeypatch.setattr(provider, "DEFAULT_MODEL", "sample")
    monkeypatch.setattr(provider, "CLAUDE_API_NAME", "Sample API")
    assert f"default: {provider.DEFAULT_MODEL} on the {provider.CLAUDE_API_NAME})" in _help(capsys)


def test_help_uses_the_default_effort(monkeypatch, capsys):
    assert claude.DEFAULT_EFFORT == provider.DEFAULT_EFFORT
    monkeypatch.setattr(provider, "DEFAULT_EFFORT", next(e for e in cli.EFFORTS if e != provider.DEFAULT_EFFORT))
    assert f"default: {provider.DEFAULT_EFFORT})" in _help(capsys)


def test_help_lists_presets_and_names_the_default(monkeypatch, capsys):
    default = presets.choose(None, None, None).preset
    monkeypatch.setitem(presets.PRESETS, default.id, replace(default, name="Example"))
    monkeypatch.setitem(presets.PRESETS, "sample", replace(default, id="sample"))
    help_text = _help(capsys)
    assert f"{default.id} (Example)" in help_text
    assert "or sample" in help_text


def test_help_uses_the_context_for_each_role(monkeypatch, capsys):
    preset = presets.PRESETS["ollama"]
    context = preset.context_length
    swapped = dict(zip(context, reversed(context.values())))
    changed = replace(preset, name="Local", context_length=swapped)
    monkeypatch.setitem(presets.PRESETS, preset.id, changed)
    help_text = _help(capsys)
    assert f"for the {changed.name} preset" in help_text
    assert f"{native_context(changed, None, 'default', 'widget')} for {PRODUCT_TITLES['agent']} widget" in help_text
    assert f"{native_context(changed, None, 'default', 'general')} for the general role" in help_text


@pytest.mark.parametrize("args", [(), ("probe",)])
def test_provider_choices_match_the_parser(monkeypatch, capsys, args):
    monkeypatch.setattr(presets, "APIS", (*presets.APIS, "sample"))
    assert "{" + ",".join(presets.APIS) + "}" in _help(capsys, *args).replace(" ", "")


def test_help_names_the_fallback_provider(monkeypatch, capsys):
    fallback = replace(presets.choose(None, None, None), api="sample")
    monkeypatch.setattr(presets, "choose", lambda *args: fallback)
    assert f"else {fallback.api}, the {provider.CLAUDE_API_NAME}" in _help(capsys)


@pytest.mark.parametrize("connected", [False, True])
def test_provider_name_selects_the_title_and_effort_option(monkeypatch, tmp_path, connected):
    monkeypatch.setattr(claude.ClaudeProvider, "name", "Sample API")
    service = Mock(models=claude.MODELS)
    service.name = claude.ClaudeProvider.name
    service.capabilities.return_value = provider.Capabilities()
    agent = Agent(Mock(), service if connected else None, "", [], Mock(), Mock(),
                  default_model=claude.DEFAULT_MODEL, default_effort=claude.DEFAULT_EFFORT)
    info = asyncio.run(agent.on_request("initialize", {}))["agentInfo"]
    assert info["title"] == f"{PRODUCT_TITLES['agent']} ({service.name})"
    session = asyncio.run(agent.on_request("session/new", {"cwd": str(tmp_path)}))
    assert "effort" in {option["id"] for option in session["configOptions"]}


def test_provider_name_keeps_a_bad_request_separate_from_a_tool_refusal(monkeypatch):
    monkeypatch.setattr(claude.ClaudeProvider, "name", "Sample API")
    service = Mock()
    service.name = claude.ClaudeProvider.name
    settings = provider.Settings(claude.DEFAULT_MODEL, claude.DEFAULT_EFFORT)
    request = ModelRequest(SessionState("session", "/", settings), service, Mock())
    error = ModelHTTPError(400, settings.model, {"message": "invalid tool call"})
    with pytest.raises(provider.AgentError) as refused:
        asyncio.run(request.on_error(Mock(), error))
    assert refused.value.code == AGENT_BAD_REQUEST
    service.lower.assert_not_called()
