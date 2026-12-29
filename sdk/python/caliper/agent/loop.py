"""Drive one prompt through the agent graph and return its ACP stop reason.

The turn streams each request. It checks the reply before any tool runs.
A refusal restores the prior history. An incomplete reply closes its tool
calls with an error. A completed reply can start tools in sequence.

The active task owns cancellation until the graph run starts. The run then
handles cancellation, and the turn closes any calls that the pane still shows.
"""

from __future__ import annotations

__all__ = [
    "CONTEXT_RESERVE_MAX",
    "REFUSAL_TEXT",
    "RequestSize",
    "SessionState",
    "TurnRunner",
    "build_agent",
    "classify",
    "close_tool_calls",
    "estimate_prompt_tokens",
    "request_size",
]

import asyncio
from typing import Any

from pydantic_ai import Agent, UsageLimitExceeded, UsageLimits
from pydantic_ai.exceptions import (
    ModelAPIError,
    RunCancelled,
    ToolFailed,
    UnexpectedModelBehavior,
)
from pydantic_ai.messages import ModelMessage, ModelResponse

from caliper._codes_gen import AGENT_MODEL_ERROR, AGENT_STREAM_INTERRUPTED

from ._agent_graph import TurnDeps, build_agent
from ._context_estimate import RequestSize, estimate_prompt_tokens, request_size
from ._inline_turn import InlineTurn
from ._model_request import ModelRequest, NoTools
from ._pane_events import CANCELLED, AcpSink, text_content, title
from ._provider_errors import classify
from ._request_context import CONTEXT_RESERVE_MAX, ContextFull
from ._session_state import SessionState
from ._tool_review import ToolReview
from ._turn_history import close_tool_calls, unrun_commands, without_unfinished_reply
from ._turn_usage import TurnUsage
from .acp import Connection
from .caliper_api import CaliperApi
from .keyguard import scrub
from .provider import AgentError, Provider
from .schema import drop_null_optionals, validate
from .tools import ToolSpec, acp_tool_kind
from .toolset import invalid_json

MAX_REQUESTS_PER_TURN = 50
# What the pane shows when the model declines a request. A refusal can be a
# false positive (machine learning in the physical sciences touches chemistry,
# biology and security data), so it is neutral and offers three ways forward.
REFUSAL_TEXT = ("The model declined this request. You can rephrase it, try it again, or switch to another "
                "model or provider, such as a local model.")
REFUSAL_CHANGES_STAY = " Changes this turn already made in Caliper stay; you can undo them in the app."


class TurnRunner:
    """Keep the active graph run, cancellation request and command group for one prompt."""

    def __init__(self, conn: Connection, provider: Provider, agent: Agent, api: CaliperApi,
                 tools: dict[str, ToolSpec], session: SessionState, usage_log: str | None = None) -> None:
        self._provider = provider
        self._agent = agent
        self._tools = tools
        self.session = session
        self._usage_log = usage_log
        self._sink = AcpSink(conn, session.id)
        self.request = ModelRequest(session, provider, self._sink)
        self.usage = TurnUsage()
        self._run = None
        self._task: asyncio.Task | None = None
        self.cancel_requested = False
        self._group = ""
        self._review = ToolReview(conn, api, session, self._sink)
        self.inline = InlineTurn(session, api, self._sink)

    def cancel(self) -> None:
        """Stops whatever runs: the stream, a tool call, a permission request or a retry delay."""
        self.cancel_requested = True
        if self._run is not None:
            self._run.cancel()
        elif self._task is not None and not self._task.done():
            self._task.cancel()

    async def run(self, prompt: Any) -> str:
        """Runs the turn and returns its ACP stop reason. AgentError ends it with an error.

        `prompt` is the user prompt as Pydantic AI takes it: a string, or a list of
        strings and images (widget.prompt_content)."""
        s = self.session
        self._group = s.begin_turn()
        self._review.reset()
        self._task = asyncio.current_task()
        model_id = s.settings.model
        caps = self._provider.capabilities(model_id)
        if not caps.tools:
            self.request.say_no_tools(model_id)
            return "end_turn"
        before = list(s.history)
        user_prompt = s.prompt(prompt)
        messages: list[ModelMessage] = before
        settings = self._provider.model_settings(s.settings, strict=s.strict, role=s.role)
        if s.widget is not None:
            limits, settings = self.inline.options(settings)
        else:
            limits = UsageLimits(request_limit=MAX_REQUESTS_PER_TURN)
        try:
            async with self._agent.iter(
                    user_prompt,
                    message_history=before,
                    model=self._provider.model(model_id),
                    model_settings=settings,
                    deps=TurnDeps(self),
                    usage_limits=limits,
            ) as run:
                self._run = run
                if self.cancel_requested:
                    run.cancel()
                async for node in run:
                    if Agent.is_model_request_node(node):
                        self._sink.begin_request()
                        async with node.stream(run.ctx) as stream:
                            async for event in stream:
                                self._sink.on_model_event(event, self._tools)
                    elif Agent.is_call_tools_node(node):
                        stop = self._on_reply(node.model_response, model_id)
                        if stop == "refusal":
                            s.keep(before)  # the prompt and everything after it leave the history
                            return "refusal"
                        if stop == "max_tokens":
                            s.close_calls(
                                run.all_messages(),
                                "Not run: the reply was cut off at the output limit.",
                            )
                            return "max_tokens"
                        async with node.stream(run.ctx) as tool_stream:
                            async for event in tool_stream:
                                self._sink.on_tool_event(event)
                        if self.inline.handoff_info is not None:
                            break  # the request goes to the side chat; no further request
                messages = run.all_messages()
            s.keep(messages)
            return "end_turn"
        except RunCancelled as exc:
            s.close_calls(
                without_unfinished_reply(exc.all_messages()),
                "Cancelled by the user before it finished.",
            )
            self._sink.fail_open_calls(CANCELLED)
            return "cancelled"
        except asyncio.CancelledError:
            if self._run is not None:
                s.close_calls(
                    without_unfinished_reply(self._run.all_messages()),
                    "Cancelled by the user before it finished.",
                )
            self._sink.fail_open_calls(CANCELLED)
            return "cancelled"
        except UsageLimitExceeded:
            sent = without_unfinished_reply(self._run.all_messages())
            pending = unrun_commands(sent, self._tools)
            s.close_calls(sent, "Not run: the turn reached its limit of model requests.")
            self._sink.fail_open_calls("Not run: the turn reached its limit.")
            self.inline.reach_limit(pending)
            if s.widget is None:
                self._sink.status("limit", f"The turn stopped after {MAX_REQUESTS_PER_TURN} model requests.")
            return "max_turn_requests"
        except NoTools:
            s.keep(before)
            self._sink.fail_open_calls("Not run.")
            self.request.say_no_tools(model_id)
            return "end_turn"
        except ContextFull as exc:
            # Nothing was sent: the turn keeps what ran, with every open call closed.
            sent = self._run.all_messages() if self._run is not None else before
            s.close_calls(
                without_unfinished_reply(sent),
                "Not run: the conversation no longer fits the model's context.",
            )
            self._sink.fail_open_calls("Not run: the conversation no longer fits the model's context.")
            self.inline.reach_limit()
            self.request.say_context_full(model_id, exc)
            # A limit, as a reply cut off at the output limit: the chat and the
            # ⌘K prompt show LIMIT, not a finished turn.
            return "max_tokens"
        except AgentError:
            self._keep_failed_turn()
            raise
        except ModelAPIError as exc:
            # A failure after the pane saw part of the reply: Pydantic AI does not
            # retry it, and neither does the turn, since a retried reply would
            # repeat what the pane already shows.
            self._keep_failed_turn()
            retry = classify(exc, self._provider.name, model_id)
            raise AgentError(AGENT_STREAM_INTERRUPTED,
                             f"The reply broke off because {self._provider.name} {retry.text}. "
                             "Send the prompt again to retry.", retryable=True,
                             data={"http_status": retry.http_status}) from None
        except UnexpectedModelBehavior as exc:
            self._keep_failed_turn()
            raise AgentError(AGENT_MODEL_ERROR, f"The model's reply could not be used: {scrub(str(exc))[:500]}")
        finally:
            self._run = None

    def _keep_failed_turn(self) -> None:
        if self._run is not None:
            self.session.close_calls(
                without_unfinished_reply(self._run.all_messages()),
                "Not run: the turn failed.",
            )
        self._sink.fail_open_calls("Not run: the turn failed.")

    def _on_reply(self, response: ModelResponse, model_id: str) -> str | None:
        """Accounts for a finished reply and says whether the turn stops before its tools."""
        input_tokens = self.usage.record(response, model_id, self._usage_log, self.session.id, self.session.turns)
        self.session.context.count_prompt(input_tokens)
        details = response.provider_details or {}
        if response.finish_reason == "content_filter":
            self._sink.fail_open_calls("Not run: the model declined the request.")
            text = REFUSAL_TEXT + (REFUSAL_CHANGES_STAY if self.usage.requests > 1 else "")
            # The provider's category and explanation travel in `_meta` for the
            # record; the text names neither.
            self._sink.status("refusal", text, category=details.get("refusal_category"),
                              explanation=details.get("refusal"), turn_removed=True)
            return "refusal"
        if response.finish_reason == "length":
            self._sink.fail_open_calls("Not run: the reply was cut off at the output limit.")
            return "max_tokens"
        return None

    async def run_tool(self, spec: ToolSpec, args: dict, ctx: Any) -> Any:
        """One tool call, from `CaliperToolset.call_tool`. Returns what the model
        reads; raises ToolFailed for an error result."""
        sink = self._sink
        call_id = ctx.tool_call_id or ""
        group = self._group
        command = spec.command
        sink.tool_started(call_id, spec.name, command.name)
        # As the command layer reads it: a null or blank string on an optional
        # argument whose schema excludes it is the argument left out.
        args, _ = drop_null_optionals(args, command.args)
        problem = validate(args, command.args)
        sink.update({"sessionUpdate": "tool_call_update", "toolCallId": call_id,
                     "title": title(command.name, args), "kind": acp_tool_kind(command), "rawInput": args})
        if problem:
            # Treated like invalid JSON: not run, and the model sees what it sent.
            sink.finish(call_id, "failed", [text_content(f"Not run: {problem}")])
            raise ToolFailed(invalid_json(args, problem))
        if self.session.widget is not None:
            return await self.inline.run_tool(self.session.widget, spec, args, call_id, group)

        return await self._review.run_tool(command, args, call_id, group, self.cancel)
