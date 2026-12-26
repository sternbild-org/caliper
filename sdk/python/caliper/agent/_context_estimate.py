"""Estimate prompt tokens from the content of a model request."""

from __future__ import annotations

import json
import math
from dataclasses import dataclass
from typing import Any

from pydantic_ai import BinaryContent
from pydantic_ai.messages import SystemPromptPart, ToolCallPart

# The characters a token is taken to be, by kind, and the tokens of an image and of the chat template's own text,
# from Ollama's prompt_eval_count of real requests of qwen3.8:27b (tests/test_context_estimate.py keeps the estimate
# at or above those counts, and within 30 percent of them): tool schemas are dense JSON, and the messages' text
# holds numbers, of which each digit can be a token.
CHARS_PER_TOKEN_INSTRUCTIONS = 3.5
CHARS_PER_TOKEN_TOOLS = 3.4
CHARS_PER_TOKEN_TEXT = 1.6
IMAGE_TOKENS = 350
TEMPLATE_TOKENS = 200


@dataclass(frozen=True)
class RequestSize:
    """What a request holds, by kind, as a stand-in for its tokens: the characters of the instructions (sent once),
    of the tool definitions and of the messages' text (prompts, tool results, replies, thoughts and call
    arguments), and the images."""

    instructions: int = 0
    tools: int = 0
    text: int = 0
    images: int = 0

    def tokens(self) -> float:
        return (self.instructions / CHARS_PER_TOKEN_INSTRUCTIONS + self.tools / CHARS_PER_TOKEN_TOOLS
                + self.text / CHARS_PER_TOKEN_TEXT + self.images * IMAGE_TOKENS)


def request_size(messages: list, tools: list) -> RequestSize:
    """The size of one model request: its messages, the instructions once (Pydantic AI keeps them on each request of
    the history, but sends those of the newest), and its tool definitions."""
    instructions = text = images = 0
    for m in messages:
        for part in getattr(m, "parts", []):
            i, t, n = _part_size(part)
            instructions += i
            text += t
            images += n
    newest = next((m.instructions for m in reversed(messages) if getattr(m, "instructions", None)), None)
    instructions += len(newest or "")
    tool_chars = sum(len(t.name) + len(t.description or "") + len(json.dumps(t.parameters_json_schema)) for t in tools)
    return RequestSize(instructions, tool_chars, text, images)


def estimate_prompt_tokens(size: RequestSize, last: tuple[int, RequestSize] | None = None) -> int:
    """The prompt tokens of a request, never below what the server will count (checked against Ollama's counts of
    real ⌘K and side chat requests): from the last request's count as the server gave it and what was added since,
    or, for the first request of a session or after the history shrank, from the whole request with a fixed
    overhead for the chat template."""
    if last is not None:
        counted, before = last
        grown = (size.instructions - before.instructions, size.tools - before.tools, size.text - before.text,
                 size.images - before.images)
        if all(g >= 0 for g in grown):
            return math.ceil(counted + RequestSize(*grown).tokens())
    return math.ceil(TEMPLATE_TOKENS + size.tokens())


def _part_size(part: Any) -> tuple[int, int, int]:
    """(instruction characters, text characters, images) of one part."""
    if isinstance(part, ToolCallPart):
        return 0, len(part.tool_name) + len(part.args_as_json_str()), 0
    content = getattr(part, "content", None)
    if isinstance(part, SystemPromptPart):
        return len(content or ""), 0, 0
    if isinstance(content, str):
        return 0, len(content), 0
    if isinstance(content, list):
        text = images = 0
        for item in content:
            if isinstance(item, str):
                text += len(item)
            elif isinstance(item, BinaryContent):
                images += 1
            else:
                text += len(str(item))
        return 0, text, images
    if content is not None:
        try:
            return 0, len(json.dumps(content, default=str)), 0
        except (TypeError, ValueError):
            return 0, len(str(content)), 0
    return 0, 0, 0
