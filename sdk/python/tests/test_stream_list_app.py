"""The real app attaches to a stream that its Sessions list shows, from the stream file of ``caliper.serve()``."""
from __future__ import annotations

import os
import subprocess

import pytest

from api_start import api_args
import caliper
from caliper._env_gen import (
    CALIPER_AUTOATTACH,
    CALIPER_DATA_DIR,
    CALIPER_TEST_CALIPER_EXE,
    CALIPER_USER_INSTRUMENTS_DIR,
)
from test_scene_app import EXE, AppLog

pytestmark = pytest.mark.skipif(not EXE or not os.path.exists(EXE),
                                reason=f"needs the Caliper app ({CALIPER_TEST_CALIPER_EXE})")


class ListedApp(AppLog):
    """The hidden app, which attaches to the listed stream of this process."""

    def __init__(self, folder):
        user = folder / "user"
        user.mkdir()
        env = {**os.environ, CALIPER_USER_INSTRUMENTS_DIR: str(user), CALIPER_AUTOATTACH: str(os.getpid())}
        self.p = subprocess.Popen([EXE, "--hidden", *api_args(folder / "api-token")], env=env,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        self.read_output()

    def close(self):
        self.p.terminate()
        code = self.p.wait()
        self.reader.join()
        return code


def test_the_app_prints_no_token_that_a_session_id_holds(monkeypatch, tmp_path):
    monkeypatch.setenv(CALIPER_DATA_DIR, str(tmp_path / "data"))
    s = caliper.serve(port=0)
    app = None
    try:
        token = s._control_token   # the app attaches with this token of the stream file
        s.identity["id"] = f"run-{token}"
        assert s._stream_file.write()
        app = ListedApp(tmp_path)
        attached = app.wait_for(lambda line: line.startswith(("[live] attached: ", "[live] attach failed: ")))
        code = app.close()
        # A failure shows counts and no line, because a line can hold the token.
        assert sum(token in line for line in app.lines) == 0
        assert app.lines.count(f"[autoattach] ws://127.0.0.1:{s.port}/v3/stream") == 1
        assert attached is not None and attached.startswith("[live] attached: ")
        assert code == 0
    finally:
        if app is not None and app.p.poll() is None:
            app.close()
        s.close()
