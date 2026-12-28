"""The first discovery format names both files after the process."""
import os

version = 1


def stream_name(server):
    return str(os.getpid())


def identity(info):
    return set()


def preserve_scope(net, monkeypatch):
    # The first format carries no namespace identity.
    return lambda server: None
