"""Run the shared project checks and the Mac directory lock cases."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from test_no_builder_workspace import app_env, main


def locked_recent(app_path, retry):
    import fcntl

    with tempfile.TemporaryDirectory(prefix="caliper-recent-lock-") as temporary:
        root = Path(temporary)
        for name in ("data", "user", "initial", "chosen"):
            (root / name).mkdir()
        chosen = root / "chosen"
        marker = root / "frame"
        released = root / "released"
        selected = root / "selected"
        steps = (f"page landing; landing section projects; press empty:open-project; "
                 f"landing choose {chosen}; touch {marker}; ")
        if retry:
            steps += f"wait-file {released}; landing recent chosen:OPEN,initial; "
        else:
            # The folder choice precedes the session result. The locked list cannot signal it.
            steps += f"wait-file {selected}; "
        steps += "quit"
        recent = root / "data/recent-projects.json"
        fd = os.open(root / "data", os.O_RDONLY)
        try:
            fcntl.flock(fd, fcntl.LOCK_EX)
            with subprocess.Popen(
                [app_path, "--hidden", "--workspace", str(root / "initial")],
                env=app_env(root, steps), cwd=root, text=True,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            ) as app:
                try:
                    log = []
                    workspace = f"[session] workspace not opened: {chosen}: "
                    for line in app.stdout:
                        log.append(line)
                        assert not line.startswith("[ui] stopped:"), "".join(log)
                        if not retry and line.startswith(workspace):
                            selected.touch()
                        if line.rstrip() == "[ui] touch frame":
                            assert marker.exists(), "".join(log)
                            assert not recent.exists()
                            if retry:
                                fcntl.flock(fd, fcntl.LOCK_UN)
                                released.touch()
                    assert marker.exists(), "".join(log)
                    assert app.wait() == 0, "".join(log)
                    assert any(line.rstrip() == "[ui] done" for line in log), "".join(log)
                    # The app selects the workspace even if its Builder session is unavailable.
                    assert any(line.startswith(workspace) for line in log), "".join(log)
                    if retry:
                        records = json.loads(recent.read_text())
                        assert any(Path(p["path"]) == chosen for p in records["projects"]), records
                finally:
                    fcntl.flock(fd, fcntl.LOCK_UN)
                    if app.poll() is None:
                        app.terminate()
                        app.wait()
        finally:
            os.close(fd)


if __name__ == "__main__":
    main()
    locked_recent(sys.argv[1], retry=True)
    locked_recent(sys.argv[1], retry=False)
