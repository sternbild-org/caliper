"""Check each end of a driver's wait against a scripted app, without a model."""

from types import SimpleNamespace

import pytest

import app_wait
from app_wait import AppWaits


class Failed(Exception):
    pass


class GoesOn(Exception):
    """The script has no more rounds, thus the wait did not end."""


class Driver(AppWaits):
    """Each round of the script gives the new fields of the run, the programs, the events and the lost kinds."""

    failure = Failed

    def __init__(self, *rounds, **app):
        super().__init__(SimpleNamespace(last_answer=None), **app)
        self.rounds = iter(rounds)
        self.app_run = {"id": "mnist", "state": "running", "step": 3}
        self.run = "mnist"
        self.lost = ()
        self.programs = []

    def read(self, tool, args):
        if tool == "run_list":
            answer = {"runs": [dict(self.app_run)]}
        elif tool == "program_status":
            answer = {"programs": self.programs}
        elif "kinds" in args:
            answer = {"session": "fixture-session", "lost": int(args["kinds"][0] in self.lost)}
        else:
            script = next(self.rounds, None)
            if script is None:
                raise GoesOn
            self.app_run.update(script.get("run", {}))
            self.programs = script.get("programs", self.programs)
            self.lost = script.get("lost", ())
            answer = {"cursor": args.get("cursor", 0) + 1, "session": "fixture-session",
                      "events": script.get("events", []), "lost": len(self.lost)}
        self.mcp.last_answer = tool, {"structuredContent": answer}
        return answer

    def step(self):
        return self.runs()["mnist"]["step"]


COMPILED = {"kind": "program", "program": "bars", "change": "compiled", "half": "derive"}


def test_wait_returns_the_fact():
    driver = Driver({}, {"run": {"step": 7}})
    assert driver.until("step 7", lambda: driver.step() == 7 and "reached", trains=True) == "reached"


def test_fact_that_comes_with_the_end_of_the_run_passes():
    driver = Driver()
    driver.app_run["state"] = "exited"
    facts = iter((None, "reached"))
    assert driver.until("the last value", lambda: next(facts)) == "reached"


def test_failed_run_ends_the_wait_with_the_last_state_and_the_last_event():
    pick = {"kind": "pick", "item": 5}
    job = {"kind": "job", "job": 9}
    driver = Driver({"events": [pick, job], "run": {"state": "failed", "exit_code": 1,
                                                    "error": "no data at http://127.0.0.1/?token=private&x=1"}})
    seen = {}

    def chart():
        seen["last steps"] = {"loss": driver.step()}

    with pytest.raises(Failed) as failure:
        driver.until("the chart reaches step 9", chart, seen=seen)
    text = str(failure.value)
    assert text.startswith("the chart reaches step 9: the run mnist is failed; ")
    assert '"exit_code": 1' in text and "no data at" in text and "private" not in text
    assert 'last state {"last steps": {"loss": 3}}' in text
    assert 'last event {"kind": "pick", "item": 5}' in text


def test_finished_run_ends_only_a_wait_for_more_training():
    driver = Driver({"run": {"state": "finished"}})
    with pytest.raises(Failed, match="step 9: the run mnist is finished"):
        driver.until("step 9", lambda: driver.step() == 9, trains=True)
    with pytest.raises(GoesOn):
        driver.until("a reply of the finished run", lambda: None)


def test_end_of_the_session_ends_the_wait():
    driver = Driver({"events": [{"kind": "session", "end": "closed", "reason": "the app quits"}]})
    with pytest.raises(Failed, match="a value: the session of the app ended: .*the app quits"):
        driver.until("a value", lambda: None)


def test_crash_ends_the_wait_with_the_exit_code():
    driver = Driver(process=SimpleNamespace(poll=lambda: -11))

    def value():
        raise RuntimeError("the app closed the connection")

    with pytest.raises(Failed, match="a value: the app ended with exit code -11: the app closed the connection"):
        driver.until("a value", value)


def test_stopped_ui_script_ends_the_wait():
    driver = Driver(app_log=SimpleNamespace(ui_stopped="[ui] stopped: no control named train"))
    with pytest.raises(Failed, match="a value: .*no control named train"):
        driver.until("a value", lambda: None)


@pytest.mark.parametrize("change,half", [("refused", "derive"), ("stopped", None)])
def test_program_that_cannot_run_ends_the_wait_for_its_event(change, half):
    driver = Driver({"events": [dict(COMPILED, change="refused", half="draw")]},
                    {"events": [dict(COMPILED, change=change, half=half, message="no such input")]})
    with pytest.raises(Failed, match="bars compiled: the program cannot give this event: .*no such input"):
        driver.event("bars compiled", COMPILED)


@pytest.mark.parametrize("state", ["refused", "stopped"])
@pytest.mark.parametrize("half", ["derive", "draw"])
def test_program_that_cannot_run_ends_each_wait_that_needs_programs(state, half):
    running = {"id": "bank", "state": "running", "error": None}
    ended = {"state": state, "error": {"code": "program.import_refused", "message": "no importable storage"}}
    ended = {"id": "meta", **ended} if half == "derive" else {**running, "id": "meta", "draw": ended}
    driver = Driver({"programs": [dict(running, state="waiting")]}, {"programs": [running, ended]})
    driver.needs_programs = True
    with pytest.raises(Failed, match=f"the data of the panel: the program meta is {state}: "
                                     "program.import_refused: no importable storage"):
        driver.until("the data of the panel", lambda: None)


def test_program_continues_after_a_failed_pass():
    driver = Driver({"events": [dict(COMPILED, change="failed")]}, {"events": [COMPILED]})
    assert driver.event("bars compiled", COMPILED) == COMPILED


def test_event_wait_ends_when_the_ring_dropped_its_kind():
    driver = Driver({"lost": ("run",)}, {"events": [COMPILED]}, {"lost": ("program",)})
    assert driver.event("bars compiled", COMPILED) == COMPILED
    with pytest.raises(Failed, match="bars compiled: the event ring dropped program events"):
        driver.event("bars compiled", COMPILED, since=len(driver.events))


def test_notice_names_the_wait_and_fails_nothing(monkeypatch, capsys):
    monkeypatch.setattr(app_wait, "NOTICE_S", 0)
    driver = Driver({"events": [COMPILED]}, {"run": {"step": 7}})
    assert driver.until("step 7", lambda: driver.step() == 7)
    first, second = capsys.readouterr().err.splitlines()
    assert first.startswith("step 7: the wait continues after ") and '"step": 3' in first
    assert second.endswith('last event {"kind": "program", "program": "bars", "change": "compiled", "half": "derive"}')


def test_waits_after_the_exit_need_no_run():
    driver = Driver({"run": {"state": "exited"}}, {}, {})
    driver.until_exited("mnist")
    values = iter((None, None, "gone"))
    assert driver.until("no child process is left", lambda: next(values)) == "gone"


def test_session_change_starts_a_new_event_history():
    driver = Driver({"events": [COMPILED], "lost": ("program",)}, {}, {"events": [{**COMPILED, "seq": 1}]})
    driver.pace()
    driver.event_session = "previous-session"
    driver.pace()
    assert driver.event("bars compiled", COMPILED)["seq"] == 1


def test_approval_wait_reads_one_snapshot_when_the_session_changes():
    from approval import command_answer

    pages = iter([
        {"structuredContent": {"session": "first", "cursor": 1, "events": [{"approval": "a"}]}},
        {"isError": True, "content": [{"text": '{"error":{"code":"events.other_session"}}'}]},
        {"structuredContent": {"session": "next", "cursor": 0, "events": []}},
    ])
    queries = []

    def request(method, params):
        if params["name"] == "approval_result":
            return {"result": {"structuredContent": {"response": {"ok": True, "result": {}}}}}
        queries.append(params["arguments"])
        return {"result": next(pages)}

    reply = {"isError": True, "content": [{"text": '{"error":{"code":"command.needs_approval","approval":"a"}}'}]}
    command_answer(request, reply, "run_start", {})
    snapshot = {"snapshot": True, "kinds": ["approval"]}
    assert queries == [snapshot, {"cursor": 1, "session": "first", "kinds": ["approval"], "follow": True}, snapshot]
