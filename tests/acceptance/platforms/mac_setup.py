"""Stage the First Launch package for the macOS stock tests."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

from agent_instrument import Fail, ROOT


def packaged_app(args, work: Path) -> tuple[Path, Path]:
    app = Path(args.app).resolve()
    resources = app.parent.parent / "Resources"
    if list((resources / "python").glob("caliper-*.whl")):
        return app, Path(args.mcp).resolve()

    bundle = app.parent / "Caliper.app"
    if not bundle.is_dir():
        raise Fail(f"packaged acceptance needs Caliper.app beside {app}")
    uv = shutil.which("uv")
    if uv is None:
        raise Fail("packaged acceptance needs uv to build the bundled wheel")
    package = work / "package"
    wheels = package / "wheels"
    wheels.mkdir(parents=True)
    command = [uv, "build", "--wheel", "--python", "3.12", "--out-dir", str(wheels)]
    for name in ("tomlplusplus", "nlohmann_json", "sternbild_tokens", "luau"):
        source = app.parent / "_deps" / f"{name}-src"
        if source.is_dir():
            command += ["--config-setting", f"cmake.define.FETCHCONTENT_SOURCE_DIR_{name.upper()}={source}"]
    command.append(str(ROOT))
    with (package / "wheel.log").open("w") as log:
        subprocess.run(command, cwd=ROOT, env=dict(os.environ, MACOSX_DEPLOYMENT_TARGET="14.0"),
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    wheel = next(wheels.glob("caliper-*.whl"))
    sys.path.insert(0, str(ROOT / "tools" / "package"))
    import package_macos
    staged = package_macos.stage_bundle(bundle, wheel, package / "stage")
    return staged / "Contents/MacOS/caliper", staged / "Contents/MacOS/caliper-mcp"


def offline_setup(env: dict[str, str], python: str) -> None:
    # The installer normally downloads a managed interpreter and uses an empty private cache.
    # Offline, uv needs the base interpreter on PATH and the cache with the locked packages.
    env["UV_PYTHON_DOWNLOADS"] = "never"
    env["PATH"] = str(Path(python).resolve().parent) + os.pathsep + env["PATH"]
    if not env.get("UV_CACHE_DIR"):
        env["UV_CACHE_DIR"] = subprocess.check_output(
            [env.get("UV_BIN") or "uv", "cache", "dir"], env=env, text=True,
        ).strip()
