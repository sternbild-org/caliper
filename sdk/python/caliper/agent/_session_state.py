"""Keep the settings and conversation of one session on the event loop."""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Any

from pydantic_ai.messages import ModelMessage

from ._context_estimate import RequestSize
from ._turn_history import close_tool_calls
from .inline_chat import WIDGET_MAX_REQUESTS, WidgetSpec
from .provider import Settings

REVIEW_BLUEPRINT_CHANGES = "blueprint_changes"
REVIEW_DESTRUCTIVE_ONLY = "destructive_only"


@dataclass
class SessionState:
    """What a turn needs from its session."""

    id: str
    cwd: str
    settings: Settings
    history: list[ModelMessage] = field(default_factory=list)
    review: str = REVIEW_BLUEPRINT_CHANGES
    turns: int = 0
    strict: bool = True
    # A prepared block of context that is sent with each prompt, ahead of it,
    # never in the system prompt. The widget agent's context bundle comes in the
    # prompt's own content blocks instead.
    context_block: str | None = None
    # The target, the scope and the preview of a widget session; None for the
    # general role.
    widget: WidgetSpec | None = None
    # The context check: the prompt tokens of the last reply as the server
    # counted them, with the size of the request they were for.
    last_prompt: tuple[int, RequestSize] | None = None
    pending_request: RequestSize | None = None
    # The model requests a widget prompt may make (WIDGET_MAX_REQUESTS, or --widget-requests).
    widget_max_requests: int = WIDGET_MAX_REQUESTS

    @property
    def role(self) -> str:
        return "widget" if self.widget is not None else "general"

    def set_model(self, model: str) -> None:
        self.settings.model = model

    def set_effort(self, effort: str) -> None:
        self.settings.effort = effort

    def set_inline_requests(self, count: int) -> None:
        self.widget_max_requests = count

    def set_review(self, mode: str) -> None:
        self.review = mode

    def disable_strict(self) -> None:
        self.strict = False

    def begin_turn(self) -> str:
        """Start the next command group on the event loop."""
        self.turns += 1
        return f"{self.id}-t{self.turns}"

    def prompt(self, content: Any) -> Any:
        if self.context_block:
            return [self.context_block, *(content if isinstance(content, list) else [content])]
        return content

    def keep(self, messages: list[ModelMessage]) -> None:
        self.history = messages

    def close_calls(self, messages: list[ModelMessage], reason: str) -> None:
        self.history = close_tool_calls(messages, reason)

    def prepare_request(self, size: RequestSize) -> None:
        self.pending_request = size

    def count_prompt(self, input_tokens: int) -> None:
        if input_tokens > 0 and self.pending_request is not None:
            self.last_prompt = (input_tokens, self.pending_request)
