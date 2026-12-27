"""Check wire values against isolated declarations of the Caliper Net header."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import messages


class MessagesReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.header = self.root / "sdk/c/include/caliper/live_net.h"
        self.header.parent.mkdir(parents=True)

    def test_run_and_session_states_use_distinct_groups_of_wire_strings(self):
        self.header.write_text("""
#define CALIPER_NET_RUN_LIVE "open"
#define CALIPER_NET_CAP_SESSION_ENDS "ends"
#define CALIPER_NET_RUN_NONE "idle"
#define CALIPER_NET_RUN_WAIT "pending"
""")
        self.assertEqual(messages.read("connections", self.root).rows, [("open",)])
        self.assertEqual(messages.read("states", self.root).rows, [("idle",), ("pending",)])

    def test_kind_ids_follow_the_enum_and_extension_declarations(self):
        self.header.write_text("""
typedef enum CaliperNetKind {
    CALIPER_NET_KIND_IMAGE = 11, /* data */
    CALIPER_NET_KIND_SERIES = 7
} CaliperNetKind;
#define CALIPER_NET_KIND_AUDIO 23u
""")
        self.assertEqual(messages.read("kinds", self.root).rows, [("Image", "11"), ("Series", "7")])
        self.assertEqual(messages.read("extensions", self.root).rows, [("Audio", "23")])

    def test_views_follow_the_order_of_kinds_and_point_dimensions(self):
        self.header.write_text("""
typedef enum CaliperNetKind {
    CALIPER_NET_KIND_SERIES = 7,
    CALIPER_NET_KIND_POINTS = 5, /* data (N,D) f32, D = points_dims 3|2; aux (N,) f32 */
    CALIPER_NET_KIND_IMAGE = 1
} CaliperNetKind;
#define CALIPER_NET_KIND_AUDIO 23u
""")
        self.assertEqual(messages.read("views", self.root).rows,
                         [("Series",), ("Points, 3-D",), ("Points, 2-D",), ("Image",)])

    def test_flag_values_must_be_literals_on_each_read(self):
        self.header.write_text("#define CALIPER_NET_SNAP_RAW 0x10u\n")
        self.assertEqual(messages.read("flags", self.root).rows, [("CALIPER_NET_SNAP_RAW", "16")])
        self.header.write_text("#define CALIPER_NET_SNAP_RAW mask()\n")
        with self.assertRaisesRegex(ValueError, "SNAP_RAW"):
            messages.read("flags", self.root)

    def test_budget_needs_both_a_default_and_a_limit_for_each_quantity(self):
        self.header.write_text("""
#define CALIPER_NET_DEFAULT_MAX_POINTS 3000u
#define CALIPER_NET_LIMIT_MAX_POINTS 5000u
""")
        self.assertEqual(messages.read("budgets", self.root).rows, [("3,000", "5,000")])
        self.header.write_text("#define CALIPER_NET_LIMIT_MAX_POINTS 5000u\n")
        with self.assertRaisesRegex(ValueError, "MAX_POINTS"):
            messages.read("budgets", self.root)

    def test_detail_limits_use_the_quantity_in_the_declaration(self):
        self.header.write_text("""
#define CALIPER_NET_MAX_DETAIL_ITEMS 7u /* items in the details */
#define CALIPER_NET_DETAIL_TEXT_MAX 321u /* bytes per string */
""")
        self.assertEqual(messages.read("details", self.root).rows,
                         [("Items in the details", "7"), ("Bytes per string", "321")])
