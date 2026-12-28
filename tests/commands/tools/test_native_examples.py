"""Check the public declarations that the C++ reference shows in the page."""

import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from tools.docs.example_checks import Fence, native


class NativeExamples(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(TemporaryDirectory())
        self.root = Path(directory)
        header = self.root / "sdk/cpp/include/caliper/views.hpp"
        header.parent.mkdir(parents=True)
        header.write_text("""class Scene {
public:
    bool clear(bool recursive = true);
};
inline bool valid(const Scene& scene) {
    bool local(const Scene& scene);
    return true;
}
""")

    def check(self, body):
        return native.validate(Fence("views.md", 1, "cpp", body, "no marker"), self.root)

    def test_every_signature_must_match(self):
        first = "bool valid(const Scene& scene);\n"
        self.assertTrue(self.check(first + "bool Scene::clear(bool recursive =\n true);"))
        for change in ("bool Scene::clear(bool recursive = false);", "bool Session::clear(bool recursive = true);"):
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, "clear"):
                self.check(first + change)

    def test_a_local_declaration_is_not_a_public_signature(self):
        with self.assertRaisesRegex(ValueError, "local"):
            self.check("bool local(const Scene& scene);")

    def test_qualified_members_use_the_declared_owner(self):
        header = self.root / "sdk/cpp/include/caliper/record.hpp"
        header.write_text("struct Record {\n    bool valid() const;\n};\n")
        self.assertTrue(self.check("bool Record::valid() const;"))
        with self.assertRaisesRegex(ValueError, "no matching signature"):
            self.check("bool Record::valid();")

    def test_unsupported_owners_name_the_form(self):
        header = self.root / "sdk/cpp/include/caliper/record.hpp"
        for form in ("union Record", "class Record final", "struct Record : Base"):
            header.write_text(form + " {\n    bool valid() const;\n};\n")
            with self.subTest(form=form), self.assertRaisesRegex(ValueError, form):
                self.check("bool Record::valid() const;")

    def test_calls_and_programs_need_their_own_context(self):
        for body in ("scene.clear();", "int main() { return 0; }", "bool Scene::clear() override;"):
            with self.subTest(body=body), self.assertRaisesRegex(ValueError, "unsupported C[+][+]"):
                self.check(body)
