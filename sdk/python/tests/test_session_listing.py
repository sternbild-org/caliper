"""Check the four fields that a script prints for each local session."""

from unittest.mock import patch


def test_listing_keeps_sessions_with_the_same_pid_separate(capsys):
    rows = [
        dict(pid=1, script="train.py", session="first", view_count=2),
        dict(pid=1, script="probe.py", session="second", view_count=3),
    ]
    with patch("caliper.live.list_sessions", autospec=True, return_value=rows):
        # --8<-- [start:listing]
        from caliper import live

        for entry in live.list_sessions():
            print(entry["pid"], entry["script"], entry["session"], entry["view_count"])
        # --8<-- [end:listing]

    assert capsys.readouterr().out.splitlines() == ["1 train.py first 2", "1 probe.py second 3"]
