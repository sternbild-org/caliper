"""Build a reusable agent graph that takes the active turn for each run."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Protocol

from pydantic_ai import Agent
from pydantic_ai.capabilities import AbstractCapability

from ._inline_turn import InlineTurn
from ._model_request import ModelRequest
from .tools import ToolSpec
from .toolset import CaliperToolset


class PromptTurn(Protocol):
    """The parts of a turn that the request hooks and toolsets use."""

    request: ModelRequest
    inline: InlineTurn

    async def run_tool(self, spec: ToolSpec, args: dict, ctx: Any) -> Any: ...


@dataclass
class TurnDeps:
    """The `deps` of a Pydantic AI run: the turn that runs it."""

    runner: PromptTurn

    @property
    def strict(self) -> bool:
        return self.runner.request.session.strict


@dataclass
class CaliperHooks(AbstractCapability[TurnDeps]):
    """Delegate each model request to the active turn."""

    @classmethod
    def get_serialization_name(cls) -> str | None:
        return None

    async def prepare_model_request(self, ctx, request_context):
        ctx.deps.runner.request.prepare(request_context)
        return request_context

    async def on_model_request_error(self, ctx, *, request_context, error):
        return await ctx.deps.runner.request.on_error(request_context, error)


def build_agent(tools: list[ToolSpec], system_prompt: str, extra_toolsets: list | None = None) -> Agent:
    """One agent per sidecar for the general role, and one per tool scope for the
    widget role: the system prompt and the tools never change, so the cached
    prefix stays the same; the model and its settings come per run."""
    from .cli import disable_banner

    disable_banner()
    return Agent(
        output_type=str | None,  # a reply with only thinking ends the turn too
        instructions=system_prompt,
        deps_type=TurnDeps,
        toolsets=[CaliperToolset(tools), *(extra_toolsets or [])],
        capabilities=[CaliperHooks()],
        retries={"tools": 50, "output": 2},
        defer_model_check=True,
        name="caliper-agent",
    )
