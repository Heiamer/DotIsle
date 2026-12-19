"""Publish a short-lived status to the running DotIsle host."""

import argparse
import json
from pathlib import Path
from urllib.request import Request, urlopen


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("data", type=Path, help="the active DotIsle data directory")
    parser.add_argument("title")
    parser.add_argument("--detail", default="")
    args = parser.parse_args()
    discovery = json.loads((args.data / "api-endpoint.json").read_text(encoding="utf-8"))
    payload = json.dumps({"id": "example.python", "title": args.title, "detail": args.detail, "ttlSeconds": 15}).encode(
        "utf-8"
    )
    request = Request(
        discovery["baseUrl"] + "/api/v1/display",
        data=payload,
        headers={
            "Authorization": "Bearer " + discovery["token"],
            "Content-Type": "application/json",
        },
    )
    with urlopen(request, timeout=20) as response:
        result = json.load(response)
    print(result["selectedComponent"])


if __name__ == "__main__":
    main()
