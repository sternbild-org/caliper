"""Preset keys, service access and command options."""

from __future__ import annotations

import ast
import inspect
import json
import os
import subprocess
import sys

import pytest

from conftest import COMMAND_TABLE, PYTHON_DIR, AgentProcess
from fake_openai import FakeOpenAI

from caliper.agent.keyguard import REDACTED, Scrubber
from caliper.agent.presets import PRESETS, PRESETS_FILE, BaseUrlError, PresetError, check_base_url, choose, \
    custom_key_account, load_override_env


def test_preset_keys_and_version():
    for p in PRESETS.values():
        assert (p.key == "none") == p.local and (p.key == "none") == (p.key_env is None)
        assert p.key_env in (None, "ANTHROPIC_API_KEY" if p.api == "claude" else "CALIPER_MODEL_API_KEY")
    assert json.loads(PRESETS_FILE.read_text())["version"] == 0


@pytest.mark.parametrize("names", [None, [], "LOGFIRE_TOKEN", ["LOGFIRE_TOKEN", ""], ["LOGFIRE_TOKEN", 1]])
def test_a_table_without_the_variables_to_remove_is_refused(tmp_path, names):
    table = tmp_path / "presets.json"
    table.write_text(json.dumps({**json.loads(PRESETS_FILE.read_text()), "override_env": names}))
    # The same text as override_env() in key_store.cpp (test_key_store.cpp).
    with pytest.raises(PresetError, match="^The presets file has no list of the variables to remove\\.$"):
        load_override_env(table)


def test_the_claude_preset_lists_the_sidecars_models_and_efforts():
    from caliper.agent import agent, cli
    from caliper.agent.claude import EFFORTS, MODELS
    doc = json.loads(PRESETS_FILE.read_text())
    claude = next(p for p in doc["presets"] if p["id"] == "anthropic")
    assert MODELS is PRESETS[claude["id"]].models
    assert [vars(m) for m in MODELS] == claude["models"]
    assert EFFORTS is agent.EFFORTS is cli.EFFORTS is PRESETS[claude["id"]].efforts
    assert list(EFFORTS) == claude["efforts"] == list(agent._EFFORT_NAMES)
    assert all("models" not in p and "efforts" not in p for p in doc["presets"] if p["id"] != "anthropic")


def test_client_options_come_from_provider():
    from caliper.agent import claude, cli, openai_compat, probe, provider

    # Even a matching literal can diverge from the provider at the next change.
    assert provider.CLIENT_RETRIES == 0 and provider.CLIENT_TELEMETRY is False
    assert provider.BACKOFF_SCALE == 1.0
    for module in (claude, openai_compat, probe):
        nodes = list(ast.walk(ast.parse(inspect.getsource(module))))
        for option, name in (("max_retries", "CLIENT_RETRIES"), ("open_telemetry", "CLIENT_TELEMETRY")):
            if option == "open_telemetry" and module is openai_compat:
                continue
            values = [kw.value for kw in nodes if isinstance(kw, ast.keyword) and kw.arg == option]
            assert values and all(isinstance(v, ast.Name) and v.id == name for v in values), module
    for client in (claude.ClaudeProvider, openai_compat.OpenAICompatProvider):
        assert inspect.signature(client).parameters["backoff_scale"].default is provider.BACKOFF_SCALE
    assert 'get("backoff_scale", BACKOFF_SCALE)' in inspect.getsource(cli.main)


def test_a_custom_entry_is_named_by_its_base_url():
    # The same value as custom_key_account() in key_store.cpp (test_key_store.cpp).
    assert custom_key_account("https://api.mistral.ai/v1") == "custom-7c6535712768"
    assert custom_key_account("https://api.mistral.ai/v1/") == "custom-7c6535712768"


@pytest.mark.parametrize("url", [
    "", "ftp://x/v1", "file:///etc/passwd", "http:///v1", "http://user:pw@host/v1", "http://host/v1?key=1",
    "http://host/v1#f", "http://host/v1?", "http://ho st/v1", "http://host/v1\n", "http://host:99999/v1",
    "http://host/" + "a" * 2100, "javascript:alert(1)", "http://host/\x7f"])
def test_hostile_base_urls_are_refused(url):
    with pytest.raises(BaseUrlError):
        check_base_url(url)


def test_choices_of_preset_provider_and_base_url():
    assert choose(None, None, None).api == "claude" and choose(None, None, None).base_url is None
    c = choose("ollama", None, None)
    assert (c.api, c.base_url, c.warnings()) == ("openai-compatible", "http://localhost:11434/v1", [])
    c = choose("lmstudio", "openai-compatible", "http://192.0.2.7:1234/v1/")
    assert c.base_url == "http://192.0.2.7:1234/v1"
    assert [w["code"] for w in c.warnings()] == ["remote_host", "unencrypted"]
    assert "leave this machine" in c.warnings()[0]["message"]
    c = choose("custom", None, "https://models.example.com/v1")
    assert [w["code"] for w in c.warnings()] == ["remote_host"]
    assert choose("custom", None, "http://127.0.0.1:8080/v1").warnings() == []
    assert choose("openai", None, "https://api.openai.com/v1/").warnings() == []   # hosted: data leaves by design
    meta = choose("gemini", None, None).as_meta()
    assert meta == {"preset": "gemini", "api": "openai-compatible",
                    "base_url": "https://generativelanguage.googleapis.com/v1beta/openai",
                    "host": "generativelanguage.googleapis.com", "loopback": False, "warnings": []}
    for bad in [("nope", None, None), ("anthropic", None, "http://127.0.0.1/v1"), ("anthropic", "openai-compatible", None),
                ("openai", None, "https://elsewhere.example.com/v1"), ("custom", None, None),
                (None, "openai-compatible", None), (None, "claude", "http://127.0.0.1/v1")]:
        with pytest.raises(PresetError):
            choose(*bad)


def test_every_documented_key_shape_is_scrubbed():
    s = Scrubber()
    keys = {
        "anthropic": "sk-ant-api03-" + "A1b2" * 10,
        "openrouter": "sk-or-v1-" + "0123456789abcdef" * 4,
        "google": "AIza" + "SyDaGmWKa4JsXZ-HjGw7ISLn_3namBGewQe",  # Google Cloud's example key
    }
    for name, key in keys.items():
        assert s.scrub(f"the key is {key}.") == f"the key is {REDACTED}.", name
        assert s.contains_secret(key), name
    # Near misses stay: a short sk-or-v1- string, uppercase hex, a truncated Google key.
    for text in ("sk-or-v1-abc", "sk-or-v1-" + "ABCDEF0123456789" * 4, "AIzaShort", "a word like AIzawhatever"):
        assert s.scrub(text) == text, text
    # Any key the sidecar was given is scrubbed whatever its shape.
    s.register("plain-provider-key-0123456789")
    assert REDACTED in s.scrub("x plain-provider-key-0123456789 y")


def _exit_code(*args: str) -> tuple[int, str]:
    env = {k: v for k, v in os.environ.items() if not k.startswith("ANTHROPIC_")}
    env["PYTHONPATH"] = str(PYTHON_DIR)
    run = subprocess.run([sys.executable, "-P", "-m", "caliper.agent", "--command-table", str(COMMAND_TABLE), *args],
                         stdin=subprocess.DEVNULL, capture_output=True, text=True, env=env)
    return run.returncode, run.stderr


def test_the_sidecar_refuses_a_bad_choice():
    for args in (["--preset", "nope"], ["--preset", "anthropic", "--base-url", "http://127.0.0.1/v1"],
                 ["--preset", "openrouter", "--base-url", "https://elsewhere.example.com/v1", "--model", "m"],
                 ["--preset", "custom", "--model", "m"], ["--preset", "ollama"],
                 ["--provider", "openai-compatible", "--base-url", "http://u:p@127.0.0.1/v1", "--model", "m"]):
        code, err = _exit_code(*args)
        assert code == 2 and "caliper-agent:" in err, (args, err)


def test_a_preset_reaches_initialize_with_its_warnings(caliper):
    server = FakeOpenAI([{"text": "Hello."}])
    agent = AgentProcess(script=None, api_file=caliper.api_file, key=None,
                         extra_args=["--preset", "ollama", "--base-url", server.base_url, "--model", "fake-model",
                                     "--tools", "catalog.list"])
    try:
        response, _ = agent.request("initialize", {"protocolVersion": 1, "clientCapabilities": {}})
        provider = response["result"]["_meta"]["caliper"]["provider"]
        assert provider["preset"] == "ollama" and provider["loopback"] is True and provider["warnings"] == []
        sid = agent.request("session/new", {"cwd": "/tmp/caliper-test-workspace", "mcpServers": []})[0]["result"]["sessionId"]
        reply, _ = agent.prompt(sid, "Hi")
        assert reply["result"]["stopReason"] == "end_turn" and len(server.requests) == 1
    finally:
        agent.close()
        server.close()
    agent = AgentProcess(script=None, api_file=caliper.api_file, key=None,
                         extra_args=["--preset", "lmstudio", "--base-url", "http://192.0.2.10:1234/v1", "--model", "m"])
    try:
        response, _ = agent.request("initialize", {"protocolVersion": 1, "clientCapabilities": {}})
        provider = response["result"]["_meta"]["caliper"]["provider"]
        assert [w["code"] for w in provider["warnings"]] == ["remote_host", "unencrypted"]
        assert provider["loopback"] is False and provider["host"] == "192.0.2.10"
        # The tests run offline, so the remote server is never reached.
        response, _ = agent.request("session/new", {"cwd": "/tmp/caliper-test-workspace", "mcpServers": []})
        assert response["error"]["data"]["code"] == "agent.offline"
        assert "another machine" in agent.stderr()
    finally:
        agent.close()


def test_the_probe_takes_a_preset():
    server = FakeOpenAI(models=[{"id": "local-model"}], lmstudio=8192)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("ANTHROPIC_", "CALIPER_MODEL"))}
    env["PYTHONPATH"] = str(PYTHON_DIR)
    try:
        run = subprocess.run([sys.executable, "-P", "-m", "caliper.agent", "probe", "--preset", "lmstudio",
                              "--base-url", server.base_url, "--model", "local-model", "--no-vision-probe"],
                             capture_output=True, text=True, env=env)
        doc = json.loads(run.stdout)
        assert doc["preset"] == "lmstudio" and doc["capabilities"]["context_length"]["value"] == 8192
        assert any(p.startswith("/api/v0/models/local-model") for p in server.paths)
    finally:
        server.close()
