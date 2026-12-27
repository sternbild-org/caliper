"""The next restore must match the cache paths on the production runner."""
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.ci import queue_cache


class QueueCacheTest(unittest.TestCase):
    def test_handoff_preserves_modes_links_hidden_files_and_cache_version_inputs(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / "source"
            target = root / "target"
            source.mkdir()
            target.mkdir()
            (source / ".git/modules").mkdir(parents=True)
            executable = source / ".git/modules/tool"
            executable.write_text("command")
            # Git marks an executable with mode 100755. The handoff must preserve the execute bit.
            executable.chmod(0o755)
            (source / ".git/modules/link").symlink_to("tool")
            (source / "case.py").touch()
            (source / "other.txt").touch()
            # The checkdeps cache uses a glob. Submodules need hidden directories.
            paths = [".git/modules", "*.py"]
            with patch("os.getcwd", return_value=str(source)):
                queue_cache.pack(root / "artifact", "\n".join(paths), {"workspace": source})
            restored = queue_cache.unpack(root / "artifact", {"workspace": target})
            self.assertEqual(restored, paths)
            self.assertTrue((target / ".git/modules/link").is_symlink())
            self.assertEqual((target / ".git/modules/link").read_text(), "command")
            self.assertEqual((target / ".git/modules/tool").stat().st_mode, executable.stat().st_mode)
            self.assertTrue((target / "case.py").exists())
            self.assertFalse((target / "other.txt").exists())

    def test_compiler_path_uses_the_destination_runner_temp(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            cache = root / "producer/sccache"
            cache.mkdir(parents=True)
            (cache / "object").write_bytes(b"compiled")
            queue_cache.pack(root / "artifact", str(cache), {"temp": cache.parent})
            paths = queue_cache.unpack(root / "artifact", {"temp": root / "consumer"})
            restored = root / "consumer/sccache"
            self.assertEqual(paths, [str(restored)])
            self.assertEqual((restored / "object").read_bytes(), b"compiled")
