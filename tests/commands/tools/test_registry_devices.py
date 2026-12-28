"""Device mapping validation for the registry."""

import sys
import tomllib
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parents[3] / "tools"
if str(HERE / "registry") not in sys.path:
    sys.path.insert(0, str(HERE / "registry"))

import registry  # noqa: E402


class DeviceRegistryTest(unittest.TestCase):
    def test_device_mappings_are_unambiguous(self):
        data = tomllib.loads((HERE.parent / "registry/devices.toml").read_text())
        first, second, *_ = data["devices"].values()
        # A repeated key would select two adapters or hide a device from a binding.
        for key in ("value", "dlpack", "adapter", "cpp", "torch"):
            with self.subTest(key=key):
                original = second[key]
                second[key] = first[key]
                with self.assertRaisesRegex(ValueError, "duplicates"):
                    registry.validate_devices(data)
                second[key] = original

    def test_dlpack_alias_cannot_hide_a_device(self):
        data = tomllib.loads((HERE.parent / "registry/devices.toml").read_text())
        first, second, *_ = data["devices"].values()
        second["dlpack_aliases"] = [first["dlpack"]]
        with self.assertRaisesRegex(ValueError, "duplicate DLPack alias"):
            registry.validate_devices(data)

    def test_public_device_value_fits_the_cpp_byte(self):
        data = tomllib.loads((HERE.parent / "registry/devices.toml").read_text())
        # DeviceType has uint8_t storage, even when the C enum can hold more.
        next(iter(data["devices"].values()))["value"] = 2**8
        with self.assertRaisesRegex(ValueError, "outside its device type"):
            registry.validate_devices(data)
