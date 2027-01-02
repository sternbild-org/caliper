"""Publish the Caliper API document with the generated reference files."""

import sys
from pathlib import Path

import mkdocs_gen_files

ROOT = Path(mkdocs_gen_files.config.config_file_path).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.registry import registry, registry_openapi

with mkdocs_gen_files.open(registry_openapi.DOCUMENT_REL, "w") as out:
    out.write(registry_openapi.render(registry.load_registry(ROOT, "commands"), ROOT))
