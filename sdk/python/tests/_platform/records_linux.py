"""Linux discovery records use a session lock and a network namespace."""
import json
import os
from pathlib import Path

version = 2


def stream_name(server):
    return server.session


def identity(info):
    assert info["boot_id"] == Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    assert info["net_ns"] == Path("/proc/thread-self/ns/net").stat().st_ino
    return {"boot_id", "net_ns"}


def live_record(root, filename, session, info):
    assert filename == root / "live" / f"session-{os.getpid()}-{session}.json"
    assert info["record_lock"] is True


def preserve_scope(net, monkeypatch):
    """The listener must use the producer's original scope after a namespace change."""
    expected = net._stream_scope()
    assert expected is not None
    monkeypatch.setattr(net, "_stream_scope", lambda: None)

    def check(server):
        info = json.loads(Path(server._stream_file.path).read_text())
        assert (info["boot_id"], info["net_ns"]) == expected

    return check
