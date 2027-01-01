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

    def test_descriptor_signature_comes_from_the_export(self):
        self.source("sdk/instrument/include/caliper/abi.h", '#define CALIPER_DESCRIPTOR_SYMBOL "describe"\n')
        self.source(interfaces.SUGAR, 'extern "C" CALIPER_EXPORT const Descriptor* \\\n describe(void) { return nullptr; }')
        self.assertEqual(interfaces.read("descriptor", self.root).rows, [("describe", "const Descriptor* (void)")])

    def test_data_view_arguments_need_one_default_across_calls(self):
        self.source("sdk/python/caliper/_stream_calls.py", "".join(
            f"def {call}(*, dims=None, data_view=None): pass\n" for call in ("show", "points", "histogram")))
        self.source("sdk/python/caliper/_data_view_calls.py", "def offer(dims=(), *, data_view=None): pass\n")
        with self.assertRaisesRegex(ValueError, "default for dims"):
            interfaces.read("data view arguments", self.root)

    def test_events_follow_the_named_enum_without_field_comments(self):
        self.source("sdk/c/include/caliper/embed.h", """
typedef enum Other { CALIPER_EVENT_OLD } Other;
typedef enum CaliperEventType {
    /** CALIPER_EVENT_OLD */
    CALIPER_EVENT_FOCUS = 7, CALIPER_EVENT_RESIZE = 5
} CaliperEventType;
""")
        self.assertEqual(interfaces.read("events", self.root).rows,
                         [("CALIPER_EVENT_FOCUS",), ("CALIPER_EVENT_RESIZE",)])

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

    def test_constant_prefixes_select_initializers_in_source_order(self):
        self.source(interfaces.CPP, """
constexpr size_t kSize = size_t(1) << 3;
constexpr int kOther = 5;
constexpr double kRate = 2.0;
""")
        self.assertEqual(interfaces.read("constants kRate kSize", self.root).rows,
                         [("kSize", "8 (size_t(1) << 3)"), ("kRate", "2.0")])

    def test_members_include_qualified_pointers_and_stop_before_inline_methods(self):
        self.source(interfaces.CPP, """
struct View {
    const void* data = nullptr;
    std::function<View()> copy;
    int count() const { int result = 1; return result; }
};
""")
        self.assertEqual(interfaces.read("members View", self.root).rows,
                         [("data", "const void*"), ("copy", "std::function<View()>")])

    def test_method_range_keeps_the_signatures_between_its_endpoints(self):
        self.source(interfaces.CPP, """
class Handle {
public:
    int id() const;
    T value() const;
    T set(const T& v);
    bool remove();
    bool removed() const;
};
""")
        self.assertEqual(interfaces.read("methods Handle value remove", self.root).rows,
                         [("value()",), ("set(const T& v)",), ("remove()",)])

    def test_transport_methods_take_options_from_the_selected_structs(self):
        self.source(interfaces.CPP, """
struct Local { bool active = true; };
struct Remote { std::string name; };
class Session {
public:
    void start(const Local& opts = {});
    void stop();
    void attach(const std::string& url, const Remote& opts = {});
    void draw(const View& opts = {});
};
""")
        self.assertEqual(interfaces.read("transports Session Local Remote", self.root).rows,
                         [("start",), ("attach",)])

    def test_wrapper_service_id_comes_from_the_declared_table_type(self):
        self.source("sdk/instrument/include/caliper/services/sample_v1.h", """
#define CALIPER_SAMPLE_V1 "caliper.sample.v1"
typedef struct SampleV1 { void (*start)(void); } SampleV1;
""")
        self.source("sdk/instrument/include/caliper/caliper.hpp", """
class Task {
private:
    const SampleV1* t_ = nullptr;
};
""")
        self.assertEqual(interfaces.read("wrappers", self.root).rows, [("Task", "caliper.sample.v1")])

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
