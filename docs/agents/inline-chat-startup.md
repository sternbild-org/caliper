---
kind: reference
---

# Caliper AI Startup

This page lists the options, presets, checks, and context limits that Caliper App uses when it starts Caliper AI (`caliper-agent`).

## Agent Startup

The app starts `caliper-agent` as a child process and speaks ACP version 1 on its standard input and output. The app checks `CALIPER_AGENT_PYTHON` first, then falls back to its private Python environment in packaged installs ([Folders and Environment](../reference/folders-and-environment.md)).

<!-- fragment: Use the interpreter and launch options that Caliper App supplies. -->
```sh
<python> -P -m caliper.agent [--api-file <path>] [--command-table <path>] [--widget-scopes <path>] [options]
```

<!-- by hand: The startup parser has no declaration for option groups, arguments or effects. -->
| Option | Meaning |
|---|---|
| `--api-file <path>` | Connection file for Caliper API, which gives the loopback address and a token. The app gives its sidecar a dedicated file with origin `agent`. A session whose `session/new` passes Caliper MCP uses that server's file instead ([Side Chat Use](inline-chat.md#side-chat-use)) |
| `--command-table <path>` | The command table as JSON |
| `--tools <list>` | Limit tools to a comma-separated list of command names and groups |
| `--widget-scopes <path>` | The [scope rule](inline-chat.md#tool-scope). The default file is `widget_scopes.json` beside the command table in the package, or `src/core/commands/inline_chat_scopes.json` in the source tree. Without a rule, the agent refuses widget sessions. |
| `--preset <id>` | A provider preset, which sets the provider and base URL ([Presets](#presets)) |
| `--provider claude|openai-compatible`, `--base-url <url>`, `--model <id>`, `--effort <level>` | Model endpoint, plus the model and effort for new sessions |
| `--cache-dir <path>` | Folder for the capability cache that `caliper-agent probe` writes. The agent reads the cached answer for the model at startup |
| `--model-tools yes|no`, `--model-vision yes|no`, `--context-length <tokens>` | Explicit model capabilities when the app knows them. Each option overrides the cache, and `--model-tools` and `--model-vision` apply only to OpenAI-compatible servers |
| `--widget-requests <n>` | Maximum model requests per widget prompt, from 1 to 20. The table below gives the default. See [Answers](inline-chat-protocol.md#answers). |
| `--no-compaction` | Disable compaction on the server |
| `--usage-log <path>` | Append the token counts for each request to a JSON Lines file |
| `--version` | Print the version and exit |

The widget limits model requests and tool calls per prompt. It sets the output token limit on each model request.
The registry gives these defaults.

<!-- BEGIN generated registry settings agent_widget_turn -->
| Setting | Value |
|---|---|
| Requests | 6 |
| Tool calls | 8 |
| Tokens | 8000 |
<!-- END generated registry settings agent_widget_turn -->

The Claude key reaches the agent in `ANTHROPIC_API_KEY`. The key for an OpenAI-compatible server reaches it in `CALIPER_MODEL_API_KEY`. A key never appears in command-line arguments. The `-P` flag keeps the workspace folder off the Python import path.

### Presets

Caliper AI and the key store share one preset table:

<!-- BEGIN generated schemas presets -->
| Id | Preset | Base URL | Key | Environment Variable |
|---|---|---|---|---|
| `anthropic` | Claude | `https://api.anthropic.com` | Required | `ANTHROPIC_API_KEY` |
| `openai` | OpenAI | `https://api.openai.com/v1` | Required | `CALIPER_MODEL_API_KEY` |
| `gemini` | Gemini | `https://generativelanguage.googleapis.com/v1beta/openai/` | Required | `CALIPER_MODEL_API_KEY` |
| `openrouter` | OpenRouter | `https://openrouter.ai/api/v1` | Required | `CALIPER_MODEL_API_KEY` |
| `ollama` | Ollama | `http://localhost:11434/v1` | None | `None` |
| `lmstudio` | LM Studio | `http://localhost:1234/v1` | None | `None` |
| `custom` | Custom | `None` | Optional | `CALIPER_MODEL_API_KEY` |
<!-- END generated schemas presets -->

Custom requires `--base-url`. Use `--base-url` to change the default address for Ollama or LM Studio.

Every base URL came from the documentation of its service or project on 15 November 2026. The table includes built-in presets and services that use the Custom preset. None of them ran live tests for this page.

<!-- by hand: The comparison includes third-party servers and example addresses for Custom. -->
| Service or Server | Base URL | Preset | Source |
|---|---|---|---|
| OpenAI | `https://api.openai.com/v1` | OpenAI | [openai-python README](https://github.com/openai/openai-python/blob/main/README.md) |
| Gemini | `https://generativelanguage.googleapis.com/v1beta/openai/` | Gemini | [OpenAI compatibility](https://aistudio.google.com/docs/openai) for Gemini |
| OpenRouter | `https://openrouter.ai/api/v1` | OpenRouter | [Quickstart](https://openrouter.ai/docs/quickstart) |
| Ollama | `http://localhost:11434/v1` | Ollama | [OpenAI compatibility](https://docs.ollama.com/api/openai-compatibility) |
| LM Studio | `http://localhost:1234/v1` | LM Studio | [OpenAI compatibility endpoints](https://lmstudio.ai/docs/developer/openai-compat) |
| Mistral | `https://api.mistral.ai/v1` | Custom | [Migration guides](https://docs.mistral.ai/resources/migration-guides) |
| DeepSeek | `https://api.deepseek.com` | Custom | [DeepSeek documentation](https://api-docs.deepseek.com/) |
| Groq | `https://api.groq.com/openai/v1` | Custom | [OpenAI compatibility](https://console.groq.com/docs/openai) |
| llama.cpp server | `http://127.0.0.1:9931/v1`, default host and port | Custom | [Server README](https://github.com/ggml-org/llama.cpp/blob/master/tools/server/README.md) |
| vLLM | `http://localhost:8000/v1` | Custom | [Quickstart](https://docs.vllm.ai/en/latest/getting_started/quickstart/) |
| `mlx_lm.server` | `http://localhost:8080/v1` | Custom | [HTTP model server](https://github.com/ml-explore/mlx-lm/blob/main/mlx_lm/SERVER.md) |

The widget can use a default model for the native Anthropic API. The Claude, OpenAI, Gemini, and OpenRouter presets accept no other base URL, thus each preset key goes only to its own host. A base URL must be an `http` or `https` address without a user name, password, query, or fragment. Any other address causes the agent to exit with 2. The answer to `initialize` reports the choice and any warnings for the pane:

<!-- output: initialize -->
```json
{"_meta": {"caliper": {"provider": {"preset": "lmstudio", "api": "openai-compatible",
  "base_url": "http://192.0.2.10:1234/v1", "host": "192.0.2.10", "loopback": false,
  "warnings": [{"code": "remote_host", "message": "..."}, {"code": "unencrypted", "message": "..."}]}}}}
```

The agent emits `remote_host` for a local preset or Custom entry on a non-loopback host, because prompts and workspace data leave the machine. It emits `unencrypted` for plain `http` to a remote host.

The agent scrubs the configured key from everything it writes. It also scrubs text shaped like a Claude key (`sk-ant-`), an OpenRouter key (`sk-or-v1-` and 64 hexadecimal digits), or a Google key (`AIza` and 35 characters).

When `CALIPER_AGENT_OFFLINE=1` is set, the agent connects to no model server off loopback. It answers `session/new` and `session/prompt` with an error whose `data.code` is `agent.offline`. Exceptions are a scripted model, a stubbed transport, and a loopback server.

## Model Checks

`caliper-agent probe` checks model capabilities and prints one JSON object on standard output. In app settings, choose **Probe** to run it for the selected model.

<!-- recipe -->
```sh
<python> -P -m caliper.agent probe --preset ollama --model <id> --cache-dir <settings folder>
```

For an OpenAI-compatible server, the probe lists server models and sends two streaming requests. One asks the model to call a tool with fixed arguments, and one asks it to name the color of a small PNG. Each request allows at most 1,024 output tokens and uses a 30-second silence watchdog instead of a fixed total cap. The watchdog resets when tokens arrive, and `CALIPER_PROBE_SILENCE_S`, `CALIPER_PROBE_SILENCE_MS`, or `CALIPER_WATCHDOG_SILENCE_MS` overrides the silence limit. The probe records the context length from `/v1/models` or, for the `lmstudio` preset, from `GET /api/v0/models/<model>`.

For a server on this machine, the probe also queries Ollama `POST /api/show` for model metadata, which loads nothing. It stores the bytes of context cache per token as the quirk `kv_bytes_per_token`. If the endpoint returns an error, the probe skips this metadata. Metadata context length is the model maximum rather than the active server setting, thus the probe ignores it. For a local server outside the Ollama preset whose context length is still unknown, the probe reads Ollama `GET /api/ps` after the test requests. If that call fails, `probe.context_length` stays unknown while `capabilities.context_length` resolves to 8,192 with source `default`.

For the Ollama preset, both test requests go to the Ollama chat endpoint with the preset context length. Agent requests use the same endpoint and context length (see [Ollama Chat Endpoint](#ollama-chat-endpoint)). That context length becomes the answer with source `preset`. For Claude, the probe reads the Anthropic models endpoint and spends no tokens. The key comes from the environment, as for the agent.

<!-- by hand: The probe parser has no declaration for option groups, arguments or effects. -->
| Option | Meaning |
|---|---|
| `--preset <id>`, `--provider`, `--base-url` | The provider configuration, as for the agent |
| `--model <id>` | The model to check. The probe requires this option even with `--list-models`. |
| `--cache-dir <path>` | Cache answers in `model-capabilities.json` in this folder, and reuse fresh answers within the limits below |
| `--refresh` | Probe again even when a fresh cache entry exists |
| `--list-models` | List server models only, with no test requests |
| `--no-vision-probe` | Skip the image request |
| `--set tools=yes|no|auto`, `--set vision=yes|no|auto`, `--set context_length=<tokens>|auto` | User override stored in the cache until set to `auto`. Requires `--cache-dir`, and sends no network request unless you also pass `--refresh` |

The capability cache has these limits.

<!-- BEGIN generated registry limits agent_capability_cache -->
| Limit | Value |
|---|---|
| Expiry age for cached model capability probe results in Caliper AI. | 30 days |
| Maximum model entries stored in the capability cache file of Caliper AI. | 256 |
| Maximum byte size of `model-capabilities.json` loaded by Caliper AI. | 1 MiB |
<!-- END generated registry limits agent_capability_cache -->

<!-- by hand: The probe response lacks a schema for its fields, nested values, and presence rules. -->
| Field | Meaning |
|---|---|
| `version`, `preset`, `provider`, `base_url`, `model` | Schema version (`1`) and resolved target settings. `--list-models` outputs only these fields with `models`, `errors`, and `warnings` |
| `models` | Server model list, or `null` when unavailable or served from cache |
| `capabilities` | `tools`, `vision`, and `context_length`, each with `value`, `source` and an optional `detail`. The source is one of `probe`, `server`, `known`, `preset`, `override`, `default`, or `unknown` |
| `can_drive_caliper` | `false` when the model lacks tool support |
| `probe`, `overrides`, `quirks` | Cached probe answers, user overrides, and server quirks (`strict`, `max_tokens_field`, `reasoning_field`, `streamed_arguments`, and `kv_bytes_per_token`) |
| `probed_at`, `from_cache`, `stale` | Probe timestamp and cache status |
| `errors`, `warnings` | Error codes (`probe.unreachable`, `probe.key_rejected`, `probe.forbidden`, `probe.model_unavailable`, `probe.no_key`, `probe.server_error`, `probe.timeout`, `probe.cut_off`, `probe.failed`, or `agent.offline`) and warnings such as a context length below 8,192 tokens |

The command exits with 0 when it prints its answer and with 2 for bad usage. The base URL rules match those of the agent.

## Model Assumptions

For each capability, the agent uses the first available source at startup. It checks the command-line option, a user override in the cache, a fresh probe answer and the default, in that order. The default assumes tool support and vision until the server refuses them. For an OpenAI-compatible model, the default assumes a context length of 8,192 tokens. For Claude, the default context length stays unknown.

A model without tool support cannot drive Caliper App. For such a model, `session/new` fails with error -32602 and `data.code` `agent.no_tools`. The error names the model and answer source, with a message that the pane can display. With a provider, a successful `session/new` reports model capabilities. For the first prompt, the app builds the context bundle from its settings before it starts the session.

<!-- output: session/new -->
```json
{"_meta": {"caliper": {"model": {"id": "qwen3.8:27b", "tools": true, "vision": false, "context_length": 32768,
                                  "sources": {"tools": "probe", "vision": "probe", "context_length": "override"}}}}}
```

A model without vision receives no image and no `panel.render`. For a chosen or confirmed context length, the compatible provider starts with the smaller of half that length and its output cap. The minimum initial budget is 256 tokens. The context check can reduce it further. The native Anthropic API uses a separate output cap.

## Ollama Chat Endpoint

The OpenAI-compatible endpoint of Ollama accepts no context length. It ignores `options.num_ctx`, thus Ollama loads the model at its own default length. For a model with a large context window, the context cache alone can consume significant memory.

The Ollama preset thus sends chat requests to the native Ollama `/api/chat` endpoint. Each request sets `options.num_ctx` and a `keep_alive` of 60 seconds. As a result, the model loads with that context length and unloads a minute after its last request.

Model discovery still uses `/v1/models`. LM Studio, Custom and the other compatible presets use the OpenAI-compatible endpoint. The Anthropic preset uses its native API.

<!-- BEGIN checked schemas context ollama -->
| Role | Tokens | Setting |
|---|---|---|
| `widget` | 32,768 | Caliper AI in its widget role (⌘K). Context length in Caliper AI settings (a cache override), or `--context-length` |
| `general` | 81,920 | Caliper AI in its general role (side chat). `--context-length` on its command line |
<!-- END checked schemas context ollama -->

These defaults fit the first request of each role. The general role exposes the commands that pass the tool filter. Each tool result adds context.

When the agent chooses context length, it prevents silent server truncation. Each request instructs Ollama to refuse an oversized prompt (`truncate: false`) and to keep the front of the context during a reply (`shift: false`).

The agent uses the previous server count plus subsequent changes if no part of the request shrank. Without that count or after a decrease, it estimates the entire request. The estimate can differ from the actual count. If the request would leave less than an eighth of the context (at most 4,096 tokens) for output, the agent sends nothing. Otherwise, it caps output tokens to the space left.

A request that exceeds context, by estimate or by server refusal, ends the turn with stop reason `max_tokens`, which the app displays as LIMIT. The turn also sends an `agent_thought_chunk` with status `context_full` and an `agent_message_chunk` with the same explanation text. The message explains that the conversation no longer fits the model context and suggests a fresh start or a larger context length. A reply that hits the context limit also ends with `max_tokens`, and none of its tool calls run. For servers whose context length the agent did not choose, the agent skips this pre-check.
