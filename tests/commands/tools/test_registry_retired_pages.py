"""Source scopes of the registry rules for Markdown."""

import unittest
from http.client import IncompleteRead
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
from urllib.error import HTTPError, URLError

from tests.commands.tools.test_registry import RetiredPageCases
from tests.commands.tools.test_registry_codes import CodesPageCases
from tools.registry import retired_pages
from tools.registry.vale_platform import install


class NamesPageTest(RetiredPageCases, unittest.TestCase):
    """Check Markdown and the combined counts in Identity."""


class CodesPageTest(CodesPageCases, unittest.TestCase):
    """Check the generated refusal codes in Identity."""


class RetiredPagesTest(unittest.TestCase):
    def test_exact_names_also_count_in_code_and_comments(self):
        page = """\
---
title: oldterm
---

A paragraph with oldterm.

# oldterm

- oldterm

| Term |
| --- |
| oldterm |

[oldterm](page.md)
[Page](oldterm)

--8<-- "oldterm"

`oldterm OldName`

```text
oldterm OldName
```

<!-- oldterm OldName -->
"""
        entries = {
            "word": {"term": "oldterm", "case_sensitive": False},
            "name": {"term": "old name", "names": ["OldName"], "case_sensitive": True},
        }
        hits = retired_pages.matches({"page.md": page}, entries, retired_pages.executable())
        self.assertCountEqual(
            [(line, name) for _, line, _, name in hits],
            [(n, "oldterm") for n in (2, 5, 7, 9, 13, 15, 16, 18)]
            + [(n, "OldName") for n in (20, 23, 26)],
        )


class ValeInstallTest(unittest.TestCase):
    def test_failed_download_reports_the_address_and_cause_once(self):
        for error in (URLError("offline"), HTTPError("", 503, "Unavailable", None, None), IncompleteRead(b"data")):
            with self.subTest(error=error), patch.object(install, "urlopen") as download:
                if isinstance(error, IncompleteRead):
                    download.return_value.__enter__.return_value.read.side_effect = error
                else:
                    download.side_effect = error
                with TemporaryDirectory() as directory, self.assertRaises(SystemExit) as failure:
                    install.install(Path(directory))
                download.assert_called_once()
                url = download.call_args.args[0]
                self.assertEqual(str(failure.exception), f"Cannot download {url}: {error}")
