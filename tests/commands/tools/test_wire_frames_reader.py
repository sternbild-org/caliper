"""The frame tables follow declarations, including extensions outside the enum."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import wire_frames


class WireFramesReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.header = self.root / "sdk/c/include/caliper/live_net.h"
        self.header.parent.mkdir(parents=True)

    def test_offsets_follow_field_order_and_width(self):
        self.header.write_text("""
#define CALIPER_NET_HEADER_BYTES 8u
typedef struct CaliperNetFrameHeader {
    uint16_t flags;
    uint16_t type;
    uint32_t length;
} CaliperNetFrameHeader;
""")
        table = wire_frames.read("header", self.root)
        self.assertEqual(table.rows, [("0", "2", "u16", "flags"),
                                      ("2", "2", "u16", "type"),
                                      ("4", "4", "u32", "length")])

    def test_an_unknown_field_cannot_disappear_from_the_layout(self):
        self.header.write_text("""
#define CALIPER_NET_HEADER_BYTES 2u
typedef struct CaliperNetFrameHeader {
    uint16_t type;
    Extra extra;
} CaliperNetFrameHeader;
""")
        with self.assertRaisesRegex(ValueError, "Extra"):
            wire_frames.read("header", self.root)

    def test_extension_and_raw_numpy_view_come_from_declarations(self):
        self.header.write_text("""
typedef enum CaliperNetDType {
    CALIPER_NET_DTYPE_U8 = 3
} CaliperNetDType;
#define CALIPER_NET_DTYPE_BF16 7
""")
        module = self.root / "sdk/python/caliper/_wire_frame.py"
        module.parent.mkdir(parents=True)
        module.write_text("""
class DType:
    U8 = 3
    BF16 = 7

DTYPE_SIZE = {DType.U8: 1, DType.BF16: 2}
_NP_DTYPE = {DType.U8: "u1", DType.BF16: "<u2"}
""")
        table = wire_frames.read("dtypes", self.root)
        self.assertEqual(table.rows, [("3", "u8", "1", "u1"), ("7", "bf16", "2", "<u2")])

    def test_example_uses_the_declared_layout_and_the_golden_frame(self):
        self.header.write_text("""
#define CALIPER_NET_HEADER_BYTES 8u
typedef struct CaliperNetFrameHeader {
    uint16_t type;
    uint16_t section_count;
    uint16_t meta_len;
    uint16_t frame_len;
} CaliperNetFrameHeader;
""")
        fixtures = self.root / "tests/support/fixtures/wire_v3"
        fixtures.mkdir(parents=True)
        (fixtures / "series.json").write_text("""
{
    "header": {"type": 42, "section_count": 1, "meta_len": 2, "frame_len": 20},
    "type_name": "sample", "section_lengths": [4], "meta_offset": 12,
    "sections": [{"offset": 16, "length": 4, "name": "loss", "values": [1.5]}]
}
""")
        (fixtures / "series.bin").write_bytes(bytes.fromhex(
            "2a 00 01 00 02 00 14 00 04 00 00 00 7b 7d 00 00 00 00 c0 3f"
        ))
        table = wire_frames.read("series", self.root)
        self.assertEqual(table.rows[0], ("0", "2a 00", "type", "0x002a, sample"))
        self.assertEqual(table.rows[4], ("8", "04 00 00 00", "section_len[0]", "4"))
        self.assertEqual(table.rows[-1], ("16", "00 00 c0 3f", "loss[0]", "1.5"))

    def test_fixture_files_follow_the_declared_families_and_later_minors(self):
        self.header.write_text("")
        fixtures = self.root / "tests/support/fixtures/wire_v3"
        (fixtures / "v3_4").mkdir(parents=True)
        (fixtures / "generate.py").write_text('''"""Golden frames.

  <name>.bin     frame bytes
  <name>.json    decoded frame
  v3_4/...       additions
"""
raise RuntimeError("Do not run the generator")
''')
        (fixtures / "gen_v3_4.py").write_text('''"""Additional frames.

  v3_4/<name>.bin, .json     frames for the new minor
"""''')
        for name, minor in [("plain", 0), ("extra", 7), ("v3_4/update", 4)]:
            (fixtures / f"{name}.bin").touch()
            (fixtures / f"{name}.json").write_text('{"header": {"minor": %d}}' % minor)

        table = wire_frames.read("fixture-layout", self.root)
        self.assertEqual(table.rows, [("<name>.bin",), ("<name>.json",), ("extra.bin",),
                                      ("v3_4/<name>.bin, v3_4/<name>.json",)])
