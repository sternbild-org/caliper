"""Check the scope of a session change across turns."""

from caliper.agent._session_state import REVIEW_DESTRUCTIVE_ONLY, SessionState
from caliper.agent.provider import Settings


def test_review_and_strict_mode_belong_to_one_session():
    first = SessionState("first", "/", Settings("test", "low"))
    other = SessionState("other", "/", Settings("test", "low"))
    assert first.begin_turn() == "first-t1"
    first.set_review(REVIEW_DESTRUCTIVE_ONLY)
    first.disable_strict()
    assert first.begin_turn() == "first-t2"
    assert first.review == REVIEW_DESTRUCTIVE_ONLY and not first.strict
    assert other.begin_turn() == "other-t1"
    assert other.review != first.review and other.strict
