"""Test the URLs of a Pages deployment with a project prefix."""

import tempfile
import unittest
from pathlib import Path

from tools.site.check_site import check_links


class SiteLinks(unittest.TestCase):
    def test_cross_tree_files_and_fragments(self):
        with tempfile.TemporaryDirectory() as tmp:
            site, docs = Path(tmp, "site"), Path(tmp, "docs")
            site.mkdir()
            docs.mkdir()
            (site / "index.html").write_text(
                '<a id="start" href="docs/?mode=test#part%201"></a>'
                '<a href="/project/docs/#missing"></a><a href="docs/gone/"></a>')
            (docs / "index.html").write_text(
                '<a id="part 1" href="https://example.org/project/#start"></a>'
                '<a href="../#absent"></a><img src="/wrong.png">')
            self.assertCountEqual(check_links(site, docs, "https://example.org/project/"), [
                "index.html: no anchor for /project/docs/#missing",
                "index.html: no file for docs/gone/",
                "docs/index.html: no anchor for ../#absent",
                "docs/index.html: outside site: /wrong.png",
            ])
