"""Manifest tables follow the fields and TOML types of each instrument kind."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import manifests


class ManifestTables(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        header = self.root / "src/runtime/instrument_host/instrument_manifest.h"
        header.parent.mkdir(parents=True)
        header.write_text("struct InstrumentManifest { InstrumentKind kind = InstrumentKind::Library; };")
        self.example = self.root / "examples/demo/demo.caliper.toml"
        self.example.parent.mkdir(parents=True)
        self.fixture = self.root / "tests/support/fixtures/sample/sample.caliper.toml"
        self.fixture.parent.mkdir(parents=True)

    def test_exemplar_table_requires_instrument_manifests(self):
        with self.assertRaisesRegex(ValueError, "missing MNIST instrument manifests"):
            manifests.read("mnist exemplars", self.root)

    def test_fields_keep_the_order_of_their_first_declaration(self):
        self.example.write_text('[instrument]\nname = "Demo"\n[compat]\nabi_epoch = 2\n')
        self.fixture.write_text('[instrument]\nname = "Sample"\n[services]\noptional = ["a", "b"]\n')
        table = manifests.read("library", self.root)
        self.assertEqual(table.rows, [
            ("[instrument]", "name", "string"),
            ("[compat]", "abi_epoch", "integer"),
            ("[services]", "optional", "array of strings"),
        ])

    def test_explicit_kind_selects_its_own_fields(self):
        self.example.write_text('[instrument]\nname = "Demo"\n')
        self.fixture.write_text('[instrument]\nkind = "blueprint"\nblueprint = "sample.toml"\n')
        self.assertEqual(manifests.read("blueprint", self.root).rows, [
            ("[instrument]", "kind", "string"),
            ("[instrument]", "blueprint", "string"),
        ])

    def test_conflicting_types_identify_the_field(self):
        self.example.write_text('[instrument]\nversion = "1.0.0"\n')
        self.fixture.write_text('[instrument]\nversion = 1\n')
        with self.assertRaisesRegex(ValueError, "instrument.version"):
            manifests.read("library", self.root)
