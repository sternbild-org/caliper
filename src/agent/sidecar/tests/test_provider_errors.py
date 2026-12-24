"""Check the retry information for a failure during a streamed reply."""

from caliper.agent._provider_errors import classify
from caliper.agent.provider import Retry


def test_stream_failure_reports_the_provider_error_and_delay():
    class StreamFailure(Exception):
        in_stream = True
        provider_error_type = "overloaded_error"
        status_code = 503
        retry_after = 7.0

    retry = classify(StreamFailure(), "service", "model")
    assert retry == Retry("server", "reported overloaded_error during the reply", 503, StreamFailure.retry_after)
