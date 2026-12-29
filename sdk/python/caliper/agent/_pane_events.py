"""Publish model events and tool call updates to the pane on the event loop."""

from __future__ import annotations

import json
from typing import Any

from pydantic_ai.messages import (
    CompactionPart,
    FunctionToolResultEvent,
    PartDeltaEvent,
    PartStartEvent,
    TextPart,
    TextPartDelta,
    ThinkingPart,
    ThinkingPartDelta,
    ToolCallPart,
)

from .acp import Connection
from .keyguard import scrub
from .tools import ToolSpec

MAX_PANE_TEXT = 4096
CANCELLED = "Cancelled."      # the result of a tool call that the person cancelled


class AcpSink:
    """Turns what happens into ACP session updates."""

    def __init__(self, conn: Connection, session_id: str) -> None:
        self._conn = conn
        self._sid = session_id
        self.started_calls: dict[str, str] = {}   # tool call id -> tool name, as shown in the pane
        self.open_calls: set[str] = set()         # shown and not yet completed or failed
        self.shown = False                        # whether this request has shown anything
        self.reply_text = False                   # whether this turn sent reply text

    def begin_request(self) -> None:
        self.shown = False

    def update(self, update: dict) -> None:
        self._conn.notify("session/update", {"sessionId": self._sid, "update": update})

    def message(self, text: str) -> None:
        self.shown = True
        self.update({"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": text}})

    def thought(self, text: str) -> None:
        self.shown = True
        self.update({"sessionUpdate": "agent_thought_chunk", "content": {"type": "text", "text": text}})

    def status(self, kind: str, text: str, **meta: Any) -> None:
        # A status reaches the pane as a thought that carries `_meta`, so any ACP
        # client shows it, and Caliper's pane can show it as a status line.
        self.update({"sessionUpdate": "agent_thought_chunk",
                     "content": {"type": "text", "text": scrub(text)},
                     "_meta": {"caliper": {"status": kind, **meta}}})

    def tool_started(self, call_id: str, name: str, command: str = "") -> None:
        """A tool call as the pane first sees it. A call of a Caliper command names
        the command in `_meta.caliper.command`, so that a client such as the side
        chat shows it as one, whatever its title."""
        if call_id in self.started_calls:
            return
        self.shown = True
        self.started_calls[call_id] = name
        self.open_calls.add(call_id)
        update: dict = {"sessionUpdate": "tool_call", "toolCallId": call_id, "title": name, "name": name,
                  "kind": "other", "status": "pending"}
        if command:
            update["_meta"] = {"caliper": {"command": command}}
        self.update(update)

    def finish(self, call_id: str, status: str, content: list[dict] | None = None,
               raw_output: Any = None) -> None:
        update: dict = {"sessionUpdate": "tool_call_update", "toolCallId": call_id, "status": status}
        if content:
            update["content"] = content
        if raw_output is not None:
            update["rawOutput"] = raw_output
        self.update(update)
        if status in ("completed", "failed"):
            self.open_calls.discard(call_id)

    def fail_open_calls(self, reason: str, keep: set[str] | None = None) -> None:
        for call_id in sorted(self.open_calls - (keep or set())):
            self.finish(call_id, "failed", [text_content(reason)])

    def on_model_event(self, event: Any, tools: dict[str, ToolSpec]) -> None:
        if isinstance(event, PartStartEvent):
            part = event.part
            if isinstance(part, TextPart):
                if part.content:
                    self.reply_text = True
                    self.message(part.content)
            elif isinstance(part, ThinkingPart):
                if part.content:
                    self.thought(part.content)
            elif isinstance(part, ToolCallPart):
                spec = tools.get(part.tool_name)
                self.tool_started(part.tool_call_id, part.tool_name, spec.command.name if spec is not None else "")
            elif isinstance(part, CompactionPart):
                self.status("compaction", "The earlier conversation was summarized to make room.")
        elif isinstance(event, PartDeltaEvent):
            delta = event.delta
            if isinstance(delta, TextPartDelta) and delta.content_delta:
                self.reply_text = True
                self.message(delta.content_delta)
            elif isinstance(delta, ThinkingPartDelta) and delta.content_delta:
                self.thought(delta.content_delta)

    def on_tool_event(self, event: Any) -> None:
        if isinstance(event, FunctionToolResultEvent):
            part = event.part
            if part.tool_call_id in self.open_calls:
                # A call that never reached the toolset: an unknown tool, or an
                # input that is not a JSON object.
                text = part.model_response_str(wrap_if_error=False)
                self.finish(part.tool_call_id, "failed", [text_content(pane_text(scrub(text)))])


def text_content(text: str) -> dict:
    return {"type": "content", "content": {"type": "text", "text": text}}


def pane_text(text: str) -> str:
    return text if len(text) <= MAX_PANE_TEXT else text[:MAX_PANE_TEXT] + "\n[cut]"


def describe_call(command: str, args: Any) -> str:
    try:
        pretty = json.dumps(args, indent=2, sort_keys=True, ensure_ascii=False)
    except (TypeError, ValueError):
        pretty = repr(args)
    return pane_text(f"{command}\n{pretty}")


def title(command: str, args: Any) -> str:
    if isinstance(args, dict):
        for key in ("id", "name", "panel", "path"):
            value = args.get(key)
            if isinstance(value, str) and value:
                return f"{command} {value[:64]}"
    return command
