"""Extract the current Stroke Evidence piece versions from the shipped blueprint."""

import sys
import tomllib
from pathlib import Path

blueprint, output = map(Path, sys.argv[1:])
programs = tomllib.loads(blueprint.read_text(encoding="utf-8"))["program"]
pins = [item["piece"] for item in programs if "piece" in item]
lines = [f'inline constexpr unsigned {pin["name"]} = {pin["version"]};' for pin in pins]
output.write_text("namespace caliper_host::stroke::current {\n" + "\n".join(lines) + "\n}\n", encoding="utf-8")
