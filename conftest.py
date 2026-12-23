"""Nonfatal progress reports for all pytest suites."""

import faulthandler
import os
import sys
import threading
import traceback
from pathlib import Path

import pytest

sys.path.append(str(Path(__file__).parent / "tests" / "support"))   # for each suite below this folder

from process_end import NOTICE_S


@pytest.hookimpl(wrapper=True)
def pytest_runtest_protocol(item):
    # Keep the original stderr open while pytest captures the test output.
    with os.fdopen(os.dup(2), "wb", buffering=0) as output:
        def report():
            # The Python notice ran, so the C watchdog stays quiet.
            faulthandler.cancel_dump_traceback_later()
            output.write(f"\nTest {item.nodeid} is still active.\n".encode())
            faulthandler.dump_traceback(file=output, all_threads=True)
            # A cleanup that waits after a failed check runs while that failure is handled.
            for ident, exc in sys._current_exceptions().items():
                if exc is not None:
                    output.write(f"\nThread 0x{ident:016x} handles this exception:\n".encode())
                    output.write("".join(traceback.format_exception(exc)).encode())

        # Only the notice depends on the clock. The test still waits for its event.
        notice = threading.Timer(NOTICE_S, report)
        notice.daemon = True
        notice.start()
        # The faulthandler watchdog is a C thread and needs no GIL, so it reports a test that
        # holds the GIL. It fires one second after the Python notice, which cancels it when the GIL is free.
        faulthandler.dump_traceback_later(NOTICE_S + 1, file=output)
        try:
            return (yield)
        finally:
            faulthandler.cancel_dump_traceback_later()
            notice.cancel()
            notice.join()


def pytest_sessionfinish(session, exitstatus):
    """Fail a CI invocation when every selected case skipped, also with xdist."""
    if not os.environ.get("GITHUB_ACTIONS") or exitstatus != pytest.ExitCode.OK or session.config.option.collectonly:
        return
    reporter = session.config.pluginmanager.get_plugin("terminalreporter")
    if reporter and not reporter.stats.get("passed"):
        reporter.write_line("No pytest case passed. Check test selection and prerequisites.", red=True)
        session.exitstatus = pytest.ExitCode.NO_TESTS_COLLECTED
