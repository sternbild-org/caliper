"""Complete turn history and identify calls that did not run."""

from __future__ import annotations

from dataclasses import replace

from pydantic_ai.messages import (
    ModelMessage,
    ModelRequest,
    ModelResponse,
    ToolCallPart,
    ToolReturnPart,
)

from .tools import ToolSpec


def without_unfinished_reply(messages: list[ModelMessage]) -> list[ModelMessage]:
    """The history without a last reply that the stream did not finish."""
    if messages and isinstance(messages[-1], ModelResponse) and messages[-1].state in ("interrupted", "incomplete"):
        return messages[:-1]
    return messages


def close_tool_calls(messages: list[ModelMessage], reason: str) -> list[ModelMessage]:
    """The history with an error result for every call of the last reply that has none."""
    out = list(messages)
    last = next((i for i in range(len(out) - 1, -1, -1) if isinstance(out[i], ModelResponse)), None)
    if last is None:
        return out
    calls = [p for p in out[last].parts if isinstance(p, ToolCallPart)]
    if not calls:
        return out
    following = out[last + 1] if last + 1 < len(out) and isinstance(out[last + 1], ModelRequest) else None
    answered = {getattr(p, "tool_call_id", None) for p in following.parts} if following is not None else set()
    missing = [ToolReturnPart(tool_name=c.tool_name, content=reason, tool_call_id=c.tool_call_id, outcome="failed")
               for c in calls if c.tool_call_id not in answered]
    if following is not None:
        out[last + 1] = replace(following, parts=[*following.parts, *missing], state="complete")
    elif missing:
        out.insert(last + 1, ModelRequest(parts=missing))
    return out


def unrun_commands(messages: list, tools: dict[str, ToolSpec]) -> list[str]:
    """The commands of the last reply's tool calls that have no result: what the model was about to run."""
    answered = {getattr(p, "tool_call_id", None) for m in messages if isinstance(m, ModelRequest) for p in m.parts}
    last = next((m for m in reversed(messages) if isinstance(m, ModelResponse)), None)
    out = []
    for part in (last.parts if last is not None else []):
        if isinstance(part, ToolCallPart) and part.tool_call_id not in answered:
            spec = tools.get(part.tool_name)
            if spec is not None:
                out.append(spec.command.name)
    return out
