"""Check the documented producer on loopback with no viewer or demo delay."""

import math
import os
import runpy
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

import numpy as np

from caliper import _net
from caliper._env_gen import CALIPER_DATA_DIR, CALIPER_NETIO, CALIPER_TEST_RUN


class WebQuickstartTest(unittest.TestCase):
    def test_the_sender_keeps_each_loss_without_a_viewer(self):
        script = Path(__file__).resolve().parents[3] / "examples/python/web_quickstart.py"
        run = runpy.run_path(str(script))["run"]
        server = None

        def steps(count):
            nonlocal server
            server = _net.current_server()
            yield 0
            yield 40  # One decay interval in the example.

        with tempfile.TemporaryDirectory() as data, patch.dict(
            os.environ, {CALIPER_DATA_DIR: data, CALIPER_TEST_RUN: "1", CALIPER_NETIO: "0"}
        ), redirect_stdout(None), patch.dict(run.__globals__, range=steps), patch("time.sleep"):
            run()

        # Close drains the Python sender. The history now has no concurrent writer.
        self.assertIsNotNone(server)
        self.assertTrue(server.closed)
        self.assertEqual(server.stats()["series"], {"loss": 2})
        (history,) = server.producer.hist.values()
        np.testing.assert_array_equal(history.values(0, 2), np.array([1, math.exp(-1)], dtype=np.float32))
