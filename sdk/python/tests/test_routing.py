"""The session guard and the implicit session on the first call."""
import os
import subprocess
import sys

import pytest

import caliper

def _session_available() -> bool:
    try:
        # The routing tests use this probe to select the expected session behavior.
        from caliper.live import SessionTransport  # noqa: F401
        return True
    except ImportError:
        return False


def test_session_guard_or_session():
    if _session_available():
        pytest.skip("caliper.live.SessionTransport present (covered by test_live_run.py)")
    with pytest.raises(RuntimeError, match="SessionTransport"):
        caliper.session()


def _run(code: str, env_extra=None) -> str:
    env = dict(os.environ)
    env.update(env_extra or {})
    out = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, env=env)
    assert out.returncode == 0, out.stderr
    return out.stdout.strip()


def test_first_call_without_transport_is_a_cheap_no_op_when_sessions_are_off():
    code = ("import torch, caliper\n"
            "r = [caliper.show(torch.ones(4, 4)), caliper.series(1.0), caliper.points(torch.ones(3, 2))]\n"
            "print(r, caliper._native_core() is None, len(caliper._ROUTES.current()))")
    assert _run(code, {"CALIPER_SESSION": "0"}) == "[False, False, False] True 0"


def test_first_call_opens_the_session_or_warns_once():
    code = ("import warnings, torch, caliper\n"
            "with warnings.catch_warnings(record=True) as w:\n"
            "    warnings.simplefilter('always')\n"
            "    a = caliper.show(torch.ones(4, 4)); b = caliper.show(torch.ones(4, 4))\n"
            "print(len(w), caliper._ROUTES.session() is not None)\n"
            "caliper.close()")
    out = _run(code)
    if _session_available():
        assert out.endswith("True"), out
    else:
        assert out == "1 False", out          # one clear warning, then silent no-ops


def test_window_and_offscreen_need_the_main_thread():
    import threading
    errs = []

    def t():
        for fn in (caliper.window, caliper.offscreen):
            try:
                fn()
            except RuntimeError as e:
                errs.append(str(e))
    th = threading.Thread(target=t)
    th.start()
    th.join()
    assert len(errs) == 2 and all("main thread" in e for e in errs)
