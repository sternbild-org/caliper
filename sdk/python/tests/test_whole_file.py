"""A reader sees complete bytes across publication and late write failures."""
import pytest

from caliper._whole_file import whole_file


def test_reader_sees_only_the_last_complete_file(tmp_path):
    target = tmp_path / "document"
    target.write_bytes(b"old")
    with whole_file(target) as last:
        last.write(b"last")
        with whole_file(target) as first:
            first.write(b"new\0bytes")
            first.flush()
            assert first.name != last.name
            assert target.read_bytes() == b"old"
        assert target.read_bytes() == b"new\0bytes"
    assert target.read_bytes() == b"last"
    assert list(tmp_path.iterdir()) == [target]


def test_failed_close_preserves_the_previous_file(tmp_path, monkeypatch):
    target = tmp_path / "document"
    target.write_bytes(b"old")
    with pytest.raises(OSError, match="close failed"), whole_file(target, encoding="utf-8") as output:
        output.write("replacement")
        close = output.close

        def fail_close():
            close()
            raise OSError("close failed")

        monkeypatch.setattr(output, "close", fail_close)
    assert target.read_bytes() == b"old"
    assert list(tmp_path.iterdir()) == [target]
