"""Run the hosted Caliper Py suites with the interpreter that owns the test packages."""
import subprocess
import sys

# Hosted runners cannot guarantee a device, a window server, a notebook or an idle CPU.
# Device tests with a hosted selection report a skip when the runner has no accelerator.
HOSTED = "(not gpu or gpu(hosted=True)) and not window and not notebook and not timing"
SDK = "sdk/python/tests"
# Work stealing lets idle CPU workers take queued cases. The serial benchmark needs the CPU to itself.
SELECTIONS = (
    ((SDK, "tests/acceptance", "src/core/runner/tests"), f"{HOSTED} and not serial", ("-n", "auto", "--dist", "worksteal")),
    ((SDK,), f"serial and {HOSTED}", ()),
)


if __name__ == "__main__":
    # Each selection needs a fresh process. Report skip reasons and reject unknown marks.
    for paths, marker, workers in SELECTIONS:
        subprocess.run(
            [sys.executable, "-m", "pytest", "-q", "-rs", "-p", "no:cacheprovider",
             *workers, *paths, "-m", marker, "--strict-markers"],
            check=True,
        )
