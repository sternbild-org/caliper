"""Check external links with response fixtures. No test contacts a host."""

import unittest
from email.message import Message
from io import BytesIO
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

from tools.site import check_site


class ExternalLinks(unittest.TestCase):
    def test_only_the_external_gate_requests_other_projects_and_hosts(self):
        root = Path(self.enterContext(TemporaryDirectory()))
        docs = root / "manual"
        docs.mkdir()
        (docs / "index.html").touch()
        (root / "index.html").write_text(
            '<a href="docs/">local</a><a href="https://example.org/other/">neighbor</a>'
            '<a href="https://example.net/#part">part</a><a href="https://example.net/#absent">missing</a>'
        )

        def page(url):
            response = BytesIO(b'<p id="part">Text</p>')
            response.headers = Message()
            response.headers["Content-Type"] = "text/html"
            return response

        with patch("urllib.request.urlopen", side_effect=page) as request:
            home = "https://example.org/project/"
            self.assertEqual(check_site.check_links(root, docs, home), [])
            request.assert_not_called()
            errors = check_site.check_links(root, docs, home, external=True)
            self.assertCountEqual([call.args[0] for call in request.call_args_list],
                                  ["https://example.net/", "https://example.org/other/"])
            self.assertEqual(errors, ["index.html: no anchor for https://example.net/#absent"])

    def test_a_connection_failure_names_the_source_and_target(self):
        with patch("urllib.request.urlopen", side_effect=OSError("offline")):
            self.assertEqual(check_site.external_errors({"https://example.org/": {"": "index.html"}}),
                             ["index.html: https://example.org/: offline"])
