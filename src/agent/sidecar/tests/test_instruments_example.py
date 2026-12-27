"""Run the instrument list example against the sidecar suite's offline Caliper API."""

import json
import runpy

from conftest import FAKE_TOKEN, ROOT


def test_example_reads_the_instrument_list_from_caliper_api(caliper):
    script = ROOT / "examples/python/list_instruments.py"
    list_instruments = runpy.run_path(str(script))["list_instruments"]
    api = json.loads(caliper.api_file.read_text())
    assert list_instruments(api, FAKE_TOKEN) == {"instruments": []}
    (request,) = caliper.calls
    assert request["method"] == "GET"
