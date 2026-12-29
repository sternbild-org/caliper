"""Feature index builders must not remove another builder's files."""
import json

import pytest

from caliper.interp._backend import make_tiny_backend
from caliper.interp._index import build_index, resolve_index_dir


def test_failed_build_leaves_another_stage_intact(tmp_path):
    backend = make_tiny_backend()
    other = tmp_path / "index.tmp"
    other.mkdir()
    tokens = other / "tokens.bin"
    tokens.write_bytes(b"other builder")

    def fail_after_flush(stage):
        if stage == "before completion":
            assert resolve_index_dir(tmp_path) is None
            raise OSError("index stopped")

    with pytest.raises(OSError, match="index stopped"):
        build_index(tmp_path, [], model=backend.model, tokenizer=backend.tokenizer,
                    dictionary=backend.dictionary, provenance={"partition": "empty"},
                    memory_guard=fail_after_flush)
    assert tokens.read_bytes() == b"other builder"
    assert list(tmp_path.iterdir()) == [other]


def test_another_index_can_finish_before_publication(tmp_path):
    backend = make_tiny_backend()
    settings = {"model": backend.model, "tokenizer": backend.tokenizer, "dictionary": backend.dictionary}

    def finish_other(stage):
        if stage == "before completion":
            build_index(tmp_path, [], provenance={"partition": "other"}, **settings)

    with pytest.raises(OSError):
        build_index(tmp_path, [], provenance={"partition": "first"}, memory_guard=finish_other, **settings)
    published = tmp_path / "index"
    assert list(tmp_path.iterdir()) == [published]
    manifest = json.loads((published / "index.json").read_text(encoding="utf-8"))
    assert manifest["provenance"] == {"partition": "other"}
    assert set(manifest["files"]) == {p.name for p in published.iterdir()} - {"index.json"}
