"""Review general tool calls and match each approval to its original text."""

from __future__ import annotations

import json
from collections.abc import Callable
from typing import Any

from pydantic_ai.exceptions import ToolFailed

from caliper._codes_gen import AGENT_DENIED, COMMAND_NEEDS_APPROVAL

from . import _commands_gen as commands
from ._pane_events import CANCELLED, AcpSink, describe_call, pane_text, text_content, title
from ._session_state import (
    REVIEW_BLUEPRINT_CHANGES,
    REVIEW_DESTRUCTIVE_ONLY,
    SessionState,
)
from ._tool_result import diff_content, report
from .acp import Connection, PeerClosed, RpcError
from .caliper_api import CaliperApi, follow_job
from .keyguard import scrub
from .tools import PREVIEW_ARG, Command, acp_tool_kind


class ToolReview:
    """Keep the review decision and original blueprint text for this turn."""

    def __init__(self, conn: Connection, api: CaliperApi, session: SessionState, sink: AcpSink) -> None:
        self._conn = conn
        self._api = api
        self.session = session
        self._sink = sink
        # What Caliper asks the person itself (review.status), read once per turn.
        self._app_review: tuple[bool, bool] | None = None
        # ACP needs the original text to display an edit when the agent
        # reads its result later in this turn. The session owns the decision.
        self._edit_bases: dict[str, tuple[str, str]] = {}

    def reset(self) -> None:
        self._app_review = None
        self._edit_bases.clear()

    async def run_tool(
        self, command: Command, args: dict, call_id: str, group: str, cancel: Callable[[], None]
    ) -> Any:
        sink = self._sink
        previewable = command.previewable and args.get(PREVIEW_ARG) is not True
        # When Caliper asks the person, the sidecar must not ask twice.
        app_edits, app_destructive = (await self._app_reviews(group)) if previewable or command.destructive \
            else (False, False)
        own_review = previewable and self.session.review == REVIEW_BLUEPRINT_CHANGES and not app_edits
        before = await self._api.blueprint_text() if previewable else None

        preview_diff: str | None = None
        if own_review:
            preview = await self._api.call(command.name, {**args, PREVIEW_ARG: True}, group)
            if not preview.ok:
                # The change itself is refused; the real call would be too.
                sink.finish(call_id, "failed", [text_content(pane_text(preview.text))],
                            raw_output={"error": preview.error_code})
                raise ToolFailed(scrub(preview.text))
            diff = preview.result.get("diff") if isinstance(preview.result, dict) else None
            preview_diff = diff if isinstance(diff, str) else None
        # A preview that changes nothing needs no approval.
        ask = (command.destructive and not app_destructive) or (own_review and preview_diff != "")
        if ask:
            decision = await self._ask(call_id, command, args, before, preview_diff)
            if decision == "cancelled":
                sink.finish(call_id, "failed", [text_content(CANCELLED)])
                cancel()
                raise ToolFailed("Cancelled by the user.")
            if decision == "rejected":
                sink.finish(call_id, "failed", [text_content("Denied by the user.")])
                raise ToolFailed(json.dumps({"error": {
                    "code": AGENT_DENIED,
                    "message": "The user denied this call. Do not try it again in another form; "
                               "say what you wanted to do and ask how to go on."}}))

        sink.update({"sessionUpdate": "tool_call_update", "toolCallId": call_id, "status": "in_progress"})
        out = await self._api.call(command.name, args, group)
        if out.error_code == COMMAND_NEEDS_APPROVAL:
            request = json.loads(out.text)
            approval = request["error"]["approval"]
            if before is not None:
                self._edit_bases[approval] = before
            # The tool returned an ID. A failed call would invite a retry
            # and create a second card for the same edit.
            sink.finish(call_id, "completed", [text_content(pane_text(out.text))], raw_output=request)
            return scrub(out.text)
        if command.name == "approval.result" and out.ok:
            before = self._edit_bases.pop(args["approval"], None)
            previewable = before is not None
        out = await follow_job(self._api, out)
        return await report(sink, self._api, self.session, call_id, out, before, previewable)

    async def _app_reviews(self, group: str) -> tuple[bool, bool]:
        """Whether Caliper itself holds this sidecar's blueprint edits and its destructive
        commands for the person, from `review.status`, read once per turn. An app
        without that command, or an answer without the fields, holds neither, and
        the sidecar asks as before."""
        if self._app_review is None:
            request = commands.review_status()
            out = await self._api.call(request.name, request.args, group)
            if out.ok and isinstance(out.result, dict):
                result: commands.ReviewStatusResult = out.result
                self._app_review = (result.get("blueprint_edits") is True, result.get("destructive") is True)
            else:
                self._app_review = (False, False)
        return self._app_review

    async def _ask(self, call_id: str, command, args: dict, before: tuple[str, str] | None,
                   preview_diff: str | None) -> str:
        """Sends session/request_permission; returns allowed, rejected or cancelled."""
        content = [text_content(describe_call(command.name, args))]
        shown = diff_content(self.session.cwd, before, preview_diff)
        if shown is not None:
            content.insert(0, shown)
        if command.destructive:
            options = [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                       {"optionId": "reject", "name": "Deny", "kind": "reject_once"}]
        else:
            options = [{"optionId": "allow", "name": "Allow", "kind": "allow_once"},
                       {"optionId": "allow-session", "name": "Allow blueprint changes for this session",
                        "kind": "allow_always"},
                       {"optionId": "reject", "name": "Deny", "kind": "reject_once"}]
        tool_call = {"toolCallId": call_id, "title": title(command.name, args), "kind": acp_tool_kind(command),
                     "status": "pending", "rawInput": args, "content": content}
        try:
            answer = await self._conn.request("session/request_permission",
                                              {"sessionId": self.session.id, "toolCall": tool_call,
                                               "options": options})
        except (RpcError, PeerClosed):
            return "rejected"
        outcome = answer.get("outcome") if isinstance(answer, dict) else None
        if not isinstance(outcome, dict) or outcome.get("outcome") != "selected":
            return "cancelled"
        kinds = {o["optionId"]: o["kind"] for o in options}
        kind = kinds.get(outcome.get("optionId"))
        if kind == "allow_always":
            self.session.set_review(REVIEW_DESTRUCTIVE_ONLY)
            return "allowed"
        if kind == "allow_once":
            return "allowed"
        return "rejected"
