"""Read the instrument list once. The caller supplies the address and credentials.

>>> from io import BytesIO
>>> from unittest.mock import patch
>>> with patch("pathlib.Path.read_text", return_value='{"url": "http://localhost/v0"}'), patch.dict("os.environ", CALIPER_API_TOKEN="example"), patch("urllib.request.urlopen", return_value=BytesIO(b'{"instruments": []}')) as send:
...     run()
{'instruments': []}
>>> send.call_args.args[0].full_url
'http://localhost/v0/instruments'
"""


def run():
    # --8<-- [start:script]
    import json
    import os
    import pathlib
    import urllib.request

    api = json.loads((pathlib.Path.home() / "Library/Application Support/Caliper/api.json").read_text())
    token = os.environ["CALIPER_API_TOKEN"]   # yours, from the start line; api["token"] would be reviewed as mcp
    req = urllib.request.Request(api["url"] + "/instruments", headers={"Authorization": "Bearer " + token})
    print(json.load(urllib.request.urlopen(req)))
    # --8<-- [end:script]


if __name__ == "__main__":
    run()
