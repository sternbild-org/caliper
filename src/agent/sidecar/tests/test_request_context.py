"""Check that the model count applies to the request that produced it."""

from caliper.agent._context_estimate import RequestSize
from caliper.agent._request_context import RequestContext


def test_missing_usage_keeps_the_previous_measurement():
    context = RequestContext()
    first = RequestSize(text=8)
    second = RequestSize(text=16)
    context.estimate(first, None)
    context.count_prompt(11)
    estimate = context.estimate(second, 100)
    assert estimate == 11 + RequestSize(text=second.text - first.text).tokens()
    context.count_prompt(0)
    assert context.estimate(second, 100) == estimate
