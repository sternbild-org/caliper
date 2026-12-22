"""The whole-file helper (caliper._whole_file): a reader finds the old file or the
new file, and a failed write leaves the old file and no new file."""

from __future__ import annotations

import os
import sys

import pytest

from caliper import _whole_file
from caliper._whole_file import Durability, write_whole_file


def test_reader_sees_old_file_until_all_new_bytes_are_ready(tmp_path, monkeypatch):
    target = tmp_path / "link.txt"
    write_whole_file(target, b"old", Durability.PROCESS)
    replace = os.replace

    def publish(source, destination):
        assert target.read_bytes() == b"old"
        with open(source, "rb") as staged:
            assert staged.read() == b"first last"
        replace(source, destination)

    monkeypatch.setattr(os, "replace", publish)
    write_whole_file(target, b"first last", Durability.PROCESS)
    assert target.read_bytes() == b"first last"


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


def test_new_file_is_never_written_through_a_link(tmp_path, monkeypatch):
    """The new file is created exclusively and follows no link. A link at its name, such as one
    that another user put into a run folder, is refused, and the file that it names keeps its
    content."""
    victim = tmp_path / "victim.txt"
    victim.write_text("keep")
    trap = tmp_path / ".link.0000000000000000.tmp"
    trap.symlink_to(victim)
    monkeypatch.setattr(_whole_file.secrets, "token_hex", lambda n: "00" * n)
    with pytest.raises(FileExistsError):
        write_whole_file(tmp_path / "link", b"http://127.0.0.1:1/", Durability.PROCESS, owner_only=True)
    assert victim.read_text() == "keep"
    assert not (tmp_path / "link").exists()
    monkeypatch.undo()
    write_whole_file(tmp_path / "link", b"http://127.0.0.1:1/", Durability.PROCESS, owner_only=True)
    assert (tmp_path / "link").read_bytes() == b"http://127.0.0.1:1/"
    assert [p.name for p in tmp_path.iterdir() if p.name.endswith(".tmp")] == [trap.name]


def test_reader_sees_old_record_during_a_partial_write(tmp_path):
    target = tmp_path / "stream.json"
    write_whole_file(target, b"old", Durability.PROCESS)
    with _whole_file.WholeFile(target, Durability.PROCESS) as staged:
        staged.stream.write(b"first")
        staged.stream.flush()
        assert target.read_bytes() == b"old"
        staged.stream.write(b" last")
        staged.publish()
    assert target.read_bytes() == b"first last"


def test_exclusive_publication_preserves_another_record(tmp_path):
    target = tmp_path / "stream.json"
    with _whole_file.WholeFile(target, Durability.PROCESS) as staged:
        staged.stream.write(b"first")
        staged.publish_new()
    with pytest.raises(FileExistsError), _whole_file.WholeFile(target, Durability.PROCESS) as staged:
        staged.stream.write(b"second")
        staged.publish_new()
    assert target.read_bytes() == b"first"
    assert list(tmp_path.iterdir()) == [target]


def test_folder_publication_preserves_an_empty_destination(tmp_path):
    stage = tmp_path / "stage"
    target = tmp_path / "index"
    stage.mkdir()
    (stage / "index.json").write_text("{}")
    target.mkdir()
    with pytest.raises(FileExistsError):
        _whole_file.publish_new_directory(stage, target)
    assert not list(target.iterdir())
    target.rmdir()
    _whole_file.publish_new_directory(stage, target)
    assert (target / "index.json").read_text() == "{}"
    assert not stage.exists()
