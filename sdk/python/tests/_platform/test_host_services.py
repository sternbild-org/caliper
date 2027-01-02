"""Host services for Caliper Py. These cases use only the standard library."""

import errno
import os
import signal
import sys
import unittest
from unittest.mock import Mock, patch

from caliper import _platform


class HostServices(unittest.TestCase):
    def test_socket_error_reason_matches_the_native_sender(self):
        error = OSError(errno.ECONNRESET, "reset")
        if sys.platform == "win32":
            self.assertEqual(_platform.socket_error_text(error), f"socket error {error.errno}")
            error.winerror = errno.ECONNABORTED
            self.assertEqual(_platform.socket_error_text(error), f"socket error {error.winerror}")
        else:
            self.assertEqual(_platform.socket_error_text(error), os.strerror(error.errno))
            self.assertEqual(_platform.socket_error_text(OSError("reset")), "reset")

    def test_only_a_posix_route_takes_the_default_sigterm_handler(self):
        terminate = Mock()
        with (
            patch.object(signal, "getsignal", return_value=signal.SIG_DFL) as handler,
            patch.object(signal, "signal") as install,
        ):
            _platform.update_sigterm(lambda: True, terminate)
            if os.name == "posix":
                install.assert_called_once_with(signal.SIGTERM, terminate)
                handler.return_value = terminate
                _platform.update_sigterm(lambda: False, terminate)
                install.assert_called_with(signal.SIGTERM, signal.SIG_DFL)
            else:
                install.assert_not_called()

    def test_an_action_outside_python_keeps_the_host_signal_policy(self):
        terminate = Mock()
        server = Mock(_ended=_platform.drain_event())
        for foreign in (signal.SIGTERM, signal.SIGINT):
            actions = {signal.SIGTERM: signal.SIG_DFL, foreign: None}
            with (
                self.subTest(foreign=foreign),
                patch.object(signal, "getsignal", actions.get),
                patch.object(signal, "signal") as install,
                patch.object(signal, "set_wakeup_fd") as exchange,
            ):
                _platform.update_sigterm(lambda: True, terminate)
                if os.name == "posix" and foreign == signal.SIGINT:
                    install.assert_called_once_with(signal.SIGTERM, terminate)
                    actions[signal.SIGTERM] = terminate
                    install.reset_mock()
                with _platform.drain_signals(server, terminate):
                    install.assert_not_called()
                exchange.assert_not_called()

    def test_peak_resident_memory_in_bytes(self):
        peak_resident_bytes = _platform.peak_resident_reader()
        if sys.platform == "win32":
            psutil = Mock()
            info = psutil.Process.return_value.memory_info.return_value
            info.peak_wset, info.rss = 8192, 4096
            with patch.dict(sys.modules, psutil=psutil):
                self.assertEqual(peak_resident_bytes(), info.peak_wset)
                del info.peak_wset
                self.assertEqual(peak_resident_bytes(), info.rss)
        else:
            # Darwin reports bytes. Linux reports KiB.
            unit = 1 if sys.platform == "darwin" else 1024
            with patch("resource.getrusage") as usage:
                usage.return_value.ru_maxrss = 8
                self.assertEqual(peak_resident_bytes(), 8 * unit)


if __name__ == "__main__":
    unittest.main()
