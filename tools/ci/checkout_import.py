"""Make the test interpreter import Caliper Py from this checkout without a second wheel."""

import sysconfig
from pathlib import Path

if __name__ == "__main__":
    source = Path(__file__).resolve().parents[2] / "sdk/python"
    purelib = Path(sysconfig.get_path("purelib"))
    (purelib / "caliper_repo.pth").write_text(f"{source}\n", encoding="utf-8")
