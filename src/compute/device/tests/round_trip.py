"""Two independent processes exchange bytes through one named segment."""

import base64
import subprocess
import sys
import uuid

executable, adapter = sys.argv[1:]
# Base64 keeps a complete UUID within the macOS POSIX shared memory name limit.
name = base64.urlsafe_b64encode(uuid.uuid4().bytes).decode().rstrip("=")
args = [executable, adapter, name]
# Propagate the GPU suite exit code to CTest before either peer starts.
unit = subprocess.run([*args, "unit"])
if unit.returncode:
    sys.exit(unit.returncode)
with subprocess.Popen(
    [*args, "producer"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True
) as producer:
    # The producer publishes only after it writes the data. An EOF on either
    # pipe also ends the peer when a check fails.
    if producer.stdout.readline() != "published\n":
        raise RuntimeError("Producer did not publish a segment")
    subprocess.run([*args, "reader"], check=True)
    producer.communicate("complete\n")
    if producer.returncode:
        raise RuntimeError("Producer did not receive the reader's write")
