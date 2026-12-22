#!/bin/sh
# The entry point of a session container (docs/development/session-containers.md).
# tini starts this script as its child, and the script replaces itself with the
# app, so that the signals of docker stop reach the app.
set -eu
# Each file and folder that the session creates is private to the person: the
# default umask of 022 would let other users of the machine read the journal and
# the run logs in the data folder.
umask 077
# The access token comes from a file that Docker mounts read-only, so that it is
# not in the process list, the image, the environment or the container log.
exec /opt/caliper/bin/caliper --headless --api --api-token-file /run/secrets/caliper-api-token "$@"
