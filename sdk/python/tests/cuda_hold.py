"""Test-only gate on a CUDA stream for calls that must not wait for CUDA work."""
import ctypes
import threading

import pytest
import torch


@pytest.fixture
def cuda_hold():
    """Run a call on a new current stream that waits until the call has returned."""
    host_function = ctypes.CFUNCTYPE(None, ctypes.c_void_p)
    launch = ctypes.CDLL("libcuda.so.1").cuLaunchHostFunc
    launch.argtypes = (ctypes.c_void_p, host_function, ctypes.c_void_p)

    def run(call):
        returned = threading.Event()

        @host_function
        def gate(_):
            returned.wait()

        stream = torch.cuda.Stream()
        stream.wait_stream(torch.cuda.current_stream())     # the inputs of the call are complete
        with torch.cuda.stream(stream):
            assert launch(stream.cuda_stream, gate, None) == 0
            marker = torch.cuda.Event()
            marker.record(stream)
            # An operation of torch that waits for the device raises here. Torch does not detect
            # all of them. Another wait stops at the gate, and the suite names the active test.
            torch.cuda.set_sync_debug_mode("error")
            try:
                result = call()
                assert not marker.query(), "the call returned after the CUDA gate opened"
            finally:
                torch.cuda.set_sync_debug_mode("default")
                returned.set()
                stream.synchronize()                        # the gate must live until the stream leaves it
        return result

    return run
