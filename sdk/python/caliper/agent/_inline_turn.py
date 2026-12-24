"""Track the edits and result of one inline chat turn on the event loop."""

from __future__ import annotations

import json
from typing import Any

from pydantic_ai import UsageLimits
from pydantic_ai.exceptions import ToolFailed

from caliper._codes_gen import AGENT_OUT_OF_SCOPE

from ._pane_events import AcpSink, text_content
from ._session_state import SessionState
from ._tool_result import report
from .caliper_api import CaliperApi, follow_job
from .inline_chat import (
    HANDOFF_KINDS,
    MAX_HANDOFF_REASON,
    WIDGET_MAX_TOKENS,
    WIDGET_MAX_TOOL_CALLS,
)
from .inline_chat import WidgetSpec as InlineSpec
from .keyguard import scrub
from .tools import PREVIEW_ARG, ToolSpec
from .toolset import invalid_json


def widget_limit_text(max_requests: int, edits: list[str], pending: list[str]) -> str:
    """The reply of a widget prompt that reached its limit: the change is not finished, what the preview holds, and
    the edit that was next, where the last reply named one."""
    before = f", before {pending[0]}" if pending else ""
    limit = "1 model request" if max_requests == 1 else f"{max_requests} model requests"
    if not edits:
        return (f"The agent stopped at its limit of {limit}{before}, without a change. Refine the request to try "
                "again, or ask in the side chat.")
    count = "1 edit" if len(edits) == 1 else f"{len(edits)} edits"
    return (f"The change is not finished: the agent stopped at its limit of {limit} after {count} "
            f"({', '.join(edits)}){before}. Accept applies the edits shown, or Refine lets it finish.")


class InlineTurn:
    """Track the preview edits, handoff and limit result for one inline chat turn."""

    def __init__(self, session: SessionState, api: CaliperApi, sink: AcpSink) -> None:
        self.session = session
        self._api = api
        self._sink = sink
        # A widget session's outcome: the edits that stacked on its preview this
        # turn, and the handoff the model asked for.
        self.widget_edits = 0
        self.widget_edit_names: list[str] = []   # the commands of those edits, in order
        self.handoff_info: dict | None = None
        self.limit_reached = False

    def options(self, settings: dict) -> tuple[UsageLimits, dict]:
        limits = UsageLimits(request_limit=self.session.widget_max_requests, tool_calls_limit=WIDGET_MAX_TOOL_CALLS)
        settings = {**settings, "max_tokens": min(int(settings.get("max_tokens") or WIDGET_MAX_TOKENS),
                                                  WIDGET_MAX_TOKENS)}
        return limits, settings

    def reach_limit(self, pending: list[str] | None = None) -> None:
        self.limit_reached = True
        if self.session.widget is not None and pending is not None:
            # The card's reply says that the change is not finished, what it
            # holds, and the edit that was next where the reply named one.
            text = widget_limit_text(self.session.widget_max_requests, self.widget_edit_names, pending)
            self._sink.status("limit", text, max_requests=self.session.widget_max_requests,
                              max_tool_calls=WIDGET_MAX_TOOL_CALLS, edits=list(self.widget_edit_names),
                              next=pending[0] if pending else None)
            self._sink.message(("\n\n" if self._sink.reply_text else "") + text)

    async def run_tool(self, widget: InlineSpec, spec: ToolSpec, args: dict, call_id: str, group: str) -> Any:
        """One call of a widget session: inside the scope only, with the preview's
        header, and an edit without `dry_run`, so it stacks on the preview."""
        sink = self._sink
        command = spec.command
        if command.name not in widget.scope:
            # The session's agent offers only the scope's tools; this guards the
            # call path itself, whatever the model names.
            sink.finish(call_id, "failed", [text_content("Not run: the command is outside this target's scope.")])
            raise ToolFailed(json.dumps({"error": {
                "code": AGENT_OUT_OF_SCOPE,
                "message": f"{command.name} is not one of this widget session's tools. Use the handoff tool when "
                           "the request needs more than this target."}}))
        if self.handoff_info is not None:
            sink.finish(call_id, "failed", [text_content("Not run: the request was handed to the side chat.")])
            raise ToolFailed("Not run: the request was handed to the side chat.")
        args = {k: v for k, v in args.items() if k != PREVIEW_ARG}
        edit = command.previewable
        before = await self._api.blueprint_text(widget.preview) if edit else None
        sink.update({"sessionUpdate": "tool_call_update", "toolCallId": call_id, "status": "in_progress"})
        out = await self._api.call(command.name, args, group, widget.preview)
        out = await follow_job(self._api, out)
        if out.ok and edit and isinstance(out.result, dict) and out.result.get("applied") is True \
                and out.result.get("diff"):
            self.widget_edits += 1
            self.widget_edit_names.append(command.name)
        return await report(sink, self._api, self.session, call_id, out, before, edit)

    async def handoff(self, args: dict, ctx: Any) -> str:
        """The `handoff` tool: records why the request belongs to the side chat; the
        turn ends after this reply's calls."""
        call_id = ctx.tool_call_id or ""
        sink = self._sink
        sink.tool_started(call_id, "handoff")
        kind = args.get("kind")
        reason = args.get("reason")
        if kind not in HANDOFF_KINDS or not isinstance(reason, str) or not reason.strip() or set(args) - {
                "kind", "reason"}:
            problem = f"kind must be one of {', '.join(HANDOFF_KINDS)} and reason one sentence"
            sink.finish(call_id, "failed", [text_content(f"Not run: {problem}")])
            raise ToolFailed(invalid_json(args, problem))
        reason = scrub(" ".join(reason.split()))[:MAX_HANDOFF_REASON]
        self.handoff_info = {"kind": kind, "reason": reason}
        sink.update({"sessionUpdate": "tool_call_update", "toolCallId": call_id, "title": "Ask in chat",
                     "kind": "other", "rawInput": {"kind": kind, "reason": reason}})
        sink.finish(call_id, "completed", [text_content(reason)], raw_output=self.handoff_info)
        sink.status("handoff", f"This request belongs in the side chat: {reason}", category=kind, reason=reason)
        return "Handed to the side chat; the person can ask there. The turn ends now."

    def outcome(self) -> dict | None:
        """The `_meta.caliper.widget` of the prompt's answer, for a widget session."""
        widget = self.session.widget
        if widget is None:
            return None
        return {"preview": widget.preview, "edits": self.widget_edits, "handoff": self.handoff_info,
                "limit": self.limit_reached}
