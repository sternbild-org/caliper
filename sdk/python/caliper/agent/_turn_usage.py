"""Count model requests and tokens for one turn on the event loop."""

from __future__ import annotations

import json
import logging
from dataclasses import dataclass, field

from pydantic_ai.messages import ModelResponse

log = logging.getLogger("caliper.agent.loop")


@dataclass
class TurnUsage:
    """The token counts of one turn, as the pane and the usage log see them."""

    requests: int = 0
    input_tokens: int = 0
    output_tokens: int = 0
    cache_creation_input_tokens: int = 0
    cache_read_input_tokens: int = 0
    per_request: list[dict] = field(default_factory=list)

    def record(self, response: ModelResponse, model_id: str, usage_log: str | None,
               session_id: str, turn: int) -> int:
        """Count the reply and return the prompt size from the provider."""
        counts = usage_counts(response)
        model = response.model_name or model_id
        self.add(counts, model)
        if usage_log:
            # Token counts only, for the manual check of prompt caching; no content.
            line = json.dumps({"session": session_id, "turn": turn, "model": model, **counts},
                              sort_keys=True)
            try:
                with open(usage_log, "a", encoding="utf-8") as f:
                    f.write(line + "\n")
            except OSError:
                log.warning("the usage log cannot be written")
        return counts["input_tokens"]

    def add(self, counts: dict, model: str) -> None:
        """Record one reply on the event loop."""
        self.requests += 1
        self.input_tokens += counts["input_tokens"]
        self.output_tokens += counts["output_tokens"]
        self.cache_creation_input_tokens += counts["cache_creation_input_tokens"]
        self.cache_read_input_tokens += counts["cache_read_input_tokens"]
        self.per_request.append({**counts, "model": model})

    def as_dict(self) -> dict:
        return {"requests": self.requests, "input_tokens": self.input_tokens, "output_tokens": self.output_tokens,
                "cache_creation_input_tokens": self.cache_creation_input_tokens,
                "cache_read_input_tokens": self.cache_read_input_tokens, "per_request": list(self.per_request)}


def usage_counts(response: ModelResponse) -> dict:
    """A reply's token counts in the Claude API's names, from Pydantic AI's usage."""
    usage = response.usage
    details = usage.details or {}
    return {
        "input_tokens": int(details.get("input_tokens", usage.input_tokens) or 0),
        "output_tokens": int(details.get("output_tokens", usage.output_tokens) or 0),
        "cache_creation_input_tokens": int(details.get("cache_creation_input_tokens", usage.cache_write_tokens) or 0),
        "cache_read_input_tokens": int(details.get("cache_read_input_tokens", usage.cache_read_tokens) or 0),
    }
