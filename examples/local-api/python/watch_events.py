#!/usr/bin/env python3
"""Subscribe to DotIsle WebSocket events and print JSON messages."""

import argparse
import json
import sys

from client import WebSocket


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--data-dir", help="DotIsle data directory (default: %%APPDATA%%\\DotIsle\\V3)")
    parser.add_argument("--event", default="", help="only print events with this name (hello is always printed)")
    parser.add_argument("--count", type=int, default=0, help="stop after this many printed messages (0 = unlimited)")
    args = parser.parse_args()

    socket = WebSocket(args.data_dir)
    printed = 0
    try:
        while True:
            text = socket.recv()
            try:
                message = json.loads(text)
            except ValueError:
                print(text, flush=True)
                printed += 1
            else:
                if args.event and message.get("type") != "hello" and message.get("event") != args.event:
                    continue
                print(json.dumps(message, ensure_ascii=False), flush=True)
                printed += 1
            if args.count > 0 and printed >= args.count:
                break
    except (KeyboardInterrupt, EOFError):
        pass
    finally:
        socket.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
