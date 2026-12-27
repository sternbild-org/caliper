"""Check the totals and the order of the replies in a turn."""

from caliper.agent._turn_usage import TurnUsage


def test_usage_keeps_each_reply_and_sums_all_token_kinds():
    usage = TurnUsage()
    counts = {
        "input_tokens": 3,
        "output_tokens": 5,
        "cache_creation_input_tokens": 1,
        "cache_read_input_tokens": 2,
    }
    usage.add(counts, "first")
    usage.add(counts, "second")
    assert usage.as_dict() == {
        "requests": 2,
        **{key: value * 2 for key, value in counts.items()},
        "per_request": [{**counts, "model": "first"}, {**counts, "model": "second"}],
    }
