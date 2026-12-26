"""Track the prompt size and reserve space for each reply on the event loop."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any

from ._context_estimate import RequestSize, estimate_prompt_tokens, request_size

# The context check reserves room for the reply.
CONTEXT_RESERVE_MAX = 4096


class ContextFull(Exception):
    """The next request would not fit the context length the server runs the model with."""

    def __init__(self, estimate: int, limit: int) -> None:
        super().__init__(f"{estimate} of {limit} tokens")
        self.estimate = estimate
        self.limit = limit


@dataclass
class RequestContext:
    """Pair the last prompt count with the request it measures."""

    # The context check: the prompt tokens of the last reply as the server
    # counted them, with the size of the request they were for.
    last_prompt: tuple[int, RequestSize] | None = None
    pending_request: RequestSize | None = None

    def check(self, request_context: Any, limit: int | None) -> None:
        """Reserve space for the reply before the provider receives a request."""
        size = request_size(request_context.messages, request_context.model_request_parameters.function_tools)
        estimate = self.estimate(size, limit)
        if estimate is None or limit is None:
            return
        # The least reply worth asking for; the request asks for no more than the
        # context leaves after the prompt, so a reply cannot run past its end.
        room = limit - estimate
        if room < min(CONTEXT_RESERVE_MAX, limit // 8):
            raise ContextFull(estimate, limit)
        settings = dict(request_context.model_settings or {})
        asked = settings.get("max_tokens")
        if not isinstance(asked, int) or asked > room:
            settings["max_tokens"] = room
            request_context.model_settings = settings

    def estimate(self, size: RequestSize, limit: int | None) -> int | None:
        self.pending_request = size
        if not limit:
            return None
        return estimate_prompt_tokens(size, self.last_prompt)

    def count_prompt(self, input_tokens: int) -> None:
        if input_tokens > 0 and self.pending_request is not None:
            self.last_prompt = (input_tokens, self.pending_request)
