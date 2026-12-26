"""Classify provider failures and calculate the delay for a retry."""

from __future__ import annotations

import random

from pydantic_ai.exceptions import (
    ModelAPIError,
    ModelAuthenticationError,
    ModelConnectionError,
    ModelNotFoundError,
    ModelQuotaExceededError,
    ModelRateLimitError,
    ModelRequestRejectedError,
    ModelServerError,
    ModelTimeoutError,
    ModelUnavailableError,
)

from caliper._codes_gen import (
    AGENT_API_ERROR,
    AGENT_BAD_REQUEST,
    AGENT_BILLING,
    AGENT_FORBIDDEN,
    AGENT_INTERNAL,
    AGENT_KEY_REJECTED,
    AGENT_MODEL_UNAVAILABLE,
    AGENT_REQUEST_TOO_LARGE,
)

from .keyguard import scrub
from .provider import AgentError, Retry

MAX_BACKOFF_S = 30.0
MAX_ERROR_TEXT = 500


def error_message(error: BaseException) -> str:
    """The provider's own error message, scrubbed and bounded."""
    body = getattr(error, "body", None)
    message = None
    if isinstance(body, dict):
        err = body.get("error")
        if isinstance(err, dict) and isinstance(err.get("message"), str):
            message = err["message"]
        elif isinstance(body.get("message"), str):
            message = body["message"]
    if message is None:
        message = getattr(error, "message", None) or str(error)
    return scrub(str(message)).strip()[:MAX_ERROR_TEXT]


def classify(error: BaseException, service: str, model_id: str) -> Retry:
    """A Retry for a failure worth another attempt; raises AgentError for one that is not.

    The order follows Pydantic AI's error categories: authentication, quota,
    the status errors that retrying cannot fix, then rate limits, unavailable
    and server errors, and connection errors.
    """
    status = getattr(error, "status_code", None)
    detail = error_message(error)
    if isinstance(error, ModelAuthenticationError) or status == 401:
        raise AgentError(AGENT_KEY_REJECTED,
                         f"{service} did not accept the API key (HTTP 401). "
                         "Check or replace the key in the agent pane's settings.", rpc_code=-32000,
                         data={"http_status": 401})
    if isinstance(error, ModelQuotaExceededError) or status == 402:
        raise AgentError(AGENT_BILLING, f"{service} refused the request for billing reasons: {detail}",
                         data={"http_status": status})
    if status == 403:
        raise AgentError(AGENT_FORBIDDEN, f"{service} refused the request for this key (HTTP 403): {detail}",
                         data={"http_status": 403})
    if isinstance(error, ModelNotFoundError) or status == 404:
        raise AgentError(AGENT_MODEL_UNAVAILABLE,
                         f"The model {model_id} is not available (HTTP 404): {detail}", data={"http_status": 404})
    if status == 413:
        raise AgentError(AGENT_REQUEST_TOO_LARGE,
                         "The conversation is too large for one request (HTTP 413). Start a new session.",
                         data={"http_status": 413})
    retry_after = getattr(error, "retry_after", None)
    if isinstance(error, ModelRateLimitError) or status == 429:
        return Retry("rate_limit", "is rate limited (HTTP 429)", 429, retry_after)
    if isinstance(error, (ModelUnavailableError, ModelServerError)) or status in (408, 409) or (
            isinstance(status, int) and status >= 500):
        what = f"answered HTTP {status}" if status else "reported an error"
        kind = getattr(error, "provider_error_type", None)
        if getattr(error, "in_stream", False) and kind:
            what = f"reported {kind} during the reply"
        return Retry("server", what, status, retry_after)
    if isinstance(error, ModelTimeoutError):
        return Retry("connection", "did not answer in time")
    if isinstance(error, ModelConnectionError):
        return Retry("connection", "could not be reached")
    if isinstance(error, ModelRequestRejectedError) or status == 400:
        raise AgentError(AGENT_BAD_REQUEST, f"{service} refused the request (HTTP 400): {detail}",
                         data={"http_status": 400})
    if isinstance(error, ModelAPIError):
        raise AgentError(AGENT_API_ERROR, f"{service} answered with an error: {detail}",
                         data={"http_status": status})
    raise AgentError(AGENT_INTERNAL, f"The request failed: {type(error).__name__}: {detail}")


def backoff(kind: str, attempt: int, scale: float) -> float:
    base = {"connection": 1.0, "server": 2.0, "rate_limit": 5.0}.get(kind, 2.0)
    delay = min(MAX_BACKOFF_S, base * (2 ** (attempt - 1)))
    return delay * random.uniform(0.75, 1.25) * scale
