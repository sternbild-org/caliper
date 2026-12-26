"""Generate the isolated conformance build with the production generators."""

import sys
import tomllib
from pathlib import Path

root, out = map(Path, sys.argv[1:])
sys.path.insert(0, str(root / "tools" / "registry"))
import registry_devices as generator

source = root / "registry/devices.toml"
fixture = Path(__file__).with_name("devices.toml")
data = tomllib.loads(source.read_text() + "\n" + fixture.read_text())
generator.validate(data)
# The fixture needs the same enum in every translation unit. Keep the public
# header and production tables outside this target's include path override.
service = Path("caliper/services/device_v1.h")
original = (root / "sdk/instrument/include" / service).read_text()
before, rest = original.split("    // BEGIN generated device kinds\n")
_, after = rest.split("    // END generated device kinds\n")
(out / service).parent.mkdir(parents=True, exist_ok=True)
(out / service).write_text(before + generator.c_enum(data) + after)
(out / "compute").mkdir(exist_ok=True)
(out / "compute/devices_gen.h").write_text(generator.header(data))
(out / "devices.gen.cmake").write_text(generator.cmake(data))
