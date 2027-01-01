"""The thread of a run in a test that waits for this run."""
from __future__ import annotations

import asyncio
import contextlib
import threading


class RunThread(threading.Thread):
    """Runs ``work`` beside a test. After an error of ``work``, the steps and messages that the test waits for cannot
    come. Thus the error ends the waits, and ``join`` raises it.

    A coroutine that starts the thread is canceled, which ends each wait of a viewer in this coroutine. ``wake`` ends
    the other waits: those of a condition or of an event, also in ``asyncio.to_thread``."""

    def __init__(self, work, wake=lambda: None):
        super().__init__(daemon=True)
        self.work, self.wake = work, wake
        self.error = None
        self.coroutine = None                 # the task that started the thread
        self.end = None                       # the call that cancels this task

    def start(self):
        with contextlib.suppress(RuntimeError):              # no event loop: the test has no coroutine
            self.coroutine = asyncio.current_task()
        super().start()

    def run(self):
        try:
            self.work()
        except BaseException as e:            # noqa: BLE001
            self.error = e
            self.wake()
            if self.coroutine is not None:
                with contextlib.suppress(RuntimeError):      # the event loop is closed: no wait is left
                    self.end = self.coroutine.get_loop().call_soon_threadsafe(self.coroutine.cancel)

    def join(self):
        """Wait for the end of the thread, also when it did not start."""
        if self.ident is not None:
            super().join()
        if self.error is not None:
            if self.end is not None:
                self.end.cancel()             # the error replaces a cancellation that did not begin
            raise self.error
