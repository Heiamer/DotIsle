"""Unified local HTTP mock update server for DotIsle updater and preview E2E tests."""

from __future__ import annotations

import hashlib
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Self

from .polling import sha256_file


class MockUpdateFeed:
    """Local HTTP feed serving /releases, /sha, and /package.

    Supports both immediate delivery (used by verify_update_matrix.py) and
    pausable two-chunk delivery via `gated=True` (used by api_preview_smoke.py).
    """

    def __init__(
        self,
        version: str,
        *,
        package_path: Path | None = None,
        package_bytes: bytes | None = None,
        sha_override: str | None = None,
        body: str = "update e2e fixture",
        gated: bool = False,
        gate_chunk_size: int = 32768,
        gate_timeout: float = 10.0,
    ) -> None:
        self.version = version
        self.package_path = Path(package_path) if package_path is not None else None
        if package_bytes is not None:
            self.package_bytes = bytes(package_bytes)
        elif self.package_path is not None:
            self.package_bytes = self.package_path.read_bytes()
        else:
            raise ValueError("Either package_path or package_bytes must be provided to MockUpdateFeed")

        if sha_override is not None:
            self.sha = sha_override
        elif self.package_path is not None:
            self.sha = sha256_file(self.package_path)
        else:
            self.sha = hashlib.sha256(self.package_bytes).hexdigest()

        self.asset = f"LyricIsland-{version}-Portable.zip"
        self.body = body
        self.gated = gated
        self.gate_chunk_size = gate_chunk_size
        self.gate_timeout = gate_timeout
        self.fail_hash = False
        self.finish = threading.Event()
        if not gated:
            self.finish.set()

        feed = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *_: Any) -> None:
                pass

            def reply(self, data: bytes, content_type: str = "application/octet-stream") -> None:
                self.send_response(200)
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                try:
                    self.wfile.write(data)
                except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
                    pass

            def do_GET(self) -> None:
                if self.path == "/releases":
                    payload = [
                        {
                            "tag_name": "v" + feed.version,
                            "body": feed.body,
                            "assets": [
                                {"name": feed.asset, "browser_download_url": feed.base + "/package"},
                                {
                                    "name": f"LyricIsland-{feed.version}-SHA256.txt",
                                    "browser_download_url": feed.base + "/sha",
                                },
                            ],
                        }
                    ]
                    self.reply(json.dumps(payload).encode("utf-8"), "application/json")
                elif self.path == "/sha":
                    digest = "0" * 64 if feed.fail_hash else feed.sha
                    self.reply(f"{digest}  {feed.asset}\n".encode("ascii"), "text/plain")
                elif self.path == "/package":
                    if not feed.gated:
                        self.reply(feed.package_bytes)
                        return
                    self.send_response(200)
                    self.send_header("Content-Type", "application/octet-stream")
                    self.send_header("Content-Length", str(len(feed.package_bytes)))
                    self.end_headers()
                    try:
                        split_at = min(feed.gate_chunk_size, len(feed.package_bytes))
                        self.wfile.write(feed.package_bytes[:split_at])
                        feed.finish.wait(feed.gate_timeout)
                        self.wfile.write(feed.package_bytes[split_at:])
                    except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
                        pass
                else:
                    self.send_error(404)

        self.http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.base = f"http://127.0.0.1:{self.http.server_port}"
        self.endpoint = self.base + "/releases"
        self.thread = threading.Thread(target=self.http.serve_forever, daemon=True)
        self.thread.start()

    @property
    def package(self) -> bytes:
        return self.package_bytes

    def close(self) -> None:
        self.finish.set()
        self.http.shutdown()
        self.http.server_close()
        self.thread.join(timeout=5)

    def __enter__(self) -> Self:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()
