"""Check that each call has one result after cancellation."""

from pydantic_ai.messages import (
    ModelRequest,
    ModelResponse,
    ToolCallPart,
    ToolReturnPart,
)

from caliper.agent._turn_history import close_tool_calls


def test_tool_calls_without_results_are_closed():
    call = ToolCallPart(tool_name="a", args="{}", tool_call_id="c1")
    call2 = ToolCallPart(tool_name="b", args="{}", tool_call_id="c2")
    history = [ModelRequest(parts=[]), ModelResponse(parts=[call, call2])]
    out = close_tool_calls(history, "Cancelled.")
    [closing] = out[2:]
    assert isinstance(closing, ModelRequest)
    results = []
    for part in closing.parts:
        assert isinstance(part, ToolReturnPart)
        results.append((part.tool_call_id, part.outcome, part.content))
    assert results == [("c1", "failed", "Cancelled."), ("c2", "failed", "Cancelled.")]
    partial = history + [ModelRequest(parts=[ToolReturnPart(tool_name="a", content="ok", tool_call_id="c1")],
                                      state="interrupted")]
    out = close_tool_calls(partial, "Cancelled.")
    last = out[-1]
    assert isinstance(last, ModelRequest) and last.state == "complete"
    first, second = last.parts
    assert isinstance(first, ToolReturnPart) and first.tool_call_id == "c1"
    assert isinstance(second, ToolReturnPart) and second.tool_call_id == "c2"
    assert close_tool_calls(out, "again") == out
    assert close_tool_calls([], "x") == []
