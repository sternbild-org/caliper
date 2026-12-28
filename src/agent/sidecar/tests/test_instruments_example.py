"""Run the instrument list example against the sidecar suite's offline Caliper API."""

import ast
import runpy
from pathlib import Path

from conftest import FAKE_TOKEN, ROOT


def test_example_reads_the_instrument_list_from_caliper_api(caliper, tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(Path, "home", lambda: tmp_path)
    api = tmp_path / "Library/Application Support/Caliper/api.json"
    api.parent.mkdir(parents=True)
    api.write_bytes(caliper.api_file.read_bytes())
    monkeypatch.setenv("CALIPER_API_TOKEN", FAKE_TOKEN)

    script = ROOT / "examples/python/list_instruments.py"
    runpy.run_path(str(script), run_name="__main__")
    assert ast.literal_eval(capsys.readouterr().out) == {"instruments": []}
    (request,) = caliper.calls
    assert request["method"] == "GET"
