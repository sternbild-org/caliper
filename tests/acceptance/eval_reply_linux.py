"""Check evaluation replies with Caliper App and Caliper MCP from one Linux installation."""

import argparse
import os
import sys
from pathlib import Path

from agent_instrument import Fail
from eval_reply import check_replies
from platforms.desktop import NoGpu, check_stock_gpu


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--captures", type=Path, required=True)
    args = parser.parse_args()
    args.mcp = args.app.with_name("caliper-mcp")
    args.python = sys.executable
    args.data_dir = os.environ["CALIPER_MNIST_DATA_DIR"]
    args.captures.mkdir(parents=True, exist_ok=True)
    try:
        check_stock_gpu(args, Fail)
        check_replies(args, args.work, args.captures)
    except NoGpu as error:
        print(f"Evaluation reply acceptance skipped: {error}")
        return 1 if os.environ.get("CALIPER_REQUIRE_GPU") == "1" else 77
    except Fail as error:
        print(f"Evaluation reply acceptance failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
