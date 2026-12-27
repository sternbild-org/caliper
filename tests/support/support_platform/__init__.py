"""Host contracts of the Python test support. Its name differs from the `platform` module of Python,
because this folder's parent is on the import path."""
import sys

if sys.platform == "darwin":
    from .exit_event_mac import exit_event
else:
    from .exit_event_linux import exit_event

# Windows has no request to end: SIGTERM ends the process there.
has_end_request = sys.platform != "win32"
# On Linux the headless shell of Chromium needs Vulkan to present the WebGPU canvas.
canvas_needs_vulkan = sys.platform == "linux"
