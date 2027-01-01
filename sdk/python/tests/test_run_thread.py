"""Errors from a run thread must reach the test that waits for its work."""
import asyncio
import threading

import pytest
from run_thread import RunThread


def test_a_failed_run_wakes_the_waiter_and_raises_the_original_error():
    error = ArithmeticError()
    ready = threading.Event()

    def fail():
        raise error

    worker = RunThread(fail, ready.set)
    worker.start()
    with pytest.raises(ArithmeticError) as caught:
        worker.join()
    assert caught.value is error
    assert ready.is_set()
    assert not worker.is_alive()


def test_a_failed_run_cancels_the_viewer_that_started_it():
    error = ArithmeticError()

    def fail():
        raise error

    async def viewer():
        ready = asyncio.Event()
        worker.start()
        # Observe thread exit before join raises the error. The fallback event follows any queued cancellation.
        threading.Thread.join(worker)
        asyncio.get_running_loop().call_soon(ready.set)
        with pytest.raises(asyncio.CancelledError):
            await ready.wait()

    worker = RunThread(fail)
    asyncio.run(viewer())
    with pytest.raises(ArithmeticError) as caught:
        worker.join()
    assert caught.value is error
    assert not worker.is_alive()
