#!/usr/bin/env python3
"""Package an Apple Silicon macOS release directory for Caliper.

Builds or accepts a prebuilt Caliper.app bundle, a Caliper C++ CMake package
prefix, and a macosx_14_0_arm64 Python wheel, bundles the wheel, locked agent
runtime requirements, and install.sh into Caliper.app/Contents/Resources/,
re-signs and verifies the bundle and C++ libraries, checks the minimum macOS
14.0 target on all Mach-O binaries and the wheel, and writes:

  - Caliper-macos-arm64.dmg (unless --without-disk-image is set)
  - Caliper-macos-arm64.tar.gz
  - Caliper-cpp-macos-arm64.tar.gz
  - install.sh
  - caliper-*.whl
  - SHA256SUMS

Uses /usr/bin/hdiutil directly instead of CMake's CPack DragNDrop generator
because package_macos.py injects the wheel (`uv build --wheel`), lockfiles, and
install.sh into Caliper.app/Contents/Resources/ and re-signs Caliper.app after
the CMake build finishes, whereas CPack DragNDrop packages raw CMake install
trees before wheel injection and delegates to hdiutil underneath.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import plistlib
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from pathlib import Path
from typing import BinaryIO
from xml.parsers.expat import ExpatError

if __package__:
    from . import package_platform, wasm_views
else:
    import package_platform
    import wasm_views

REPO_ROOT = Path(__file__).resolve().parents[2]
AGENT_DIR = REPO_ROOT / "src" / "agent" / "sidecar"
UV_LOCK_SRC = AGENT_DIR / "uv.lock"
REQ_LOCK_SRC = AGENT_DIR / "requirements.lock"
INSTALL_SCRIPT_SRC = REPO_ROOT / "tools" / "package" / "install.sh"
DEMOS_JSON_SRC = REPO_ROOT / "src" / "cli" / "demos.gen.json"
BUILD_WASM_SCRIPT = REPO_ROOT / "tools" / "package" / "build_wasm.py"
CHECK_MACOS_MIN_SCRIPT = REPO_ROOT / "tools" / "ci" / "check_macos_min.py"
PACKAGE_WEB_DIR = REPO_ROOT / "sdk" / "python" / "caliper" / "_web"
EXAMPLES_MNIST_SRC = REPO_ROOT / "examples" / "mnist"

# The wheel and bundle must load on the same system as Caliper SDK
# (cmake/CaliperMacOSTarget.cmake). The installer creates a CPython 3.12 environment.
MACOS_MIN_VERSION = "14.0"
INSTALL_PYTHON = "3.12"
BUNDLE_IDENTIFIER = "ai.caliperapp.caliper"
DMG_NAME = "Caliper-macos-arm64.dmg"
DMG_VOLUME_NAME = "Caliper"
DMG_VOLUME = f"/Volumes/{DMG_VOLUME_NAME}"
ARCHIVE_NAME = "Caliper-macos-arm64.tar.gz"
CPP_ARCHIVE_NAME = "Caliper-cpp-macos-arm64.tar.gz"
INSTALLER_NAME = "install.sh"
DEMOS_JSON_NAME = "demos.json"
CHECKSUMS_NAME = "SHA256SUMS"
CPP_BUILD_TARGETS = ("caliper_cpp", "caliper_producer_shared", "caliper_embed")


class PackageError(RuntimeError):
    """Raised when a packaging prerequisite, build step, or check fails."""

    def __init__(self, message: str, *, exit_code: int = 1) -> None:
        super().__init__(message)
        self.exit_code = exit_code


def _run(
    cmd: list[str],
    *,
    cwd: Path | None = None,
    env: dict[str, str] | None = None,
) -> None:
    print("+", " ".join(cmd), flush=True)
    try:
        subprocess.run(cmd, cwd=str(cwd) if cwd else None, env=env, check=True)
    except subprocess.CalledProcessError as exc:
        raise PackageError(
            f"command failed with exit code {exc.returncode}: {' '.join(cmd)}"
        ) from exc
    except OSError as exc:
        raise PackageError(f"failed to execute {cmd[0]}: {exc}") from exc


def _find_tool(name: str, fallback: str | None = None) -> str:
    found = shutil.which(name)
    if found:
        return found
    if fallback and os.access(fallback, os.X_OK):
        return fallback
    raise PackageError(f"required tool not found on PATH: {name}")


def wasm_views_present(web_dir: Path = PACKAGE_WEB_DIR) -> bool:
    """Return True when all WebAssembly view assets exist and are non-empty."""
    for name in wasm_views.FILES:
        path = web_dir / name
        if not path.is_file() or path.stat().st_size == 0:
            return False
    return True


def sha256_file(path: Path) -> str:
    """Compute the lowercase hexadecimal SHA-256 digest of a file."""
    with path.open("rb") as fh:
        return hashlib.file_digest(fh, "sha256").hexdigest()


def write_sha256sums(out_dir: Path, filenames: list[str]) -> Path:
    """Write a standard SHA256SUMS manifest for the named files in out_dir."""
    lines: list[str] = []
    for name in filenames:
        target = out_dir / name
        if not target.is_file():
            raise PackageError(f"cannot checksum missing release file: {target}")
        lines.append(f"{sha256_file(target)}  {name}\n")
    sums_path = out_dir / CHECKSUMS_NAME
    sums_path.write_text("".join(lines), encoding="utf-8")
    return sums_path


def _ensure_wasm_views(skip_wasm: bool) -> None:
    if wasm_views_present():
        return
    if skip_wasm:
        print(
            "package_macos: WebAssembly views missing in sdk/python/caliper/_web; "
            "continuing because --skip-wasm was set",
            file=sys.stderr,
        )
        return
    if not BUILD_WASM_SCRIPT.is_file():
        raise PackageError(f"missing WASM build helper: {BUILD_WASM_SCRIPT}")
    _run([sys.executable, str(BUILD_WASM_SCRIPT)], cwd=REPO_ROOT)
    if not wasm_views_present():
        raise PackageError(
            f"WebAssembly build finished without populating {PACKAGE_WEB_DIR}"
        )


def _build_cmake_targets(work_dir: Path, targets: list[str]) -> Path:
    cmake = _find_tool("cmake")
    build_dir = work_dir / "cmake-package"
    env = dict(os.environ)
    env["MACOSX_DEPLOYMENT_TARGET"] = MACOS_MIN_VERSION

    # Ship optimized binaries and the WGSL compiler. Tests run outside the
    # bundle and the Python runtime supplies Torch.
    configure_cmd = [
        cmake,
        "-S",
        str(REPO_ROOT),
        "-B",
        str(build_dir),
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_OSX_DEPLOYMENT_TARGET={MACOS_MIN_VERSION}",
        "-DCALIPER_PACKAGE_BUILD=ON",
        "-DCALIPER_WITH_TORCH=OFF",
        "-DBUILD_TESTS=OFF",
        "-DCALIPER_WGSL_FROM_SOURCE=ON",
    ]
    if not (build_dir / "CMakeCache.txt").is_file() and shutil.which("ninja"):
        configure_cmd.extend(["-G", "Ninja"])

    _run(configure_cmd, cwd=REPO_ROOT, env=env)
    _run(
        [cmake, "--build", str(build_dir), "--target", *targets, "--parallel"],
        cwd=REPO_ROOT,
        env=env,
    )
    return build_dir


def _build_app_bundle(work_dir: Path, *, include_cpp: bool = False) -> Path:
    targets = ["caliper-bundle"]
    if include_cpp:
        targets.extend(CPP_BUILD_TARGETS)
    build_dir = _build_cmake_targets(work_dir, targets)

    bundle = build_dir / "Caliper.app"
    if not bundle.is_dir():
        raise PackageError(f"caliper-bundle did not produce {bundle}")
    return bundle


def stage_cpp_package(
    work_dir: Path,
    *,
    build_dir: Path | None = None,
    cpp_prefix: Path | None = None,
) -> Path:
    """Stage the Caliper C++ package into <work_dir>/cpp-stage/caliper-cpp."""
    cpp_stage = work_dir / "cpp-stage"
    if cpp_stage.exists():
        shutil.rmtree(cpp_stage)
    cpp_stage.mkdir(parents=True, exist_ok=True)
    staged_cpp = cpp_stage / "caliper-cpp"

    if cpp_prefix is not None:
        shutil.copytree(cpp_prefix, staged_cpp, symlinks=True)
    else:
        if build_dir is None:
            build_dir = _build_cmake_targets(work_dir, list(CPP_BUILD_TARGETS))
        cmake = _find_tool("cmake")
        _run(
            [
                cmake,
                "--install",
                str(build_dir),
                "--prefix",
                str(staged_cpp),
                "--component",
                "cpp",
            ],
            cwd=REPO_ROOT,
        )

    required_files = (
        staged_cpp / "lib" / "cmake" / "Caliper" / "CaliperConfig.cmake",
        staged_cpp / "lib" / "libcaliper_cpp.dylib",
        staged_cpp / "lib" / "libcaliper_producer.dylib",
        staged_cpp / "lib" / "libcaliper_embed.dylib",
    )
    for req in required_files:
        if not req.is_file():
            raise PackageError(f"staged C++ package lacks required file: {req}")
    return staged_cpp


def _resign_and_verify_cpp_package(staged_cpp: Path) -> list[Path]:
    lib_dir = staged_cpp / "lib"
    dylibs = sorted(p for p in lib_dir.glob("*.dylib") if p.is_file() and not p.is_symlink())
    if not dylibs:
        raise PackageError(f"staged C++ package contains no .dylib files in {lib_dir}")

    _run(["/usr/bin/xattr", "-cr", str(staged_cpp)])
    for dylib in dylibs:
        _run(["/usr/bin/codesign", "--force", "--sign", "-", str(dylib)])
        _run(["/usr/bin/codesign", "--verify", "--strict", str(dylib)])
    return dylibs


def _build_wheel(work_dir: Path, python_version: str) -> Path:
    uv = _find_tool("uv", fallback="/opt/homebrew/bin/uv")
    wheels_dir = work_dir / "wheels"
    wheels_dir.mkdir(parents=True, exist_ok=True)
    for stale in wheels_dir.glob("caliper-*.whl"):
        stale.unlink()

    env = dict(os.environ)
    env["MACOSX_DEPLOYMENT_TARGET"] = MACOS_MIN_VERSION

    wheel_cmd = [
        uv,
        "build",
        "--wheel",
        "--python",
        python_version,
        "--out-dir",
        str(wheels_dir),
    ]
    # Reuse FetchContent checkouts already populated by _build_app_bundle so the
    # wheel build avoids redundant GitHub release redirects (e.g. HTTP 618 jwt:expired).
    deps_dir = work_dir / "cmake-package" / "_deps"
    for dep_name in ("tomlplusplus", "nlohmann_json", "sternbild_tokens", "luau"):
        dep_src = deps_dir / f"{dep_name}-src"
        if dep_src.is_dir():
            wheel_cmd.extend(
                [
                    "--config-setting",
                    f"cmake.define.FETCHCONTENT_SOURCE_DIR_{dep_name.upper()}={dep_src}",
                ]
            )
    wheel_cmd.append(str(REPO_ROOT))

    _run(wheel_cmd, cwd=REPO_ROOT, env=env)

    wheels = sorted(wheels_dir.glob("caliper-*.whl"))
    if len(wheels) != 1:
        raise PackageError(
            f"expected exactly one caliper-*.whl in {wheels_dir}, found {len(wheels)}"
        )
    wheel = wheels[0]
    if "macosx_14_0_arm64" not in wheel.name:
        raise PackageError(
            f"built wheel does not carry macosx_14_0_arm64 tag: {wheel.name}"
        )
    return wheel


def _validate_inputs(
    app_bundle: Path | None,
    wheel: Path | None,
    cpp_prefix: Path | None = None,
) -> None:
    if not package_platform.builds_dmg:
        raise PackageError(
            f"package_macos.py requires Apple Silicon macOS (Darwin arm64), "
            f"got {package_platform.host}"
        )

    for required in (
        UV_LOCK_SRC,
        REQ_LOCK_SRC,
        INSTALL_SCRIPT_SRC,
        DEMOS_JSON_SRC,
        CHECK_MACOS_MIN_SCRIPT,
    ):
        if not required.is_file():
            raise PackageError(f"missing required repository file: {required}")

    if not EXAMPLES_MNIST_SRC.is_dir():
        raise PackageError(f"missing required examples directory: {EXAMPLES_MNIST_SRC}")

    if app_bundle is not None:
        if not app_bundle.is_dir():
            raise PackageError(f"--app-bundle directory does not exist: {app_bundle}")
        if not (app_bundle / "Contents" / "Info.plist").is_file():
            raise PackageError(f"--app-bundle lacks Contents/Info.plist: {app_bundle}")
        if not (app_bundle / "Contents" / "MacOS" / "caliper").is_file():
            raise PackageError(f"--app-bundle lacks Contents/MacOS/caliper: {app_bundle}")

    if wheel is not None:
        if not wheel.is_file() or not wheel.name.endswith(".whl"):
            raise PackageError(f"--wheel must point to an existing .whl file: {wheel}")

    if cpp_prefix is not None:
        if not cpp_prefix.is_dir():
            raise PackageError(f"--cpp-prefix directory does not exist: {cpp_prefix}")
        for rel in (
            Path("lib/cmake/Caliper/CaliperConfig.cmake"),
            Path("lib/libcaliper_cpp.dylib"),
            Path("lib/libcaliper_producer.dylib"),
            Path("lib/libcaliper_embed.dylib"),
            Path("include/caliper-cpp/caliper/caliper.hpp"),
            Path("include/caliper-cpp/caliper/torch.hpp"),
            Path("include/caliper-cpp/caliper/embed.hpp"),
        ):
            if not (cpp_prefix / rel).is_file():
                raise PackageError(f"--cpp-prefix lacks {rel}: {cpp_prefix}")


def stage_bundle(
    app_bundle: Path,
    wheel: Path,
    stage_dir: Path,
    *,
    uv_lock: Path = UV_LOCK_SRC,
    requirements_lock: Path = REQ_LOCK_SRC,
    install_script: Path = INSTALL_SCRIPT_SRC,
    demos_json: Path = DEMOS_JSON_SRC,
    mnist_example_dir: Path = EXAMPLES_MNIST_SRC,
) -> Path:
    """Create a clean staged Caliper.app containing the wheel, lockfiles, demos.json, install.sh, and bundled examples."""
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True, exist_ok=True)

    staged_app = stage_dir / "Caliper.app"
    shutil.copytree(app_bundle, staged_app, symlinks=True)

    resources_dir = staged_app / "Contents" / "Resources"
    py_dir = resources_dir / "python"
    py_dir.mkdir(parents=True, exist_ok=True)
    for stale in py_dir.glob("caliper-*.whl"):
        stale.unlink()

    shutil.copy2(wheel, py_dir / wheel.name)
    shutil.copy2(uv_lock, py_dir / "uv.lock")
    shutil.copy2(requirements_lock, py_dir / "requirements.lock")
    shutil.copy2(demos_json, resources_dir / DEMOS_JSON_NAME)

    bundled_installer = resources_dir / INSTALLER_NAME
    shutil.copy2(install_script, bundled_installer)
    os.chmod(bundled_installer, 0o755)

    if mnist_example_dir.is_dir():
        bundled_mnist = resources_dir / "examples" / "mnist"
        if bundled_mnist.exists():
            shutil.rmtree(bundled_mnist)
        bundled_mnist.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(
            mnist_example_dir,
            bundled_mnist,
            symlinks=False,
            ignore=shutil.ignore_patterns(".DS_Store", "__pycache__", "*.pyc", "build", "cmake-build-*"),
        )
    return staged_app


def _resign_and_verify(
    staged_app: Path,
    wheel: Path,
    cpp_dylibs: list[Path] | None = None,
) -> None:
    macos_dir = staged_app / "Contents" / "MacOS"
    caliper_bin = macos_dir / "caliper"
    mcp_bin = macos_dir / "caliper-mcp"
    if not caliper_bin.is_file():
        raise PackageError(f"staged bundle lacks Contents/MacOS/caliper: {staged_app}")

    _run(["/usr/bin/xattr", "-cr", str(staged_app)])

    if mcp_bin.is_file():
        _run(["/usr/bin/codesign", "--force", "--sign", "-", str(mcp_bin)])
    _run(["/usr/bin/codesign", "--force", "--sign", "-", str(caliper_bin)])
    _run(["/usr/bin/codesign", "--force", "--sign", "-", str(staged_app)])
    _run(["/usr/bin/codesign", "--verify", "--deep", "--strict", str(staged_app)])

    check_targets = [str(caliper_bin)]
    if mcp_bin.is_file():
        check_targets.append(str(mcp_bin))
    if cpp_dylibs:
        check_targets.extend(str(dylib) for dylib in cpp_dylibs)
    check_targets.append(str(wheel))
    _run(
        [
            sys.executable,
            str(CHECK_MACOS_MIN_SCRIPT),
            MACOS_MIN_VERSION,
            *check_targets,
        ],
        cwd=REPO_ROOT,
    )


def _image_job() -> bool:
    # Release uses the same package action. Only the separate image job can trace the host.
    return os.environ.get("GITHUB_ACTIONS") == "true" and os.environ.get("GITHUB_JOB") == "macos-image"


def _log_image_events(stream: BinaryIO, dmg_out: Path) -> None:
    # fs_usage(1) in wide mode ends each event with elapsed time, optional W and process.thread.
    # Compare the whole path field. A substring can also name a different volume or a side file.
    event = re.compile(
        r"(\d+:\d+:\d+\.\d+)\s+(\S+)\s+.*?(?<!\S)(/.*?)\s+"
        r"\d+\.\d+\s+(?:W\s+)?([^/\r\n]+\.\d+)\s*"
    )
    image = str(dmg_out)
    with stream:
        for raw in stream:
            line = raw.decode(errors="replace")
            if image not in line and DMG_VOLUME not in line:
                continue
            match = event.fullmatch(line)
            if not match:
                continue
            stamp, operation, path, process = match.groups()
            if path == image:
                target = image
            elif path == DMG_VOLUME or path.startswith(DMG_VOLUME + "/"):
                target = DMG_VOLUME
            else:
                continue
            # No raw host trace or names of files inside the app enter the job log.
            print(f"fs_usage {stamp} {operation} {target} {process}", flush=True)


@contextmanager
def _trace_image(dmg_out: Path, logger: ThreadPoolExecutor) -> Iterator[None]:
    if not _image_job():
        yield
        return

    try:
        # Kernel events require root. Never prompt or copy unfiltered diagnostics to the job.
        trace = subprocess.Popen(
            ["/usr/bin/sudo", "-n", "/usr/bin/fs_usage", "-w", "-f", "filesys"],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        )
    except OSError:
        print("Cannot start fs_usage", file=sys.stderr)
        yield
        return

    with trace:
        events = logger.submit(_log_image_events, trace.stdout, dmg_out)
        try:
            yield
        finally:
            # sudo(8) relays SIGTERM to its child. Signal only this invocation, then drain to EOF.
            try:
                if trace.poll() is None:
                    _stop_trace(trace)
                status = trace.wait()
                if status not in (0, -signal.SIGTERM):
                    print(f"fs_usage exited with status {status}", file=sys.stderr)
                events.result()
            except (OSError, ValueError, subprocess.SubprocessError):
                # Close the pipe on a failed stop. The writer then gets SIGPIPE.
                # The process context still reaps the child and preserves the package result.
                print("Cannot complete fs_usage trace", file=sys.stderr)


def _stop_trace(trace: subprocess.Popen[bytes]) -> None:
    try:
        trace.terminate()
    except PermissionError:
        # If sudo executes fs_usage in place, the unreaped child now belongs to root.
        subprocess.run(
            ["/usr/bin/sudo", "-n", "/bin/kill", "-TERM", str(trace.pid)],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True,
        )


def _image_snapshot(dmg_out: Path, hdiutil: str) -> list[str]:
    """Report the attached volume and processes with open files before cleanup."""
    lines = []
    scoped = _image_job()

    def probe(*cmd: str) -> bytes:
        lines.append(f"+ {shlex.join(cmd)}")
        try:
            result = subprocess.run(cmd, capture_output=True)
        except OSError as exc:
            lines.append("Probe unavailable" if scoped else str(exc))
            return b""
        if not scoped:
            lines.extend(data.decode(errors="replace") for data in (result.stdout, result.stderr) if data)
        lines.append(f"exit {result.returncode}")
        return result.stdout

    # The attached image can have a temporary path and a numbered mount point.
    info = probe(hdiutil, "info", "-plist")
    paths = set()
    mount_name = re.compile(rf"{re.escape(DMG_VOLUME)}( [0-9]+)?")
    try:
        for image in plistlib.loads(info)["images"]:
            backing = image.get("image-path")
            for entity in image.get("system-entities", []):
                mount = entity.get("mount-point")
                if scoped:
                    # The full plist includes other images and their owners.
                    if backing != str(dmg_out) and mount != DMG_VOLUME:
                        continue
                    if mount and mount_name.fullmatch(mount):
                        paths.add(mount)
                        lines.append(f"mount {mount}")
                    # A device can remain attached after the volume disappears.
                    device = entity.get("dev-entry", "")
                    if re.fullmatch(r"/dev/disk[0-9]+(?:s[0-9]+)*", device):
                        lines.append(f"device {device}")
                elif mount and (backing == str(dmg_out) or mount_name.fullmatch(mount)):
                    paths.add(mount)
                    if backing:
                        paths.add(backing)
    except (AttributeError, ExpatError, KeyError, TypeError, ValueError) as exc:
        lines.append("Cannot read image list" if scoped else f"Cannot read image list: {exc}")

    # lsof treats a mount point as the entire file system and a file as one file.
    if not paths:
        paths.add(DMG_VOLUME)
    paths.add(str(dmg_out))
    if scoped:
        # Ask for PID and full process name only, even for open files on the volume.
        holders = probe("lsof", "-nP", "-Fpc", "--", *sorted(paths))
        for field in holders.decode(errors="replace").splitlines():
            if re.fullmatch(r"p[0-9]+|c[^/]+", field):
                lines.append(field)
    else:
        probe("lsof", "-nP", "--", *sorted(paths))
    return lines


def _record_image_failure(
    failed: subprocess.CompletedProcess[bytes], dmg_out: Path, hdiutil: str
) -> None:
    """Keep the failed attempt and the files still open before stage cleanup."""
    lines = [
        f"+ {shlex.join(failed.args)} (exit {failed.returncode})",
        failed.stdout.decode(errors="replace"),
    ]
    lines.extend(_image_snapshot(dmg_out, hdiutil))
    record = "\n".join(lines) + "\n"
    print(record, end="", file=sys.stderr)
    try:
        with tempfile.TemporaryDirectory(dir=dmg_out.parent) as folder:
            log = Path(folder) / "disk-image.log"
            log.write_text(record, encoding="utf-8")
            log.replace(dmg_out.parent / log.name)
    except OSError as exc:
        print(f"Cannot save disk image log: {exc}", file=sys.stderr)


def _create_and_sign_dmg(staged_app: Path, work_dir: Path, out_dir: Path) -> Path:
    dmg_stage = work_dir / "dmg-stage"
    if dmg_stage.exists():
        shutil.rmtree(dmg_stage)
    dmg_stage.mkdir(parents=True, exist_ok=True)

    _run(["/bin/cp", "-a", str(staged_app), str(dmg_stage / "Caliper.app")])
    os.symlink("/Applications", dmg_stage / "Applications")

    dmg_out = out_dir / DMG_NAME
    if dmg_out.exists():
        dmg_out.unlink()

    hdiutil = _find_tool("hdiutil", fallback="/usr/bin/hdiutil")

    def log_output(reader: int) -> bytes:
        output = bytearray()
        with os.fdopen(reader, "rb") as stream:
            for line in stream:
                print(line.decode(errors="replace"), end="", flush=True)
                output.extend(line)
        return bytes(output)

    def run_image_command(*args: str) -> None:
        # A second attempt cannot show which operation failed on the first one.
        cmd = [*args, str(dmg_out)]
        print("+", shlex.join(cmd), flush=True)
        try:
            # Drain the shared pipe while the command runs, even if it never exits.
            reader, writer = os.pipe()
            with os.fdopen(writer, "wb") as sink:
                output = logger.submit(log_output, reader)
                result = subprocess.run(cmd, stdout=sink, stderr=subprocess.STDOUT)
            result.stdout = output.result()
        except OSError as exc:
            raise PackageError(f"failed to execute {cmd[0]}: {exc}") from exc
        if result.returncode:
            _record_image_failure(result, dmg_out, hdiutil)
            raise PackageError(
                f"command failed with exit code {result.returncode}: {shlex.join(cmd)}",
                exit_code=result.returncode,
            )

    # One reader drains the command pipe and one drains the trace while the command runs.
    with ThreadPoolExecutor(max_workers=2) as logger, _trace_image(dmg_out, logger):
        run_image_command(
            hdiutil, "create", "-verbose", "-volname", DMG_VOLUME_NAME,
            "-srcfolder", str(dmg_stage), "-ov", "-format", "UDZO",
        )
        run_image_command("/usr/bin/xattr", "-cr")
        run_image_command(
            "/usr/bin/codesign", "--force", "--sign", "-", "--identifier", BUNDLE_IDENTIFIER
        )
        run_image_command("/usr/bin/codesign", "--verify", "--verbose=2")
        run_image_command(hdiutil, "verify", "-verbose")
    return dmg_out


def _emit_release_artifacts(
    stage_dir: Path,
    cpp_stage_dir: Path,
    work_dir: Path,
    wheel: Path,
    out_dir: Path,
    *,
    disk_image: bool,
) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)

    artifacts = [ARCHIVE_NAME, CPP_ARCHIVE_NAME, INSTALLER_NAME, wheel.name]
    if disk_image:
        image = _create_and_sign_dmg(stage_dir / "Caliper.app", work_dir, out_dir)
        artifacts.insert(0, image.name)

    archive_path = out_dir / ARCHIVE_NAME
    tar_env = dict(os.environ)
    tar_env["COPYFILE_DISABLE"] = "1"
    _run(
        [
            "/usr/bin/tar",
            "-czf",
            str(archive_path),
            "-C",
            str(stage_dir),
            "Caliper.app",
        ],
        env=tar_env,
    )

    cpp_archive_path = out_dir / CPP_ARCHIVE_NAME
    _run(
        [
            "/usr/bin/tar",
            "-czf",
            str(cpp_archive_path),
            "-C",
            str(cpp_stage_dir),
            "caliper-cpp",
        ],
        env=tar_env,
    )

    installer_dest = out_dir / INSTALLER_NAME
    if INSTALL_SCRIPT_SRC.resolve() != installer_dest.resolve():
        shutil.copy2(INSTALL_SCRIPT_SRC, installer_dest)
    os.chmod(installer_dest, 0o755)

    wheel_dest = out_dir / wheel.name
    if wheel.resolve() != wheel_dest.resolve():
        shutil.copy2(wheel, wheel_dest)

    return write_sha256sums(out_dir, artifacts)


def package_release(
    *,
    out_dir: Path,
    app_bundle: Path | None = None,
    wheel: Path | None = None,
    cpp_prefix: Path | None = None,
    skip_wasm: bool = False,
    disk_image: bool = True,
    work_dir: Path | None = None,
    python_version: str = INSTALL_PYTHON,
) -> Path:
    """Package Caliper.app, C++ package, wheel, installer, and SHA256SUMS into out_dir."""
    _validate_inputs(app_bundle, wheel, cpp_prefix)

    tmp_ctx: tempfile.TemporaryDirectory[str] | None = None
    try:
        if work_dir is None:
            tmp_ctx = tempfile.TemporaryDirectory(prefix="caliper-package-macos-")
            resolved_work = Path(tmp_ctx.name)
        else:
            resolved_work = work_dir.resolve()
            resolved_work.mkdir(parents=True, exist_ok=True)

        if wheel is None:
            _ensure_wasm_views(skip_wasm)

        cmake_build_dir: Path | None = None
        if app_bundle is not None:
            resolved_bundle = app_bundle.resolve()
        else:
            resolved_bundle = _build_app_bundle(
                resolved_work, include_cpp=(cpp_prefix is None)
            )
            cmake_build_dir = resolved_work / "cmake-package"

        staged_cpp = stage_cpp_package(
            resolved_work,
            build_dir=cmake_build_dir,
            cpp_prefix=cpp_prefix.resolve() if cpp_prefix is not None else None,
        )
        cpp_dylibs = _resign_and_verify_cpp_package(staged_cpp)

        resolved_wheel = (
            wheel.resolve()
            if wheel is not None
            else _build_wheel(resolved_work, python_version)
        )

        stage_dir = resolved_work / "stage"
        staged_app = stage_bundle(resolved_bundle, resolved_wheel, stage_dir)
        _resign_and_verify(staged_app, resolved_wheel, cpp_dylibs)

        resolved_out = out_dir.resolve()
        sums_path = _emit_release_artifacts(
            stage_dir,
            staged_cpp.parent,
            resolved_work,
            resolved_wheel,
            resolved_out,
            disk_image=disk_image,
        )
        print(f"package_macos: wrote release artifacts to {resolved_out}")
        print(f"package_macos: checksums written to {sums_path}")
        return sums_path
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Package a distributable Apple Silicon macOS release directory."
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        required=True,
        help=(
            "Output directory for the app and C++ archives, install.sh, wheel, "
            "SHA256SUMS and, by default, Caliper-macos-arm64.dmg."
        ),
    )
    parser.add_argument(
        "--without-disk-image",
        dest="disk_image",
        action="store_false",
        help="Omit the disk image and its checksum for the required package check.",
    )
    parser.add_argument(
        "--app-bundle",
        type=Path,
        default=None,
        help="Path to a prebuilt Caliper.app bundle (builds caliper-bundle if omitted).",
    )
    parser.add_argument(
        "--wheel",
        type=Path,
        default=None,
        help="Path to a prebuilt caliper-*.whl wheel (builds wheel via uv if omitted).",
    )
    parser.add_argument(
        "--cpp-prefix",
        type=Path,
        default=None,
        help=(
            "Path to a pre-installed Caliper C++ prefix (stages via "
            "cmake --install --component cpp from cmake-package if omitted)."
        ),
    )
    parser.add_argument(
        "--skip-wasm",
        action="store_true",
        help="Skip building WebAssembly views when they are absent from sdk/python/caliper/_web.",
    )
    parser.add_argument(
        "--work-dir",
        type=Path,
        default=None,
        help="Optional working directory for CMake build, wheels, and staging.",
    )
    parser.add_argument(
        "--python",
        default=INSTALL_PYTHON,
        help="Python version for uv build --wheel (default: %(default)s).",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        package_release(
            out_dir=args.out_dir,
            app_bundle=args.app_bundle,
            wheel=args.wheel,
            cpp_prefix=args.cpp_prefix,
            skip_wasm=args.skip_wasm,
            disk_image=args.disk_image,
            work_dir=args.work_dir,
            python_version=args.python,
        )
    except PackageError as exc:
        print(f"package_macos: error: {exc}", file=sys.stderr)
        return exc.exit_code
    return 0


if __name__ == "__main__":
    sys.exit(main())
