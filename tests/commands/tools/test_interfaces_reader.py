"""Interface tables follow the declarations in each checkout without loading the SDK."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.readers import interfaces


class InterfacesReader(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def source(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_event_comments_select_only_fields_of_the_input_struct(self):
        self.source("sdk/c/include/caliper/embed.h", """
typedef enum CaliperEventType {
    /** The core reads `key` of type `KeyCode` and `down`. */
    KEY = 4,
    /** The core reads `x` and `y`. */
    MOVE = 2
} CaliperEventType;
typedef struct CaliperInputEvent {
    float x, y;
    int key, down;
} CaliperInputEvent;
""")
        table = interfaces.read("events", self.root)
        self.assertEqual(table.rows, [("KEY", "key, down"), ("MOVE", "x, y")])

    def test_service_tables_follow_the_ids_and_types_of_the_available_headers(self):
        for version in ("1", "1_2", "1_10"):
            self.source(f"sdk/instrument/include/caliper/services/sample_v{version}.h", f"""
#define CALIPER_SAMPLE_V{version} "caliper.sample.v{version}"
typedef struct Control {{
    void (*cancel)(void);
}} Control;
typedef struct SampleV{version} {{
    void (*start)(void);
}} SampleV{version};
""")
        table = interfaces.read("services", self.root)
        self.assertEqual(table.rows[1], ("caliper.sample.v1_2", "services/sample_v1_2.h", "SampleV1_2"))
        self.assertEqual(interfaces.read("catalog", self.root).rows, [
            ("caliper.sample.v1", ""),
            ("caliper.sample.v1_2", "caliper.sample.v1"),
            ("caliper.sample.v1_10", "caliper.sample.v1_2"),
        ])

    def test_fields_distinguish_implicit_construction_from_explicit_initializers(self):
        self.source("sdk/cpp/include/caliper/caliper.hpp", """
struct Options {
    std::optional<double> rate;
    std::map<std::string, std::string> names;
    bool active = true;
};
""")
        self.assertEqual(interfaces.read("fields Options", self.root).rows, [
            ("rate", "std::optional<double>", "unset"),
            ("names", "std::map<std::string, std::string>", "empty"),
            ("active", "bool", "true"),
        ])

    def test_constants_keep_the_expression_and_fields_use_the_count(self):
        self.source(interfaces.CPP, """
constexpr size_t kDefaultCount = size_t(1) << 4;
struct Options { size_t count = kDefaultCount; };
""")
        self.assertEqual(interfaces.read("constants", self.root).rows, [("kDefaultCount", "size_t(1) << 4")])
        self.assertEqual(interfaces.read("fields Options", self.root).rows, [("count", "size_t", "16")])

    def test_members_stop_before_method_bodies(self):
        self.source(interfaces.CPP, """
struct View {
    const void* data = nullptr;
    std::function<View()> copy;
    int size() const { int local = 0; return local; }
};
""")
        self.assertEqual(interfaces.read("members View", self.root).rows,
                         [("data", "const void*"), ("copy", "std::function<View()>")])

    def test_group_includes_structs_between_its_endpoints_in_declaration_order(self):
        self.source("sdk/cpp/include/caliper/caliper.hpp", """
struct First { double width = 1.0; };
struct Middle { std::string label; };
struct Last { Kind kind = Kind::Line; };
""")
        table = interfaces.read("group First Last", self.root)
        self.assertEqual(table.rows, [("First", "width", "double", "1.0"),
                                      ("Middle", "label", "std::string", "empty"),
                                      ("Last", "kind", "Kind", "Line")])

    def test_unsupported_members_cannot_disappear_from_the_table(self):
        self.source("sdk/cpp/include/caliper/caliper.hpp", "struct Options { int a, b; };")
        with self.assertRaises(ValueError):
            interfaces.read("fields Options", self.root)

    def test_handle_methods_stop_at_the_private_section(self):
        self.source("sdk/cpp/include/caliper/caliper.hpp", """
class Handle {
public:
    Handle() = default;
    T set(const T& v);
    explicit operator bool() const noexcept { return ready; }
private:
    int hidden();
};
""")
        self.assertEqual(interfaces.read("methods Handle", self.root).rows,
                         [("set(const T& v)", "T"), ("operator bool()", "bool")])

    def test_attributes_follow_the_literal_list_on_each_read(self):
        for value in ("height", "scale"):
            self.source("sdk/js/widget.ts", f"""
export class Widget extends HTMLElement {{
  static get observedAttributes(): string[] {{
    return ['src', '{value}'];
  }}
}}
""")
            table = interfaces.read("attributes widget Widget", self.root)
            self.assertEqual(table.rows, [("src",), (value,)])

    def test_computed_attributes_are_not_a_declaration(self):
        self.source("sdk/js/widget.ts", """
export class Widget extends HTMLElement {
  static get observedAttributes(): string[] {
    if (expanded) return ['width'];
    return ['height'];
  }
}
""")
        with self.assertRaises(ValueError):
            interfaces.read("attributes widget Widget", self.root)

    def test_element_members_use_the_public_signatures_only(self):
        self.source("sdk/js/widget.ts", """
export class Widget extends HTMLElement {
  get value(): string | null { return this.current; }
  set value(next: string | null) { this.current = next; }
  private refresh(): void { this.value = null; }
  step(n = 1): void { this.refresh(); }
  connectedCallback(): void { this.refresh(); }
}
""")
        table = interfaces.read("members widget Widget", self.root)
        self.assertEqual(table.rows, [("value", "string | null"), ("step(n = 1)", "void")])
