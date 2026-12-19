"""Exercise a packaged DotIsle preview with isolated temporary user data."""

import argparse
import ctypes
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import uuid
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.error import HTTPError
from urllib.request import Request, urlopen


def wait_for(fn, timeout=20):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        result = fn()
        if result:
            return result
        time.sleep(0.12)
    raise TimeoutError("DotIsle did not reach the expected state")


def exercise(runtime, plugin, data):
    endpoint = data / "api-endpoint.json"
    (data / "consent.json").write_text('{"accepted":true,"acceptedAtUnix":1}', encoding="utf-8")
    pipe = "LyricIsland.Settings.test.cpp.api-" + uuid.uuid4().hex
    env = dict(
        os.environ,
        LYRICISLAND_TEST_PIPE=pipe,
        LYRICISLAND_NATIVE_DATA=str(data),
        DOTISLE_TEST_WIDGETS="1",
        DOTISLE_TEST_STORE="1",
    )
    log = (data / "native.log").open("w+b")
    with_update = UpdateFeed()
    env["DOTISLE_TEST_UPDATE_ENDPOINT"] = with_update.base + "/releases"
    native = subprocess.Popen([runtime / "LyricIsland.exe", "--demo"], env=env, cwd=runtime, stderr=log)
    try:
        wait_for(endpoint.exists)
        cfg = json.loads(endpoint.read_text(encoding="utf-8"))

        def call(route, value=None, method="GET"):
            body = None if method != "POST" else json.dumps(value).encode("utf-8")
            request = Request(
                cfg["baseUrl"] + "/api/v1/" + route,
                method=method,
                data=body,
                headers={
                    "Content-Type": "application/json",
                    "Authorization": "Bearer " + cfg["token"],
                },
            )
            try:
                with urlopen(request, timeout=18) as response:
                    return json.load(response)
            except HTTPError as error:
                raise AssertionError(f"{route}: {error.code}, {error.read().decode()}") from error

        def command(name, value=None):
            return call("commands/" + name, value, "POST")

        state = call("state")
        assert state["processId"] == native.pid
        assert state["version"] == state["bundleVersion"] == "5.6.2"
        verify_update(with_update, command, call, native.pid)
        assert "pluginInstall" in call("capabilities")["commands"]["extensions"]
        verify_quickstart(data, command, call)
        verify_interactive(data, command, call, native.pid)
        display = call("display", {"id": "qa.preview", "title": "API 验收", "ttlSeconds": 3}, "POST")
        assert display["items"][0]["componentId"] == "api:qa.preview"
        assert call("state")["activeComponent"] == "api:qa.preview"
        command("expand")
        assert call("state")["expanded"]
        command("collapse")
        assert not call("state")["expanded"]
        wait_for(lambda: not call("status")["items"])
        assert "api:qa.preview" not in call("state")["components"]
        call("display", {"id": "qa.preview", "title": "删除验收"}, "POST")
        assert not call("display/qa.preview", method="DELETE")["items"]
        installed = command("pluginInstall", {"path": str(plugin)})
        plugin_id = installed["pluginId"]
        assert plugin_id == "example.hello"
        assert set(installed["plugins"][0]["views"]) == {"island", "overview", "desktop"}
        assert "plugin:" + plugin_id in call("state")["components"]
        assert command("todoSave", {"title": "API 验收任务"})["success"]
        widget = command("widgetAdd", {"kind": "plugin", "size": "large", "config": {"pluginId": plugin_id}})
        assert any(w["id"] == widget["id"] for w in call("state")["desktopWidgets"])
        command("widgetRemove", {"id": widget["id"]})
        command("pluginEnable", {"id": plugin_id, "enabled": False})
        assert "plugin:" + plugin_id not in call("state")["components"]
        assert not command("pluginRemove", {"id": plugin_id})["plugins"]
        assert (plugin / "manifest.json").is_file()
        print(
            "PASS native: discovery, display selection/expiry/delete, expand/collapse, plugin import/disable/remove, todo, desktop registration"
        )
    except Exception:
        log.seek(0)
        time.sleep(0.5)
        print(
            f"Native diagnostic exit status: {native.poll()}, registry: {(data / 'extensions-v1.json').exists()}, log {log.read().decode(errors='replace')}",
            file=sys.stderr,
        )
        raise
    finally:
        with_update.close()
        if native.poll() is None:
            try:
                with open("\\\\.\\pipe\\" + pipe, "r+b", buffering=0) as stream:
                    stream.write(b'{"version":1,"command":"exit","value":null}\n')
                    stream.readline()
                native.wait(timeout=8)
            except (OSError, subprocess.TimeoutExpired):
                native.terminate()
                native.wait(timeout=8)
        log.close()
    wait_for(lambda: not endpoint.exists())
    print("PASS native: endpoint discovery removed on exit")


class UpdateFeed:
    package = b"isolated update fixture" * 65536
    asset = "LyricIsland-99.0.0-Portable.zip"

    def __init__(self):
        self.finish = threading.Event()
        self.fail_hash = False
        feed = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_GET(self):
                if self.path == "/releases":
                    self.reply(
                        json.dumps(
                            [
                                {
                                    "tag_name": "v99.0.0",
                                    "assets": [
                                        {"name": feed.asset, "browser_download_url": feed.base + "/package"},
                                        {
                                            "name": "LyricIsland-99.0.0-SHA256.txt",
                                            "browser_download_url": feed.base + "/sha",
                                        },
                                    ],
                                }
                            ]
                        ).encode()
                    )
                elif self.path == "/sha":
                    digest = "0" * 64 if feed.fail_hash else hashlib.sha256(feed.package).hexdigest()
                    self.reply(f"{digest}  {feed.asset}\n".encode())
                elif self.path == "/package":
                    self.send_response(200)
                    self.send_header("Content-Length", str(len(feed.package)))
                    self.end_headers()
                    try:
                        self.wfile.write(feed.package[:32768])
                        feed.finish.wait(10)
                        self.wfile.write(feed.package[32768:])
                    except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
                        pass
                else:
                    self.send_error(404)

            def reply(self, data):
                self.send_response(200)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

        self.http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.base = f"http://127.0.0.1:{self.http.server_port}"
        self.thread = threading.Thread(target=self.http.serve_forever, daemon=True)
        self.thread.start()

    def close(self):
        self.finish.set()
        self.http.shutdown()
        self.http.server_close()
        self.thread.join()


def verify_update(feed, command, call, pid):
    def status(phase, glow):
        state = call("state")
        return state["softwareUpdate"]["phase"] == phase and state["updateGlowActive"] is glow

    def set_glow(on):
        command("update", {"key": "UpdateGlowEnabled", "value": on})

    def begin():
        feed.finish.clear()
        command("updateDownload")
        wait_for(lambda: status("downloading", True))

    set_glow(True)
    assert status("idle", False)
    command("updateCheck")
    wait_for(lambda: status("available", False))
    begin()
    set_glow(False)
    assert status("downloading", False)
    set_glow(True)
    assert status("downloading", True)
    hwnd = wait_for(lambda: visible_windows("DotIsle.Core.Poc", pid))[0]
    user = ctypes.WinDLL("user32", use_last_error=True)
    send = user.SendMessageTimeoutW
    send.argtypes = [
        wintypes.HWND,
        wintypes.UINT,
        wintypes.WPARAM,
        wintypes.LPARAM,
        wintypes.UINT,
        wintypes.UINT,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    send.restype = wintypes.LPARAM
    for _ in range(20):
        result = ctypes.c_size_t()
        assert send(hwnd, 0, 0, 0, 2, 500, ctypes.byref(result)), "window failed to respond during download"
        time.sleep(0.03)
    feed.finish.set()
    wait_for(lambda: status("ready", False))
    feed.fail_hash = True
    begin()
    feed.finish.set()
    wait_for(lambda: status("failed", False))
    feed.fail_hash = False
    begin()
    command("updateCancel")
    assert status("idle", False)
    # A duplicate request while a cancelled network read unwinds must return immediately.
    start = time.monotonic()
    command("updateDownload")
    assert time.monotonic() - start < 1
    feed.finish.set()
    print("PASS 5.6.2 update: glow follows download and terminal states, switch works, window answers 20 probes")


def verify_quickstart(data, command, call):
    root = Path(__file__).resolve().parent.parent
    starter = root / "examples/plugins/first-button"
    guide = (root / "docs/PLUGIN-QUICKSTART.md").read_text(encoding="utf-8")
    snippet = guide.split("```json\n", 1)[1].split("```", 1)[0]
    copied = data / "my-timer"
    copied.mkdir()
    (copied / "manifest.json").write_text(snippet, encoding="utf-8")
    for folder, title, seconds in [(starter, "我的第一个插件计时", 120), (copied, "30 秒练习", 30)]:
        plugin_id = command("pluginInstall", {"path": str(folder)})["pluginId"]
        timer_id = command("pluginActionInvoke", {"pluginId": plugin_id, "surface": "overview", "actionId": "start"})[
            "id"
        ]
        timer = next(item for item in call("state")["timers"] if item["id"] == timer_id)
        assert timer["name"] == title and timer["duration"] == seconds and timer["running"]
        command("timerAction", {"id": timer_id, "action": "delete"})
        command("pluginRemove", {"id": plugin_id})
    print("PASS quickstart: packaged example and copied JSON both create the documented timers")


def visible_windows(window_class, pid=None):
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    windows = []

    @callback
    def find_window(hwnd, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        name = ctypes.create_unicode_buffer(128)
        user.GetClassNameW(hwnd, name, len(name))
        if (pid is None or owner.value == pid) and name.value == window_class and user.IsWindowVisible(hwnd):
            windows.append(hwnd)
        return True

    user.EnumWindows(find_window, 0)
    return windows


def click_button(hwnd, x, y, width):
    user = ctypes.WinDLL("user32", use_last_error=True)
    client = wintypes.RECT()
    assert user.GetClientRect(hwnd, ctypes.byref(client))
    scale = client.right / width
    position = round(x * scale) | (round(y * scale) << 16)
    user.SendMessageW(hwnd, 0x0201, 1, position)
    user.SendMessageW(hwnd, 0x0202, 0, position)


def verify_interactive(data, command, call, pid):
    source = Path(__file__).resolve().parent.parent / "examples/plugins/focus-remote"
    folder = data / "focus-remote"
    shutil.copytree(source, folder)
    manifest = folder / "manifest.json"
    definition = json.loads(manifest.read_text(encoding="utf-8"))
    definition["views"]["desktop"] = [
        {
            "kind": "button",
            "id": "refresh",
            "label": "刷新",
            "action": {"type": "event", "value": {"operation": "refresh"}},
        }
    ]
    manifest.write_text(json.dumps(definition), encoding="utf-8")
    plugin_id = command("pluginInstall", {"path": str(folder)})["pluginId"]
    assert call("capabilities")["pluginCards"]["buttons"] is True

    def press(surface, action_id):
        return command("pluginActionInvoke", {"pluginId": plugin_id, "surface": surface, "actionId": action_id})

    def rejected(surface, action_id):
        try:
            press(surface, action_id)
        except AssertionError as error:
            assert "422" in str(error)
        else:
            raise AssertionError(f"disallowed button succeeded: {surface}/{action_id}")

    def synchronize():
        subprocess.run([sys.executable, folder / "focus_remote.py", "--data", data, "--once"], check=True)

    rejected("island", "start")
    synchronize()

    def enabled(surface, button):
        plugin = next((item for item in call("state")["plugins"] if item["id"] == plugin_id), {})
        return any(
            item.get("id") == button and item.get("enabled") for item in plugin.get("views", {}).get(surface, [])
        )

    wait_for(lambda: enabled("island", "start"))
    command("islandSelect", "plugin:" + plugin_id)
    command("expand")
    time.sleep(1.2)
    assert call("state")["expanded"]
    island_window = wait_for(lambda: visible_windows("DotIsle.Core.Poc", pid))[0]
    click_button(island_window, 326, 155, 840)
    timer = wait_for(
        lambda: next(
            (item["id"] for item in call("state")["timers"] if item["name"] == "插件示例计时" and item["running"]), None
        ),
        timeout=5,
    )
    synchronize()
    wait_for(lambda: enabled("overview", "toggle"))
    press("overview", "toggle")
    assert any(item["id"] == timer and not item["running"] for item in call("state")["timers"])
    press("overview", "toggle")
    assert any(item["id"] == timer and item["running"] for item in call("state")["timers"])
    existing_widgets = set(visible_windows("DotIsle.DesktopWidget.Native"))
    desktop = command("widgetAdd", {"kind": "plugin", "size": "large", "config": {"pluginId": plugin_id}})["id"]
    time.sleep(0.5)
    new_widgets = wait_for(lambda: set(visible_windows("DotIsle.DesktopWidget.Native")) - existing_widgets)
    assert len(new_widgets) == 1
    click_button(next(iter(new_widgets)), 170, 312, 340)
    event = wait_for(lambda: next(iter(call("state")["pluginActions"]), None), timeout=5)
    command("widgetRemove", {"id": desktop})
    assert event["pluginId"] == plugin_id and event["surface"] == "desktop"
    assert event["actionId"] == "refresh" and event["value"] == {"operation": "refresh"}
    command("pluginEnable", {"id": plugin_id, "enabled": False})
    rejected("desktop", "refresh")
    command("timerAction", {"id": timer, "action": "delete"})
    command("pluginRemove", {"id": plugin_id})
    print(
        "PASS native: real island and desktop button clicks, dynamic action binding, pause/resume, custom event, disabled action rejection"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runtime", type=Path)
    parser.add_argument("plugin", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="dotisle-api-smoke-") as directory:
        exercise(args.runtime.resolve(), args.plugin.resolve(), Path(directory))


if __name__ == "__main__":
    main()
