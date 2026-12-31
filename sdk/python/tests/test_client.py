import json
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, ClassVar

from dotisle import (
    COMMANDS,
    DotIsleClient,
    DotIsleError,
    __version__,
    builtin_icon,
    find_endpoint,
    icon_from_file,
)


class FakeDotIsle(BaseHTTPRequestHandler):
    token = "test-token"
    requests: ClassVar[list[tuple[str, Any]]] = []
    actions: ClassVar[list[dict[str, Any]]] = []
    pending_resume: ClassVar[dict[str, Any] | None] = None

    def log_message(self, *args):
        pass

    def _send(self, status, payload):
        body = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _authorized(self):
        if self.headers.get("Authorization") != "Bearer " + self.token:
            self._send(403, {"success": False, "error": "loopback authorization required"})
            return False
        return True

    def do_POST(self):
        if not self._authorized():
            return
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length).decode("utf-8"))
        FakeDotIsle.requests.append((self.path, body))
        if self.path == "/api/v1/display":
            if body.get("title") == "reject":
                self._send(422, {"success": False, "error": "展示标题不能为空"})
                return
            self._send(200, {"success": True, "items": [body], "selectedComponent": "api:" + body["id"]})
            return
        if self.path.startswith("/api/v1/commands/"):
            self._send(200, {"success": True, "command": self.path.rsplit("/", 1)[-1], "value": body})
            return
        self._send(404, {"success": False, "error": "unknown endpoint"})

    def do_GET(self):
        if not self._authorized():
            return
        if self.path == "/api/v1/capabilities":
            self._send(200, {"success": True, "apiVersion": 1,
                             "commands": {"island": ["expand", "collapse"], "media": ["media"]}})
            return
        if self.path == "/api/v1/state":
            payload = {"success": True, "apiDisplayActions": list(FakeDotIsle.actions)}
            if FakeDotIsle.pending_resume is not None:
                payload["focusResume"] = FakeDotIsle.pending_resume
            self._send(200, payload)
            return
        if self.path == "/api/v1/status":
            self._send(200, {"success": True, "items": [], "selectedComponent": "music", "islandVisible": True})
            return
        self._send(404, {"success": False, "error": "unknown endpoint"})


class ClientTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), FakeDotIsle)
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()
        address = f"127.0.0.1:{cls.server.server_port}"
        cls.tmp = tempfile.TemporaryDirectory()
        cls.data_dir = Path(cls.tmp.name)
        (cls.data_dir / "api-endpoint.json").write_text(json.dumps({
            "apiVersion": 1, "baseUrl": "http://" + address,
            "wsUrl": "ws://" + address + "/api/v1/ws", "token": FakeDotIsle.token,
        }), encoding="utf-8")

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.tmp.cleanup()

    def setUp(self):
        FakeDotIsle.requests.clear()
        FakeDotIsle.actions.clear()
        FakeDotIsle.pending_resume = None

    def last_command(self):
        path, body = FakeDotIsle.requests[-1]
        self.assertTrue(path.startswith("/api/v1/commands/"))
        return path.rsplit("/", 1)[-1], body

    def test_version_matches_release(self):
        self.assertEqual(__version__, "6.0.3")

    def test_discovery_and_rich_push(self):
        discovery = find_endpoint(self.data_dir)
        self.assertEqual(discovery["apiVersion"], 1)
        client = DotIsleClient(self.data_dir)
        result = client.push("example.build", "构建完成", "8/8", ttl_seconds=30, icon=builtin_icon("rocket"),
                             progress=0.75, link=r"C:\Projects\demo", options=["打开目录", "知道了"])
        self.assertTrue(result["success"])
        path, body = FakeDotIsle.requests[-1]
        self.assertEqual(path, "/api/v1/display")
        self.assertEqual(body["icon"], "builtin:rocket")
        self.assertEqual(body["progress"], 0.75)
        self.assertEqual(body["link"], r"C:\Projects\demo")
        self.assertEqual(body["options"], ["打开目录", "知道了"])
        self.assertEqual(body["ttlSeconds"], 30)

    def test_indeterminate_and_validation(self):
        client = DotIsleClient(self.data_dir)
        client.push("example.ind", "同步中", indeterminate=True, progress=0.2)
        _, body = FakeDotIsle.requests[-1]
        self.assertTrue(body["indeterminate"])
        self.assertNotIn("progress", body)
        with self.assertRaises(ValueError):
            client.push("Bad ID", "x")
        with self.assertRaises(ValueError):
            client.push("example.p", "x", progress=1.5)
        with self.assertRaises(ValueError):
            client.push("example.p", "x", options=[])
        with self.assertRaises(ValueError):
            builtin_icon("does-not-exist")

    def test_icon_from_file(self):
        png = b"\x89PNG\r\n\x1a\n" + b"\x00" * 16
        with tempfile.NamedTemporaryFile(suffix=".png", delete=False) as handle:
            handle.write(png)
            name = handle.name
        try:
            spec = icon_from_file(name)
        finally:
            Path(name).unlink()
        self.assertTrue(spec.startswith("data:image/png;base64,"))

    def test_error_payload(self):
        client = DotIsleClient(self.data_dir)
        with self.assertRaises(DotIsleError) as caught:
            client.push("example.reject", "reject")
        self.assertEqual(caught.exception.status, 422)
        self.assertIn("标题", str(caught.exception))

    def test_command_and_wait_action(self):
        client = DotIsleClient(self.data_dir)
        self.assertTrue(client.command("expand")["success"])
        self.assertEqual(FakeDotIsle.requests[-1], ("/api/v1/commands/expand", None))
        FakeDotIsle.actions.append({"sequence": 4, "id": "example.build", "index": 1, "option": "知道了"})
        event = client.wait_action("example.build", after_sequence=0, timeout=1.0, interval=0.05)
        self.assertEqual(event["index"], 1)
        self.assertIsNone(client.wait_action("example.build", after_sequence=4, timeout=0.05, interval=0.01))

    def test_island_and_media_methods(self):
        client = DotIsleClient(self.data_dir)
        client.expand()
        self.assertEqual(self.last_command(), ("expand", None))
        client.set_island_state("collapsed")
        self.assertEqual(self.last_command()[0], "collapse")
        client.select_component("api:example.build")
        self.assertEqual(self.last_command(), ("islandSelect", "api:example.build"))
        client.cycle_component(-1)
        self.assertEqual(self.last_command(), ("islandCycle", -1))
        client.identify_monitors()
        self.assertEqual(self.last_command(), ("identifyMonitors", None))
        client.media_seek(42)
        self.assertEqual(self.last_command(), ("media", {"action": "seek", "seconds": 42.0}))
        client.media_next()
        self.assertEqual(self.last_command(), ("media", {"action": "next"}))
        client.update_persistent({"mode": "always", "widgets": []})
        self.assertEqual(self.last_command(), ("updatePersistent", {"persistent": {"mode": "always", "widgets": []}}))
        with self.assertRaises(ValueError):
            client.set_island_state("unknown")

    def test_timer_todo_and_settings_methods(self):
        client = DotIsleClient(self.data_dir)
        stages = [{"name": "专注", "seconds": 1500}, {"name": "休息", "seconds": 300}]
        client.timer_create("workflow", "写作", stages=stages, start_paused=True)
        name, body = self.last_command()
        self.assertEqual(name, "timerCreate")
        self.assertEqual(body["stages"], stages)
        self.assertTrue(body["startPaused"])
        self.assertNotIn("duration", body)
        client.timer_action("clock-1", "resume", revision=3)
        self.assertEqual(self.last_command(), ("timerAction", {"id": "clock-1", "action": "resume", "revision": 3}))
        client.todo_save("同步构建结果", todo_id="todo-1", date="2026-12-18", time="09:30")
        name, body = self.last_command()
        self.assertEqual(name, "todoSave")
        self.assertEqual((body["id"], body["title"], body["date"], body["time"]), ("todo-1", "同步构建结果", "2026-12-18", "09:30"))
        client.todo_snooze("todo-1", 60)
        self.assertEqual(self.last_command(), ("todoSnooze", {"id": "todo-1", "minutes": 60}))
        client.update_setting("SettingsTheme", "Dark")
        self.assertEqual(self.last_command(), ("update", {"key": "SettingsTheme", "value": "Dark"}))
        client.open_settings(page="extensions")
        self.assertEqual(self.last_command(), ("settings", {"page": "extensions"}))

    def test_focus_resume_reads_state(self):
        client = DotIsleClient(self.data_dir)
        with self.assertRaises(ValueError):
            client.focus_resume()
        FakeDotIsle.pending_resume = {"ids": ["clock-1"], "generation": 7, "prompted": False}
        client.focus_resume()
        self.assertEqual(self.last_command(), ("focusResume", {"generation": 7, "ids": ["clock-1"]}))

    def test_extensions_widgets_updates_and_catalog(self):
        client = DotIsleClient(self.data_dir)
        client.plugin_install(r"C:\Plugins\hello")
        self.assertEqual(self.last_command(), ("pluginInstall", {"path": r"C:\Plugins\hello"}))
        client.plugin_action_invoke("example.hello", "refresh")
        self.assertEqual(self.last_command(), ("pluginActionInvoke",
                                               {"pluginId": "example.hello", "surface": "island", "actionId": "refresh"}))
        client.widget_add("plugin", size="large", config={"pluginId": "example.hello"})
        self.assertEqual(self.last_command(), ("widgetAdd", {"kind": "plugin", "size": "large", "config": {"pluginId": "example.hello"}}))
        client.widget_update("w-1", config_patch={"city": "上海"})
        self.assertEqual(self.last_command(), ("widgetUpdate", {"id": "w-1", "configPatch": {"city": "上海"}}))
        client.weather_set_city("上海")
        self.assertEqual(self.last_command(), ("weatherSetCity", {"city": "上海"}))
        client.update_channel("beta")
        self.assertEqual(self.last_command(), ("updateChannel", "beta"))
        client.extension_set_enabled("hydration", True)
        self.assertEqual(self.last_command(), ("extensionSetEnabled", {"id": "hydration", "enabled": True}))
        commands = client.public_commands()
        self.assertEqual(commands["island"], ["expand", "collapse"])
        snapshot = client.wait_state(lambda state: state.get("success") is True, timeout=0.1, interval=0.01)
        self.assertTrue(snapshot["success"])

    def test_catalog_matches_localapi_allowlist(self):
        import re
        source = Path(__file__).resolve().parents[3] / "Go" / "settings-center" / "localapi" / "commands.go"
        text = source.read_text(encoding="utf-8")
        parsed = {group: re.findall(r'"([A-Za-z]+)"', body)
                  for group, body in re.findall(r'"(\w+)":\s*\{([^}]*)\}', text)}
        self.assertEqual({group: list(names) for group, names in COMMANDS.items()}, parsed)
        self.assertIn("reloadSettings", COMMANDS["settings"])
        self.assertIn("hotkeyStatus", COMMANDS["settings"])
        self.assertIn("hotkeyUpdate", COMMANDS["settings"])
        self.assertIn("hotkeyReset", COMMANDS["settings"])
        self.assertIn("usbList", COMMANDS["system"])
        self.assertIn("usbEject", COMMANDS["system"])
        self.assertIn("usbOpen", COMMANDS["system"])
        self.assertIn("systemToggleStatus", COMMANDS["system"])
        self.assertIn("systemToggle", COMMANDS["system"])
        self.assertIn("audioOutputList", COMMANDS["system"])
        self.assertIn("audioOutputSwitch", COMMANDS["system"])
        self.assertIn("bluetoothDeviceList", COMMANDS["system"])
        self.assertIn("bluetoothDeviceControl", COMMANDS["system"])
        self.assertIn("aiSessionRespond", COMMANDS["extensions"])
        self.assertIn("calendarRefresh", COMMANDS["extensions"])
        self.assertIn("calendarTestSource", COMMANDS["extensions"])
        self.assertIn("mailNotify", COMMANDS["extensions"])
        self.assertIn("productivity", COMMANDS)
        self.assertEqual(len(COMMANDS["productivity"]), 24)

    def test_widget_deck_apply_sends_canonical_mode_payload(self):
        client = DotIsleClient(self.data_dir)
        widgets = [{"id": "w1", "kind": "clock", "size": "small"}]
        glass = {"backdropMode": "live", "refraction": 0.72}
        client.widget_deck_apply(widgets, mode="append", glass=glass)
        cmd, body = self.last_command()
        self.assertEqual(cmd, "widgetDeckApply")
        self.assertEqual(body, {"mode": "append", "widgets": widgets, "glass": glass})
        self.assertNotIn("replace", body)

        client.widget_deck_apply(widgets, mode="replace")
        cmd2, body2 = self.last_command()
        self.assertEqual(cmd2, "widgetDeckApply")
        self.assertEqual(body2, {"mode": "replace", "widgets": widgets})


class SecurityBoundaryTests(unittest.TestCase):
    def test_validate_loopback_base_url_rejects_external_scheme_credentials_and_bad_ports(self):
        from dotisle import validate_loopback_base_url

        self.assertEqual(validate_loopback_base_url("http://127.0.0.1:18080"), "http://127.0.0.1:18080")
        self.assertEqual(validate_loopback_base_url("http://127.0.0.1:65535/"), "http://127.0.0.1:65535")

        bad_urls = [
            "",
            "https://127.0.0.1:18080",
            "http://localhost:18080",
            "http://0.0.0.0:18080",
            "http://[::1]:18080",
            "http://[::1:18080",
            "http://127.0.0.1:1３",
            "http://evil.example.com:18080",
            "http://192.168.1.10:18080",
            "http://user:pass@127.0.0.1:18080",
            "http://127.0.0.1@evil.example.com:18080",
            "http://127.0.0.1:0",
            "http://127.0.0.1:65536",
            "http://127.0.0.1",
            "http://127.0.0.1:18080/api",
            "file:///etc/passwd",
        ]
        for bad in bad_urls:
            with self.subTest(base_url=bad):
                with self.assertRaises(DotIsleError):
                    validate_loopback_base_url(bad)
                with self.assertRaises(DotIsleError):
                    DotIsleClient(endpoint={"apiVersion": 1, "baseUrl": bad, "token": "secret"})

    def test_redirects_are_blocked_and_token_is_not_leaked(self):
        leaked_headers: list[str] = []

        class TargetHandler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                leaked_headers.append(self.headers.get("Authorization") or "")
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b'{"success": true}')

        target_server = ThreadingHTTPServer(("127.0.0.1", 0), TargetHandler)
        target_thread = threading.Thread(target=target_server.serve_forever, daemon=True)
        target_thread.start()
        target_url = f"http://127.0.0.1:{target_server.server_port}/steal"

        class RedirectHandler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                self.send_response(302)
                self.send_header("Location", target_url)
                self.end_headers()

        redirect_server = ThreadingHTTPServer(("127.0.0.1", 0), RedirectHandler)
        redirect_thread = threading.Thread(target=redirect_server.serve_forever, daemon=True)
        redirect_thread.start()
        try:
            client = DotIsleClient(endpoint={
                "apiVersion": 1,
                "baseUrl": f"http://127.0.0.1:{redirect_server.server_port}",
                "token": "top-secret-bearer-token",
            })
            with self.assertRaises(DotIsleError) as caught:
                client.status()
            self.assertEqual(caught.exception.status, 302)
            self.assertIn("重定向", str(caught.exception))
            self.assertEqual(leaked_headers, [])
        finally:
            redirect_server.shutdown()
            redirect_server.server_close()
            target_server.shutdown()
            target_server.server_close()

    def test_discovery_prioritizes_appdata_and_requires_portable_for_cwd(self):
        import os
        from unittest import mock

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            appdata_root = root / "appdata"
            appdata_ep = appdata_root / "DotIsle" / "V3" / "api-endpoint.json"
            appdata_ep.parent.mkdir(parents=True)
            appdata_ep.write_text(json.dumps({
                "apiVersion": 1, "baseUrl": "http://127.0.0.1:41001", "token": "appdata-token",
            }), encoding="utf-8")

            cwd_root = root / "untrusted_cwd"
            cwd_ep = cwd_root / "Data" / "api-endpoint.json"
            cwd_ep.parent.mkdir(parents=True)
            cwd_ep.write_text(json.dumps({
                "apiVersion": 1, "baseUrl": "http://127.0.0.1:41002", "token": "cwd-token",
            }), encoding="utf-8")

            old_cwd = Path.cwd()
            try:
                os.chdir(cwd_root)
                with mock.patch.dict(os.environ, {"APPDATA": str(appdata_root), "DOTISLE_DATA": ""}, clear=False):
                    # 默认模式优先读取 %APPDATA%\DotIsle\V3\api-endpoint.json
                    ep = find_endpoint()
                    self.assertEqual(ep["token"], "appdata-token")
                    self.assertEqual(ep["baseUrl"], "http://127.0.0.1:41001")

                with mock.patch.dict(os.environ, {"APPDATA": str(root / "missing_appdata"), "DOTISLE_DATA": ""}, clear=False):
                    # 默认模式下不会回退读取当前工作目录 ./Data/api-endpoint.json
                    with self.assertRaises(FileNotFoundError):
                        find_endpoint()
                    # 仅在显式 portable=True 时回退读取 ./Data/api-endpoint.json
                    ep_portable = find_endpoint(portable=True)
                    self.assertEqual(ep_portable["token"], "cwd-token")
                    self.assertEqual(ep_portable["baseUrl"], "http://127.0.0.1:41002")
            finally:
                os.chdir(old_cwd)


if __name__ == "__main__":
    unittest.main()
