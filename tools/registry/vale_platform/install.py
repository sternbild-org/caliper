"""Download Vale for the registry checks into a local directory."""

import hashlib
import io
import platform
import sys
import tarfile
import zipfile
from http.client import HTTPException
from pathlib import Path
from urllib.request import urlopen

# Pin the release that preserves the registry counts with Markdown source scopes.
# SHA-256 values from https://github.com/vale-cli/vale/releases/download/v3.33.2/vale_3.33.2_checksums.txt
VERSION = "3.33.2"
ARCHIVES = {
    "Linux_64-bit.tar.gz": "ef04b950da574cc8eda6bc51293e49efae84026a6a8df7928a7f8ca0333af706",
    "Linux_arm64.tar.gz": "d2f15f127f6d495267775ca8ae86911adedff5f55792d53711470132ed933e69",
    "macOS_64-bit.tar.gz": "a04a27ebb579c58e6d33e283ad56a85bd01d695c2e1d5b8aa0c2b1594505ecb5",
    "macOS_arm64.tar.gz": "a233d15282f7853ec3ffe6803ba6343e9c1278446e899a755cc4b01fe44b017e",
    "Windows_64-bit.zip": "ea161253a39e6a05c4d2fe3989a55e6a7b65248db5e4efff6eb2dfe53a915bb5",
}


def install(directory: Path) -> None:
    system = platform.system()
    machine = platform.machine().lower()
    arch = {"x86_64": "64-bit", "amd64": "64-bit", "aarch64": "arm64"}.get(machine, machine)
    suffix = "zip" if system == "Windows" else "tar.gz"
    target = f"{'macOS' if system == 'Darwin' else system}_{arch}.{suffix}"
    if target not in ARCHIVES:
        sys.exit(f"No Vale {VERSION} archive for {system} {machine}")
    archive = f"vale_{VERSION}_{target}"
    url = f"https://github.com/vale-cli/vale/releases/download/v{VERSION}/{archive}"
    try:
        with urlopen(url) as response:
            data = response.read()
    except (OSError, HTTPException) as error:
        cause = " ".join(str(error).splitlines()) or type(error).__name__
        sys.exit(f"Cannot download {url}: {cause}")
    if hashlib.sha256(data).hexdigest() != ARCHIVES[target]:
        sys.exit(f"SHA-256 mismatch for {archive}")
    directory.mkdir(parents=True, exist_ok=True)
    if suffix == "zip":
        with zipfile.ZipFile(io.BytesIO(data)) as files:
            files.extract("vale.exe", directory)
    else:
        with tarfile.open(fileobj=io.BytesIO(data)) as files:
            files.extract("vale", directory, filter="data")


if __name__ == "__main__":
    destination = Path(sys.argv[1]).resolve()
    install(destination)
    print(destination)
