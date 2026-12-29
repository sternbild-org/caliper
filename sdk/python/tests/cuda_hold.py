"""Test-only gates for CUDA: a held stream, and a graph capture beside a thread of Caliper."""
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


@pytest.fixture
def cuda_capture():
    """Capture a graph in the default mode of PyTorch, call a function during the capture, and run the graph."""
    def run(during):
        graph, weight = torch.cuda.CUDAGraph(), torch.zeros(4, device="cuda")
        with torch.cuda.graph(graph):
            weight.add_(1)
            during()
        graph.replay()
        assert weight.tolist() == [1] * 4

    return run


@pytest.fixture
def held_question(monkeypatch):
    """Hold each question of one thread for the end of CUDA work. The result lets them go and waits for the first."""
    ask, let, asked = torch.cuda.Event.query, threading.Event(), threading.Event()

    def hold(thread):
        def query(event):
            if threading.current_thread().name != thread:
                return ask(event)
            let.wait()
            try:
                return ask(event)
            finally:
                asked.set()

        def release():
            let.set()
            asked.wait()

        monkeypatch.setattr(torch.cuda.Event, "query", query)
        return release

    yield hold
    let.set()                                               # a failed test leaves no thread behind
