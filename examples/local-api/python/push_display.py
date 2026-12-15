#!/usr/bin/env python3
"""Create/update, delete, or list DotIsle HTTP display items."""

import argparse
import json
import sys
import urllib.parse

from client import request


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data-dir", help="DotIsle data directory (default: %%APPDATA%%\\DotIsle\\V3)")
    parser.add_argument("--id", default="build", help="display item id")
    parser.add_argument("--title", default="Build running", help="display title")
    parser.add_argument("--detail", default="Compiling 42%", help="optional detail line")
    parser.add_argument("--delete", action="store_true", help="delete the item instead of upserting")
    parser.add_argument("--status", action="store_true", help="show all API-managed display items")
    args = parser.parse_args()

    if args.status:
        status, payload = request("GET", "/api/v1/status", data_dir=args.data_dir)
    elif args.delete:
        encoded = urllib.parse.quote(args.id, safe="")
        status, payload = request("DELETE", "/api/v1/display/" + encoded, data_dir=args.data_dir)
    else:
        body = {"id": args.id, "title": args.title, "detail": args.detail}
        status, payload = request("POST", "/api/v1/display", body, data_dir=args.data_dir)

    print(json.dumps(payload, ensure_ascii=False, indent=2))
    return 1 if status >= 400 else 0


if __name__ == "__main__":
    sys.exit(main())
