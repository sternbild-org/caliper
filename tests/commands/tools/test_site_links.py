"""The site check must use the links and files of the deployed pages."""

import tempfile
import unittest
from pathlib import Path

from tools.site.check_site import check_links


class PublishedLinks(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.site = Path(folder.name)
        self.docs = self.site / "manual"
        self.docs.mkdir()
        (self.docs / "index.html").touch()

    def check(self, html):
        (self.site / "index.html").write_text(html)
        return check_links(self.site, self.docs, "https://example.org/project/")

    def test_an_inline_style_resolves_assets_relative_to_its_page(self):
        (self.docs / "sample.png").touch()
        self.assertCountEqual(self.check(
            '<style>p {background: url(docs/sample.png)}</style>'
            '<span style="background: url(lost.png)"></span>'
            '<style>p {background: url(missing.png)}</style>'
        ), ["index.html: no file for lost.png", "index.html: no file for missing.png"])

    def test_an_input_excluded_from_the_deployment_cannot_supply_a_page(self):
        (self.site / "templates").mkdir()
        (self.site / "templates/page.html").touch()
        self.assertEqual(self.check('<a href="templates/page.html">Page</a>'),
                         ["index.html: no file for templates/page.html"])

    def test_a_social_preview_must_name_a_published_image(self):
        self.assertEqual(self.check('<meta property="og:image" content="missing.png">'),
                         ["index.html: no file for missing.png"])

    def test_forms_and_shared_navigation_need_published_targets(self):
        self.assertCountEqual(self.check(
            '<form action="send"><button formaction="save"></button></form>'
            '<sternbild-product-header home="docs" icon="icon.svg"></sternbild-product-header>'
            '<sternbild-footer data-home="./" data-license-href="terms"></sternbild-footer>'
        ), [f"index.html: no file for {target}" for target in ("send", "save", "icon.svg", "terms")])
