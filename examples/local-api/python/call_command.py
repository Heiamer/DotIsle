#!/usr/bin/env python3
"""Call one public DotIsle native command over the local HTTP API."""

import argparse
import json
import sys
import urllib.parse

from client import request


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", help="public command name, e.g. toggleVisibility or islandSelect")
    parser.add_argument("value_arg", nargs="?", default=None, help="optional JSON value (same as --value)")
    parser.add_argument(
        "--value",
        default=None,
        help="JSON value passed as the command value (default: {})",
    )
    parser.add_argument("--data-dir", help="DotIsle data directory (default: %%APPDATA%%\\DotIsle\\V3)")
    args = parser.parse_args()

    raw_value = args.value if args.value is not None else (args.value_arg if args.value_arg is not None else "{}")
    try:
        value = json.loads(raw_value)
    except ValueError as error:
        print(f"invalid --value JSON: {error}", file=sys.stderr)
        return 2

    path = "/api/v1/commands/" + urllib.parse.quote(args.command, safe="")
    status, payload = request("POST", path, value, data_dir=args.data_dir)
    print(json.dumps(payload, ensure_ascii=False, indent=2))
    return 1 if status >= 400 else 0


if __name__ == "__main__":
    sys.exit(main())
