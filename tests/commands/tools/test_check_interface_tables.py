"""Check declaration changes against manual tables in separate temporary trees."""

import tempfile
import unittest
from pathlib import Path

from tools.docs import check_interface_tables as tables


class InterfaceTablesTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_examples_and_generated_blocks_cannot_supply_a_missing_table(self):
        block = "| Attribute | Meaning |\n|---|---|\n| `src` | Path |\n"
        self.write("page.md", f"```md\n{block}```\n<!-- BEGIN generated list -->\n"
                              f"{block}<!-- END generated list -->\n")
        with self.assertRaisesRegex(ValueError, "page.md"):
            tables.table(self.root, "page.md", "Attribute")

    def test_event_in_notes_cannot_replace_an_enum_row(self):
        self.write("sdk/c/include/caliper/embed.h", "typedef enum { MOVE, KEY } CaliperEventType;")
        self.write("docs/cpp/frame-loop.md", """\
| `CaliperEventType` | Fields Read | Notes |
|---|---|---|
| `MOVE` | `x` | See `KEY`. |
| `MOVE` | `y` | |
""")
        with self.assertRaisesRegex(ValueError, "KEY"):
            tables.check_events(self.root)

    def test_grouped_fields_keep_their_own_types_and_defaults(self):
        self.write("docs/cpp/options.md", """\
| Field in `Options` | Type | Default | Purpose |
|---|---|---|---|
| `x`, `y` | `int` | `0` | Coordinates |
""")
        header = "struct Options { int x = 0; int y = 0; };"
        tables.check_fields(self.root, header, "options", "Options")
        for changed in ("int y = 1", "float y = 0", "int z = 0"):
            with self.subTest(changed=changed), self.assertRaisesRegex(ValueError, "Options"):
                tables.check_fields(self.root, header.replace("int y = 0", changed), "options", "Options")

    def test_abbreviated_service_revision_must_match_its_header(self):
        self.write("docs/instruments/services/service-catalog.md", """\
| Id | Purpose |
|---|---|
| `caliper.sample.v1` | |
| `caliper.sample.v1_1` | |
""")
        host = """\
| Service ID | Header and Struct |
|---|---|
| `caliper.sample.v1`, `v1_1` | `services/sample_v1*.h` |
"""
        self.write("docs/cpp/host-services.md", host)
        for revision in ("v1", "v1_1"):
            self.write(f"{tables.api.SERVICES}/sample_{revision}.h",
                       f'#define CALIPER_SAMPLE_{revision.upper()} "caliper.sample.{revision}"')
        tables.check_services(self.root)
        self.write("docs/cpp/host-services.md", host.replace("v1_1", "v1_2"))
        with self.assertRaisesRegex(ValueError, "v1_2"):
            tables.check_services(self.root)

    def test_attributes_belong_to_one_element_and_order_does_not_matter(self):
        self.write("docs/web/browser-elements.md", """\
## `<other>`
| Attribute | Meaning |
|---|---|
| `extra` | |
## `<sample>`
| Attribute | Meaning |
|---|---|
| `height` | |
| `src` | |
""")
        source = """export class Sample extends HTMLElement {
  static get observedAttributes(): string[] { return ['src', 'height']; }
}
customElements.define('sample', Sample);
"""
        self.write("sdk/js/sample.ts", source)
        tables.check_attributes(self.root, "sample", "Sample")
        self.write("sdk/js/sample.ts", source.replace("'height'", "'extra'"))
        with self.assertRaisesRegex(ValueError, "extra"):
            tables.check_attributes(self.root, "sample", "Sample")
        self.write("sdk/js/sample.ts", source.replace("'sample'", "'renamed'"))
        with self.assertRaisesRegex(ValueError, "renamed"):
            tables.check_attributes(self.root, "sample", "Sample")

    def test_default_must_match_each_exported_call(self):
        self.write("docs/python/data-view-calls.md", """\
| Argument | Type | Default | Meaning |
|---|---|---|---|
| `dims` | | `None` | |
| `data_view` | | `None` | |
""")
        source = """__all__ = ["show", "points", "histogram", "offer"]
def show(*, dims=None, data_view=None): pass
def points(*, dims=None, data_view=None): pass
def histogram(*, dims=None, data_view=None): pass
def offer(name, dims=None, *, data_view=None): pass
"""
        self.write("sdk/python/caliper/__init__.py", source)
        tables.check_arguments(self.root)
        self.write("sdk/python/caliper/__init__.py", source.replace("name, dims=None", "name, dims=()"))
        with self.assertRaisesRegex(ValueError, "offer"):
            tables.check_arguments(self.root)
