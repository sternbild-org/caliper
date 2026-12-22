"""The whole-file helper (caliper._whole_file): a reader finds the old file or the
new file, and a failed write leaves the old file and no new file."""

from __future__ import annotations

import os
import sys

import pytest

from caliper._whole_file import Durability, write_whole_file


def test_new_content_replaces_the_old_file_and_no_new_file_stays(tmp_path):
    target = tmp_path / "link.txt"
    write_whole_file(target, b"http://old", Durability.PROCESS)
    write_whole_file(target, b"http://new", Durability.DISK)
    assert target.read_bytes() == b"http://new"
    assert sorted(os.listdir(tmp_path)) == ["link.txt"]


def test_failed_write_keeps_the_old_file_and_removes_the_new_file(tmp_path):
    target = tmp_path / "checkpoint-1.pt"
    write_whole_file(target, b"kept", Durability.DISK)
    with pytest.raises(TypeError):
        write_whole_file(target, "text is not bytes", Durability.DISK)
    assert target.read_bytes() == b"kept"
    assert sorted(os.listdir(tmp_path)) == ["checkpoint-1.pt"]


@pytest.mark.skipif(sys.platform == "win32", reason="Windows has no POSIX file modes")
def test_owner_only_gives_mode_0600(tmp_path):
    target = tmp_path / "stream.json"
    write_whole_file(target, b"{}", Durability.PROCESS, owner_only=True)
    assert target.stat().st_mode & 0o777 == 0o600


@pytest.mark.skipif(sys.platform == "win32", reason="POSIX keeps an open file after a rename over it")
def test_reader_of_the_old_file_keeps_the_old_content(tmp_path):
    target = tmp_path / "link.txt"
    write_whole_file(target, b"http://old", Durability.PROCESS)
    with open(target, "rb") as reader:
        write_whole_file(target, b"http://new", Durability.PROCESS)
        assert reader.read() == b"http://old"
    assert target.read_bytes() == b"http://new"
