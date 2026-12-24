"""Version 1 records use the owner PID as the file name."""
import os

VERSION = 1


def scope():
    return None


class Record:
    def _file_id(self):
        return str(self._pid)

    def _valid_scope(self):
        return True

    def _in_owner(self):
        return self._pid == os.getpid()

    def _publish(self, folder: str, body: bytes) -> bool:
        tmp = f"{self.path}.tmp.{self._pid}"
        try:
            os.unlink(tmp)
        except FileNotFoundError:
            pass
        flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0) | getattr(os, "O_CLOEXEC", 0)
        fd = os.open(tmp, flags, 0o600)
        try:
            with os.fdopen(fd, "wb") as output:
                output.write(body)
            os.replace(tmp, self.path)
        finally:
            try:
                os.unlink(tmp)
            except OSError:
                pass
        return True

    def _unlink(self):
        os.unlink(self.path)
