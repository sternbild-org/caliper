"""Run the hosted Caliper Py suites with the interpreter that owns the test packages."""
import subprocess
import sys

# Hosted runners cannot guarantee a device, a window server, a notebook or an idle CPU.
HOSTED = "not gpu and not window and not notebook and not timing"
SDK = "sdk/python/tests"
# Work stealing lets idle CPU workers take queued cases. The serial benchmark needs the CPU to itself.
SELECTIONS = (
    ((SDK, "tests/acceptance", "src/core/runner/tests"), f"{HOSTED} and not serial", ("-n", "auto", "--dist", "worksteal")),
    ((SDK,), f"serial and {HOSTED}", ()),
)


if __name__ == "__main__":
    # The wire metadata test bundles the Caliper JS encoder with the pinned esbuild.
    subprocess.run(["npm", "ci", "--workspace", "sdk/js", "--no-audit", "--no-fund"], check=True)
    # Each selection needs a fresh process. Report skip reasons and reject unknown marks.
    for paths, marker, workers in SELECTIONS:
        subprocess.run(
            [sys.executable, "-m", "pytest", "-q", "-rs", "-p", "no:cacheprovider",
             *workers, *paths, "-m", marker, "--strict-markers"],
            check=True,
        )
