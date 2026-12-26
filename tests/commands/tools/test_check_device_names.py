"""Boundary cases for device selection."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools" / "boundaries"))
import check_device_names as check


class DeviceNamesTest(unittest.TestCase):
    words = check.names(check.ROOT)

    def rejects(self, source, path="example.py"):
        self.assertTrue(list(check.violations(path, source, self.words)))

    def test_indexed_framework_device(self):
        self.rejects('t.to("cuda:1")')

    def test_framework_attribute(self):
        self.rejects("torch.backends.mps.is_available()")

    def test_vendor_literal(self):
        self.rejects('name == "NVIDIA"')

    def test_cpp_vendor_identifier(self):
        self.rejects("bool is_amd_device();", "example.cpp")

    def test_framework_helper_name(self):
        self.rejects("def _cuda_stage(): pass")

    def test_cpp_host_kind(self):
        self.rejects("kind == DeviceType::CPU", "example.hpp")

    def test_duplicate_protocol_lookup(self):
        self.rejects("t.__dlpack_device__()")

    def test_native_kind(self):
        self.rejects("find(CALIPER_DEV_METAL);", "example.cpp")

    def test_cpp_device_predicate(self):
        self.rejects("if (t.is_cuda()) return;", "example.hpp")

    def test_documentation_is_not_dispatch(self):
        self.assertFalse(list(check.violations("example.py", '"""CUDA"""\nreturn_value = caps.stream_ordered', self.words)))


if __name__ == "__main__":
    unittest.main()
