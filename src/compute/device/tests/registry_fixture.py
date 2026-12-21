"""Generate the isolated conformance build with the production generators."""

import sys
import tomllib
from pathlib import Path

root, out = map(Path, sys.argv[1:])
sys.path.insert(0, str(root / "tools"))
import registry_devices as generator

source = root / "registry/devices.toml"
fixture = Path(__file__).with_name("devices.toml")
extra = fixture.read_text()
data = tomllib.loads(source.read_text() + "\n" + extra)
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
# The test adapter delegates storage to the CPU. Other public kinds need
# their enum values, but the fixture does not use their drivers.
devices = {"CPU": data["devices"]["CPU"], **tomllib.loads(extra)["devices"]}
(out / "devices.gen.cmake").write_text(generator.cmake({"devices": devices}))
