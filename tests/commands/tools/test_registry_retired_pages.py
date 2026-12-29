"""Source scopes of the registry rules for Markdown."""

import unittest

from tools.registry import retired_pages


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
