"""Read the instrument list once. The caller supplies the address and credentials.

Check the request and read a response without a network connection.

>>> from io import BytesIO
>>> from unittest.mock import patch
>>> with patch("urllib.request.urlopen", return_value=BytesIO(b'{"instruments": []}')) as send:
...     list_instruments({"url": "http://localhost/v0"}, "example")
{'instruments': []}
>>> send.call_args.args[0].full_url
'http://localhost/v0/instruments'
"""

# --8<-- [start:script]
import json
import os
import pathlib
import urllib.request


def list_instruments(api, token):
    req = urllib.request.Request(api["url"] + "/instruments", headers={"Authorization": "Bearer " + token})
    with urllib.request.urlopen(req) as response:
        return json.load(response)


if __name__ == "__main__":
    path = pathlib.Path.home() / "Library/Application Support/Caliper/api.json"
    api = json.loads(path.read_text())
    print(list_instruments(api, os.environ["CALIPER_API_TOKEN"]))
# --8<-- [end:script]
