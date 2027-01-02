"""Show a tool result in the pane and return its content to the model."""

from __future__ import annotations

import base64
import posixpath
from pathlib import PurePosixPath
from typing import Any, Never

from pydantic_ai import BinaryContent
from pydantic_ai.exceptions import ToolFailed

from ._pane_events import AcpSink, pane_text, text_content
from ._session_state import SessionState
from .caliper_api import CaliperApi, ToolOutput
from .keyguard import scrub
from .toolset import invalid_json
from .udiff import apply_unified_diff

INVALID_ARGUMENTS = "Not run: {problem}"


def invalid_arguments(sink: AcpSink, call_id: str, args: dict, problem: str) -> Never:
    """Give the pane and the model the same reason for the failed call."""
    sink.finish(call_id, "failed", [text_content(INVALID_ARGUMENTS.format(problem=problem))])
    raise ToolFailed(invalid_json(args, problem))


def _diff_path(cwd: str, relative: str) -> str:
    """An absolute path under the session's folder for a blueprint diff."""
    rel = PurePosixPath(relative.replace("\\", "/"))
    parts = [p for p in rel.parts if p not in ("", ".", "..", "/")]
    return posixpath.join(cwd, *parts) if parts else posixpath.join(cwd, "open.blueprint.toml")


def diff_content(cwd: str, before: tuple[str, str] | None, diff: str | None) -> dict | None:
    """The change as an ACP diff (old and new text), else as the unified diff in a text block."""
    if not isinstance(diff, str) or diff == "":
        return None
    if before is not None:
        after = apply_unified_diff(before[0], diff)
        if after is not None:
            return {"type": "diff", "path": _diff_path(cwd, before[1]), "oldText": before[0],
                    "newText": after}
    return text_content(pane_text("```diff\n" + diff.rstrip("\n") + "\n```"))


async def report(
    sink: AcpSink,
    api: CaliperApi,
    session: SessionState,
    call_id: str,
    out: ToolOutput,
    before: tuple[str, str] | None,
    previewable: bool,
) -> Any:
    """Finish the pane call and return the text and optional image for the model."""
    content: list[dict] = []
    if out.ok and previewable and before is not None:
        result = out.result if isinstance(out.result, dict) else {}
        if "response" in result:
            # Only the approved edit can supply a diff. A denial must
            # never show unrelated changes made during review.
            diff = result["response"].get("result", {}).get("diff", "")
        else:
            diff = result.get("diff")
        shown = diff_content(session.cwd, before, diff) if isinstance(diff, str) else None
        if shown is None and not isinstance(diff, str):
            # An app whose commands return no diff: compare the blueprint before and after.
            widget = session.widget
            after = await api.blueprint_text(widget.preview if widget is not None else "")
            if after is not None and after[0] != before[0]:
                shown = {"type": "diff", "path": _diff_path(session.cwd, after[1]),
                         "oldText": before[0], "newText": after[0]}
        if shown is not None:
            content.append(shown)
    content.append(text_content(pane_text(out.text)))
    if out.png is not None:
        content.append({"type": "content", "content": {"type": "image", "mimeType": "image/png",
                                                       "data": base64.b64encode(out.png).decode("ascii")}})
    raw = out.result if out.ok else {"error": out.error_code}
    sink.finish(call_id, "completed" if out.ok else "failed", content, raw_output=raw)
    # Workspace data could hold a secret; the model never sees one.
    text = scrub(out.text)
    if not out.ok:
        raise ToolFailed(text)
    if out.png is not None:
        return [text, BinaryContent(data=out.png, media_type="image/png")]
    return text
