"""Batch 5 Python SDK 契约测试：403 令牌单次刷新、URL 编码与新增类型化命令覆盖。"""

from __future__ import annotations

import json
import sys
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

SDK_DIR = Path(__file__).resolve().parents[1]
if str(SDK_DIR) not in sys.path:
    sys.path.insert(0, str(SDK_DIR))

from dotisle import DotIsleClient, DotIsleError  # noqa: E402


class _MockState:
    def __init__(self) -> None:
        self.expected_token = "tok-v1"
        self.requests: list[tuple[str, str, str, object]] = []


class Batch5PythonSdkTests(unittest.TestCase):
    def setUp(self) -> None:
        self.state = _MockState()
        state = self.state

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:  # noqa: A002
                return

            def _handle(self, method: str) -> None:
                auth = self.headers.get("Authorization", "")
                length = int(self.headers.get("Content-Length", "0") or "0")
                raw = self.rfile.read(length) if length > 0 else b""
                body = json.loads(raw.decode("utf-8")) if raw else None
                state.requests.append((method, self.path, auth, body))
                if auth != f"Bearer {state.expected_token}":
                    self.send_response(403)
                    self.send_header("Content-Type", "application/json")
                    self.end_headers()
                    self.wfile.write(json.dumps({"success": False, "error": "invalid token"}).encode("utf-8"))
                    return
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(json.dumps({"success": True, "path": self.path, "body": body}).encode("utf-8"))

            def do_GET(self) -> None:  # noqa: N802
                self._handle("GET")

            def do_POST(self) -> None:  # noqa: N802
                self._handle("POST")

            def do_DELETE(self) -> None:  # noqa: N802
                self._handle("DELETE")

        self.server = HTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.tmpdir = tempfile.TemporaryDirectory()
        self.endpoint_file = Path(self.tmpdir.name) / "api-endpoint.json"
        self._write_endpoint("tok-v1")

    def tearDown(self) -> None:
        self.server.shutdown()
        self.server.server_close()
        self.tmpdir.cleanup()

    def _write_endpoint(self, token: str) -> None:
        self.endpoint_file.write_text(
            json.dumps({"apiVersion": 1, "baseUrl": f"http://127.0.0.1:{self.port}", "token": token}),
            encoding="utf-8",
        )

    def test_403_refreshes_endpoint_once_when_token_rotated(self) -> None:
        client = DotIsleClient(data_dir=self.tmpdir.name)
        self.state.expected_token = "tok-v2"
        self._write_endpoint("tok-v2")

        res = client.status()
        self.assertTrue(res["success"])
        self.assertEqual(len(self.state.requests), 2)
        self.assertEqual(self.state.requests[0][2], "Bearer tok-v1")
        self.assertEqual(self.state.requests[1][2], "Bearer tok-v2")

    def test_403_does_not_retry_when_token_unchanged(self) -> None:
        client = DotIsleClient(data_dir=self.tmpdir.name)
        self.state.expected_token = "tok-other"

        with self.assertRaises(DotIsleError) as ctx:
            client.status()
        self.assertEqual(ctx.exception.status, 403)
        self.assertEqual(len(self.state.requests), 1)

    def test_url_quoting_and_new_typed_wrappers(self) -> None:
        client = DotIsleClient(data_dir=self.tmpdir.name)

        with self.assertRaises(ValueError):
            client.command("   ")
        with self.assertRaises(ValueError):
            client.remove("")

        res_rm = client.remove("a/b?c=1")
        self.assertEqual(res_rm["path"], "/api/v1/display/a%2Fb%3Fc%3D1")

        res_peek = client.widget_peek_toggle()
        self.assertEqual(res_peek["path"], "/api/v1/commands/widgetPeekToggle")

        res_stage = client.module_stage("focus", r"C:\Temp\focus.zip")
        self.assertEqual(res_stage["path"], "/api/v1/commands/moduleStage")
        self.assertEqual(res_stage["body"], {"id": "focus", "path": r"C:\Temp\focus.zip"})

        res_reload = client.reload_settings()
        self.assertEqual(res_reload["path"], "/api/v1/commands/reloadSettings")


if __name__ == "__main__":
    unittest.main()
