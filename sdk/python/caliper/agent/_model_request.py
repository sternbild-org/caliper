"""Decide how the event loop prepares and retries each model request."""

from __future__ import annotations

import asyncio
import re
from dataclasses import dataclass, replace
from typing import Any

from pydantic_ai import RetryModelRequest
from pydantic_ai.exceptions import ModelRequestRejectedError
from pydantic_ai.messages import ModelResponse

from caliper._codes_gen import AGENT_RETRIES_EXHAUSTED
from caliper._names_gen import PRODUCT_TITLES, PROGRAM_AGENT

from ._pane_events import AcpSink
from ._provider_errors import backoff, classify, error_message
from ._request_context import ContextFull
from ._session_state import SessionState
from .claude import ClaudeProvider
from .openai_compat import refusal_kind
from .provider import AgentError, Provider

MAX_ATTEMPTS = 5
MAX_RETRY_AFTER_S = 60.0

# Ollama's refusal of a prompt longer than its context, with truncate: false.
_CONTEXT_REFUSAL = re.compile(r"request \((\d+) tokens\) exceeds the available context size \((\d+) tokens\)")


class NoTools(Exception):
    """The model server cannot call tools."""

    MESSAGE = ("The model {model} cannot call tools, so it cannot drive Caliper. "
               "Choose a model that supports tool calling.")


@dataclass
class ModelRequest:
    """Prepare each attempt and decide how to handle a provider failure."""

    session: SessionState
    provider: Provider
    sink: AcpSink

    def prepare(self, request_context: Any) -> None:
        if not self.session.strict and any(t.strict for t in request_context.model_request_parameters.function_tools):
            params = request_context.model_request_parameters
            request_context.model_request_parameters = replace(
                params, function_tools=[replace(t, strict=False) for t in params.function_tools])
        s = self.session
        limit_of = getattr(self.provider, "context_length", None)
        limit: Any = limit_of(s.settings.model, s.role) if callable(limit_of) else None
        s.context.check(request_context, limit)

    def say_context_full(self, model_id: str, exc: ContextFull) -> None:
        limit = exc.limit
        where = (f"{PRODUCT_TITLES['agent']} settings" if self.session.role == "widget"
                 else f"{PROGRAM_AGENT}'s command line (--context-length)")
        kv = (getattr(self.provider, "native", None) or {}).get("kv_bytes_per_token")
        cost = (f"; {2 * limit:,} tokens would take about {limit * kv / 1e9:.1f} GB more memory for this model"
                if isinstance(kv, int) and kv > 0 else ", which takes more memory")
        start = "Close the prompt and ask again" if self.session.role == "widget" else "Start a new chat"
        text = (f"The conversation no longer fits the model's context of {limit:,} tokens, so the next request "
                f"was not sent. {start}, or raise the context length in {where}{cost}.")
        self.sink.status("context_full", text, model=model_id, context_length=limit, estimate=exc.estimate)
        self.sink.message(text)

    def say_no_tools(self, model_id: str) -> None:
        text = NoTools.MESSAGE.format(model=model_id)
        self.sink.status("no_tools", text, model=model_id)
        self.sink.message(text)

    async def on_error(self, request_context: Any, error: Exception) -> Any:
        """Pydantic AI's `on_model_request_error`: retry with a status, or end the turn."""
        s = self.session
        provider = self.provider
        model_id = s.settings.model
        if isinstance(error, AgentError):
            raise error
        status = getattr(error, "status_code", None)
        message = error_message(error)
        rejected = isinstance(error, ModelRequestRejectedError) or status == 400
        if rejected and "strict" in message.lower() and s.strict and not any(
                isinstance(m, ModelResponse) for m in request_context.messages):
            # Only before the first reply: later it would change the tools under
            # thinking blocks that were made with them.
            s.disable_strict()
            self.sink.status("strict_off", f"{provider.name} refused the strict tool schemas; this session "
                                            "continues without strict mode, and Caliper still checks every input.")
            raise RetryModelRequest()
        too_long = _CONTEXT_REFUSAL.search(message)
        if rejected and too_long:
            # Ollama refused a prompt longer than its context (truncate: false)
            # rather than cut it: the turn ends as when the check finds it.
            raise ContextFull(int(too_long.group(1)), int(too_long.group(2)))
        if rejected and provider.name != ClaudeProvider.name:
            kind = refusal_kind(message)
            if kind == "tools":
                provider.lower(model_id, tools=False)
                raise NoTools()
            if kind == "vision" and provider.capabilities(model_id).vision:
                provider.lower(model_id, vision=False)
                self.sink.status("no_vision", f"The model {model_id} cannot read images; captures and rendered "
                                               "panels are described to it in text from now on.", model=model_id)
                raise RetryModelRequest(provider.model(model_id))
        retry = classify(error, provider.name, model_id)
        attempt = request_context.attempt
        if attempt >= MAX_ATTEMPTS:
            raise AgentError(AGENT_RETRIES_EXHAUSTED,
                             f"{provider.name} {retry.text}; Caliper tried {attempt} times. Try again later.",
                             retryable=True, data={"http_status": retry.http_status, "attempts": attempt})
        delay = retry.delay if retry.delay is not None else backoff(retry.kind, attempt, provider.backoff_scale)
        delay = min(max(0.0, delay), MAX_RETRY_AFTER_S)
        self.sink.status("retry", f"{provider.name} {retry.text}. Retrying in {delay:.0f} s "
                                   f"(attempt {attempt + 1} of {MAX_ATTEMPTS}).",
                          reason=retry.kind, http_status=retry.http_status, attempt=attempt + 1,
                          max_attempts=MAX_ATTEMPTS, delay_s=round(delay, 3))
        await asyncio.sleep(delay)
        raise RetryModelRequest()
