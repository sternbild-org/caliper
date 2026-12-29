"""A verification stamp can change while another launch still owns a complete copy."""
import json
import os
import sys

from caliper._platform import launch_mac


def test_another_verification_finishes_before_the_rename(tmp_path, monkeypatch):
    stamp = tmp_path / "torch-verified.json"
    first = {"dev": 1, "ino": 2, "size": 3, "mtime_ns": 4}
    other = {**first, "ino": 5}
    monkeypatch.setattr(launch_mac, "probe_torch_binary_identity", lambda: first)
    replace = os.replace

    def finish_other(source, target):
        monkeypatch.setattr(os, "replace", replace)
        monkeypatch.setattr(launch_mac, "probe_torch_binary_identity", lambda: other)
        assert launch_mac.mark_torch_verified(stamp)
        assert json.loads(stamp.read_text())["entries"][sys.prefix] == other
        replace(source, target)

    monkeypatch.setattr(os, "replace", finish_other)
    assert launch_mac.mark_torch_verified(stamp)
    assert json.loads(stamp.read_text())["entries"][sys.prefix] == first
    assert list(tmp_path.iterdir()) == [stamp]


def test_failed_stamp_replacement_keeps_the_previous_bytes(tmp_path, monkeypatch):
    stamp = tmp_path / "torch-verified.json"
    old = b'{"version": 1, "entries": {}}\n'
    stamp.write_bytes(old)
    identity = {"dev": 1, "ino": 2, "size": 3, "mtime_ns": 4}
    monkeypatch.setattr(launch_mac, "probe_torch_binary_identity", lambda: identity)

    def fail(source, target):
        assert json.loads(source.read_text())["entries"][sys.prefix] == identity
        assert target.read_bytes() == old
        raise OSError("rename failed")

    monkeypatch.setattr(os, "replace", fail)
    assert not launch_mac.mark_torch_verified(stamp)
    assert stamp.read_bytes() == old
    assert list(tmp_path.iterdir()) == [stamp]
