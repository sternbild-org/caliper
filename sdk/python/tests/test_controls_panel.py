"""How the panel of caliper.controls() gets the right to control, in a real kernel.

The test is the page of the panel: it reads the messages of the kernel, connects to the stream with
the link of the trait ``src``, and connects again with the control token that the kernel sends.
Each time limit is a hang guard, not a speed bar.
"""
import asyncio
import contextlib
import json
import os
import pathlib

import caliper
import pytest
from caliper import _wire as w
from test_net_controls import MODES, Viewer

HANG_GUARD_S = 60


class Kernel:
    """A kernel that keeps every message it published."""

    def __init__(self, client):
        self.client = client
        self.messages = []

    def until(self, wanted):
        """The next message that ``wanted`` accepts."""
        while True:
            message = self.client.get_iopub_msg(timeout=HANG_GUARD_S)
            self.messages.append(message)
            assert message["msg_type"] != "error", "\n".join(message["content"]["traceback"])
            if wanted(message):
                return message

    def run(self, code):
        """Run a cell to its end."""
        cell = self.client.execute(code)
        self.until(lambda m: m["parent_header"].get("msg_id") == cell and m["msg_type"] == "status"
                   and m["content"]["execution_state"] == "idle")


def printed(text):
    return lambda m: m["msg_type"] == "stream" and text in m["content"]["text"]


@contextlib.contextmanager
def started_kernel(env, folder, monkeypatch):
    from jupyter_client import KernelManager
    from jupyter_client.kernelspec import KernelSpecManager

    monkeypatch.setenv("JUPYTER_RUNTIME_DIR", str(folder))        # the connection file
    # Without folders, the name python3 is the kernel of this interpreter.
    manager = KernelManager(kernel_name="python3", kernel_spec_manager=KernelSpecManager(kernel_dirs=[]))
    manager.start_kernel(env=env, cwd=str(folder))
    client = manager.client()
    try:
        client.start_channels()
        client.wait_for_ready(timeout=HANG_GUARD_S)
        yield Kernel(client)
    finally:
        client.stop_channels()
        manager.shutdown_kernel(now=True)


@pytest.mark.parametrize("mode", MODES)
def test_the_panel_gets_the_control_token_during_a_cell_and_the_notebook_file_never_holds_it(mode, tmp_path, monkeypatch):
    for module in ("caliper-widget.js", "caliper-controls-widget.js"):
        (tmp_path / module).write_text("export default { render() {} };\n")
    root = str(pathlib.Path(caliper.__file__).resolve().parent.parent)
    env = dict(os.environ, CALIPER_DATA_DIR=str(tmp_path / "data"), CALIPER_WEB_DIR=str(tmp_path),
               CALIPER_NETIO="1" if mode == "native" else "0", IPYTHONDIR=str(tmp_path / "ipython"),
               PYTHONPATH=os.pathsep.join(filter(None, [root, os.environ.get("PYTHONPATH")])))
    with started_kernel(env, tmp_path, monkeypatch) as kernel:
        kernel.run("import json, time\nimport caliper, ipywidgets\n"
                   "lr = caliper.param('lr', 0.5, min=0.0, max=1.0)\n"
                   "panel = caliper.controls()\ndisplay(panel, repr(panel))")
        src = next(m["content"]["data"]["state"]["src"] for m in kernel.messages
                   if m["msg_type"] == "comm_open" and "src" in m["content"]["data"]["state"])

        # Only a viewer that controls the run ends this cell.
        kernel.client.execute("print('cell started', flush=True)\n"
                              "while lr.value != 0.25:\n    caliper.step()\n    time.sleep(0.001)\n"
                              "print('cell ends', flush=True)")
        kernel.until(printed("cell started"))

        async def page():
            async with Viewer(None, [w.CAP_CONTROLS], url=src) as watcher:
                assert watcher.welcome.control is False
                message = await asyncio.to_thread(
                    kernel.until, lambda m: m["msg_type"] == "comm_msg" and m["content"]["data"]["method"] == "custom")
                token = message["content"]["data"]["content"]["control_token"]
            head, _, watch = src.rpartition("=")
            assert token != watch
            async with Viewer(None, [w.CAP_CONTROLS], url=f"{head}={token}") as controller:
                assert controller.welcome.control is True
                assert (await controller.control("set", name="lr", value=0.25)).status == "ok"
            return token

        token = asyncio.run(page())
        kernel.until(printed("cell ends"))
        kernel.run("print('state', json.dumps(ipywidgets.Widget.get_manager_state()), flush=True)")

    # What JupyterLab saves: the outputs of the cells, and the state of the widgets.
    streams = "".join(m["content"]["text"] for m in kernel.messages if m["msg_type"] == "stream")
    outputs = [m["content"] for m in kernel.messages if m["msg_type"] in ("stream", "display_data", "execute_result")]
    assert src in streams.partition("state ")[2]
    assert token not in json.dumps(outputs)
    carried = [m["msg_type"] for m in kernel.messages if token in json.dumps(m["content"], default=str)]
    assert set(carried) == {"comm_msg"}


class Panel:
    def __init__(self, error=None):
        self.sent = []
        self.error = error

    def send(self, content):
        if self.error:
            raise self.error
        self.sent.append(content)


@pytest.mark.parametrize("control", [True, False])
def test_only_a_viewer_that_watches_causes_a_message_and_a_server_without_control_sends_none(control, monkeypatch, tmp_path):
    monkeypatch.setenv("CALIPER_DATA_DIR", str(tmp_path))
    server = caliper.serve(control=control)
    panel = Panel()
    server.producer.controls.add_panel(panel)

    async def attach(url):
        async with Viewer(None, [w.CAP_CONTROLS], url=url) as viewer:
            await viewer.state(lambda m: True)     # the reply to the attachment, from the thread that sends the token

    asyncio.run(attach(server._control_stream_url))
    asyncio.run(attach(server.stream_url))
    server.close()                                 # joins that thread
    assert panel.sent == ([{"control_token": server._control_token}] if control else [])


def test_a_panel_that_cannot_receive_does_not_stop_the_others(monkeypatch, tmp_path):
    monkeypatch.setenv("CALIPER_DATA_DIR", str(tmp_path))
    server = caliper.serve()
    broken, panel = Panel(OSError("the channel is closed")), Panel()
    for each in (broken, panel):
        server.producer.controls.add_panel(each)

    async def attach():
        async with Viewer(None, [w.CAP_CONTROLS], url=server.stream_url) as viewer:
            await viewer.state(lambda m: True)

    with pytest.warns(RuntimeWarning, match="the channel is closed"):
        asyncio.run(attach())
        server.close()
    assert panel.sent == [{"control_token": server._control_token}]
