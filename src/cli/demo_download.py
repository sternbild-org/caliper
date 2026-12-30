"""Download a model snapshot from Hugging Face Hub into the demo's model folder."""

import sys

from huggingface_hub import snapshot_download

snapshot_download(repo_id=sys.argv[1], local_dir=sys.argv[2])
