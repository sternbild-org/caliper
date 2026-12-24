"""The mode bits describe access to a POSIX file."""
import stat

watch_parent = True


def check_mode(filename, mode):
    assert stat.S_IMODE(filename.stat().st_mode) == mode
