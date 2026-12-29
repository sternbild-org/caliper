"""The waits of an acceptance driver for the running app.

A wait ends with an event: the fact arrived, the run failed, or the app ended. It has no time limit.
"""
from __future__ import annotations

import json
import re
import sys
import time

from process_end import NOTICE_S

# The states of a run whose process has ended (docs/agents/managed-runs.md, Start and State).
RUN_ENDED = ("exited", "failed")
# The event kinds that the drivers wait for with AppWaits.event.
AWAITED_KINDS = ("pick", "program", "run", "state")


def redacted(text: str) -> str:
    """The text without the token of a private link, which the output of a process can hold."""
    return re.sub(r"(token=)[^&\s'\"\\]*", r"\1...", text)


def short(value) -> str:
    return redacted(json.dumps(value, default=str))[:2000]


def event_position(cursor: int, session: str | None) -> dict:
    return {} if session is None else {"cursor": cursor, "session": session}


def wait(what: str, fact, pace, state):
    """Return the first true value of `fact`. `fact` raises when it can no longer come.

    `pace` waits for news between two reads. `state` gives the text of a notice, which fails nothing.
    """
    waited, notice = 0, time.monotonic() + NOTICE_S
    while not (value := fact()):
        if time.monotonic() >= notice:
            waited, notice = waited + NOTICE_S, notice + NOTICE_S
            print(f"{what}: the wait continues after {waited} seconds; {state()}", file=sys.stderr, flush=True)
        pace()
    return value


class AppWaits:
    """The event cursor of a driver, the run that it needs, and its waits.

    A driver class derives from it, sets `failure` to its own exception and gives `read` its tool call.
    The `mcp` object keeps its newest tool and answer in `last_answer`.
    """

    failure: type[Exception] = RuntimeError
    pace_s = 0.5

    def __init__(self, mcp, process=None, app_log=None):
        self.mcp = mcp
        self.process = process    # the Popen of the app, for its exit code
        self.app_log = app_log    # the AppLog of the app, which sees a stop of the UI script
        self.run = None           # the id of the run that each wait needs, until the driver stops it
        self.needs_programs = False   # whether each wait needs every program of the open instrument
        self.cursor = 0
        self.event_session = None
        self.session_start = 0
        self.events: list[dict] = []
        self.gaps: dict[str, int] = {}   # event kind -> the length of `events` at its newest gap

    def read(self, tool: str, args: dict) -> dict:
        """The result of one tool call. An error of the call raises `failure`."""
        raise NotImplementedError

    def runs(self) -> dict[str, dict]:
        return {run["id"]: run for run in self.read("run_list", {}).get("runs", [])}

    def check_programs(self) -> None:
        """Raise `failure` for a program of the open instrument that a host refused or stopped."""
        for program in self.read("program_status", {}).get("programs", []):
            for half in (program, program.get("draw") or {}):
                if half.get("state") in ("refused", "stopped"):
                    error = half["error"] or {}
                    raise self.failure(f"the program {program['id']} is {half['state']}: "
                                       f"{error.get('code')}: {error.get('message')}")

    def pace(self, seconds: float | None = None) -> list[dict]:
        """The events after the cursor. The call returns at the first event, or empty after `seconds`."""
        before = event_position(self.cursor, self.event_session)
        batch = self.read("events_wait", {**before, "timeout_s": self.pace_s if seconds is None else seconds})
        if batch["session"] != self.event_session:
            # A read after a workspace switch starts at the beginning of its ring.
            before = {}
            self.session_start = len(self.events)
            self.gaps.clear()
        self.cursor, self.event_session = batch["cursor"], batch["session"]
        if batch.get("lost"):
            # This count covers every kind, thus one more read for each kind tells which one has the gap.
            for kind in AWAITED_KINDS:
                if self.read("events_wait", {**before, "kinds": [kind], "timeout_s": 0}).get("lost"):
                    self.gaps[kind] = len(self.events)
        # A job event answers a call of the driver itself and says nothing about the app.
        fresh = [event for event in batch.get("events", []) if event.get("kind") != "job"]
        self.events.extend(fresh)
        return fresh

    def until(self, what: str, fact, *, trains: bool = False, seen: dict | None = None):
        """Wait for a true value of `fact` and return it.

        A run that ended ends the wait too, and with `trains` also a run that finished, because only a further
        step can bring such a fact. `fact` raises when it can no longer come. `seen` is a dict in which `fact`
        keeps the state that it read, for the text of a failure. Without it the text has the last answer.
        """
        ended = (*RUN_ENDED, "finished") if trains else RUN_ENDED
        run = answer = None

        def state() -> str:
            last = self.events[-1] if self.events else None
            return (f"run {short(run)}; last state {short(answer if seen is None else seen)}; "
                    f"last event {short(last)}")

        def reached():
            nonlocal run, answer
            before = self.mcp.last_answer
            if value := fact():
                return value
            if self.mcp.last_answer is not before:
                tool, reply = self.mcp.last_answer
                answer = {tool: reply.get("structuredContent", reply)}
            if self.run is not None:
                run = self.runs().get(self.run)
                if run and run["state"] in ended:
                    # The fact can become true between the two reads.
                    if value := fact():
                        return value
                    raise self.failure(f"the run {self.run} is {run['state']}")
            if self.needs_programs:
                self.check_programs()
            if self.app_log is not None and self.app_log.ui_stopped:
                raise self.failure(self.app_log.ui_stopped)
            return None

        def news():
            # A step, the data of a panel and a live value make no event, thus each round reads the published
            # state again. The time of this call is the pace of that read and never an end of the wait.
            for event in self.pace():
                if event.get("kind") == "session":
                    raise self.failure(f"the session of the app ended: {short(event)}")

        try:
            return wait(what, reached, news, state)
        except (self.failure, RuntimeError) as error:
            code = None if self.process is None else self.process.poll()
            end = "" if code is None else f"the app ended with exit code {code}: "
            raise self.failure(f"{what}: {end}{error}; {state()}") from error

    def event(self, what: str, match: dict, *, since: int = 0, trains: bool = False) -> dict:
        """Wait for an event that holds every key of `match`, from the index `since` of `events`."""
        kind, seen = match["kind"], {}

        def find():
            fresh = [event for event in self.events[max(since, self.session_start):] if event.get("kind") == kind]
            seen[f"{kind} events"] = fresh[-8:]
            for event in fresh:
                if all(event.get(key) == value for key, value in match.items()):
                    return event
            for event in fresh:
                if (kind == "program" and event.get("program") == match["program"]
                        and event.get("change") in ("refused", "stopped")
                        and (match.get("half") is None or event.get("half") in (match["half"], None))):
                    raise self.failure(f"the program cannot give this event: {short(event)}")
            if self.gaps.get(kind, -1) >= since:
                raise self.failure(f"the event ring dropped {kind} events before the driver read them")
            return None

        return self.until(what, find, trains=trains, seen=seen)

    def until_exited(self, run: str) -> None:
        """Wait for the exit of the run that the driver stopped. The later waits need no run."""
        self.until(f"the run {run} is exited", lambda: self.runs()[run]["state"] == "exited")
        self.run = None
