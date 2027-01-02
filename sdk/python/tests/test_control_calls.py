"""Check script controls at a checkpoint and after a run stops."""

import test_controls

import caliper

ctl = test_controls.ctl


def test_step_uses_the_package_checkpoint_before_it_advances_the_run(ctl, monkeypatch):
    seen = []
    checkpoint = caliper._before_step

    def observe(step):
        seen.append((ctl.n, step))
        checkpoint(step)

    monkeypatch.setattr(caliper, "_before_step", observe)
    current = ctl.n
    caliper.step(current + 1)
    assert seen == [(current, current + 1)]
    assert ctl.n == current + 1


def test_stopped_service_refuses_new_controls_and_interpretation_requests(ctl, monkeypatch):
    from caliper import _controls, _interpret_protocol, _wire
    from caliper._machine_budget import CleanStop
    from caliper.interp._service import register_service, unregister_service

    monkeypatch.setattr(_controls, "INTERPRET_STOPPED_MESSAGE", "Stopped for this run.")
    route = ctl.attach(test_controls.Fake())
    service = register_service(controls=ctl)
    try:
        service.stop(CleanStop("resource limit"))
        request = {"version": _interpret_protocol.VERSION, "method": "feature.dictionary", "params": {}}
        for reply in (test_controls.control(route, _wire.OP_PAUSE),
                      test_controls.control(route, _interpret_protocol.OP, interpretation=request)):
            assert reply["status"] == _wire.STATUS_ERROR
            assert reply["error"] == {"code": _controls.INTERPRET_STOPPED, "message": _controls.INTERPRET_STOPPED_MESSAGE}
        assert not service.queue
    finally:
        unregister_service(service, controls=ctl)
