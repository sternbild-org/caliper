"""The Windows job object covers the child if its parent exits."""
watch_parent = False


def check_mode(filename, mode):
    # Windows chmod controls only the read-only flag.
    pass
