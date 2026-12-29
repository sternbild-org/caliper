"""Supply a named Caliper view or a saved PNG to a run."""

from contextlib import contextmanager
from os import PathLike
from pathlib import Path
from tempfile import TemporaryDirectory
from urllib.parse import quote

from PIL import Image

import caliper

Png = bytes | str | PathLike[str]


@contextmanager
def run_image(name: str, step: int, png: Png | None):
    if png is None:
        yield Image.fromarray(caliper.live_view_readback(name))
        return

    # Both trackers can copy a file without a second PNG encoding.
    # Keep the name in one path component even when a view id contains a slash.
    with TemporaryDirectory() as folder:
        file = Path(folder, f"{quote(name, safe=' ')} - step {step:d}.png")
        file.write_bytes(png if isinstance(png, bytes) else Path(png).read_bytes())
        with Image.open(file, formats=["PNG"]) as image:
            image.verify()
        yield file
