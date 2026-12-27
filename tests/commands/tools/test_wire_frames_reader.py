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
