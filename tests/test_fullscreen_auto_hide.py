"""tests/verify_fullscreen_auto_hide.py 跨平台单元测试（零静默跳过 + DotIsle.Core.Poc 动态枚举 + 焦点恢复）。"""

from __future__ import annotations

import ctypes
import importlib.util
import json
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPT_PATH = REPO_ROOT / "tests" / "verify_fullscreen_auto_hide.py"


class _FakeRect(ctypes.Structure):
    _fields_ = [
        ("left", ctypes.c_long),
        ("top", ctypes.c_long),
        ("right", ctypes.c_long),
        ("bottom", ctypes.c_long),
    ]


class _FakePoint(ctypes.Structure):
    _fields_ = [("x", ctypes.c_long), ("y", ctypes.c_long)]


class _FakeMsg(ctypes.Structure):
    _fields_ = [("hwnd", ctypes.c_void_p), ("message", ctypes.c_uint)]


class _FakeFunc:
    def __init__(self, impl):
        self._impl = impl
        self.argtypes = None
        self.restype = None

    def __call__(self, *args, **kwargs):
        return self._impl(*args, **kwargs)


class FakeWin32Environment:
    """可控的 Win32 窗口/焦点/进程模拟环境，用于验证正向全链路与全部 fail-hard 负向分支。"""

    def __init__(
        self,
        *,
        tray_present: bool = True,
        fail_focus_targets: set[int] | None = None,
        center_launches: bool = True,
        resurrect_stale_on_reenable: bool = False,
        extra_island_windows: int = 0,
    ) -> None:
        self.tray_present = tray_present
        self.fail_focus_targets = set(fail_focus_targets or ())
        self.center_launches = center_launches
        self.resurrect_stale_on_reenable = resurrect_stale_on_reenable
        self.extra_island_windows = extra_island_windows

        self.monitor_rect = (0, 0, 1920, 1080)
        self.prior_hwnd = 0x1001
        self.tray_hwnd = 0x2001 if tray_present else 0
        self.center_pid = 4200
        self.center_hwnd = 0x3001
        self.island_pid = 4100
        self.next_hwnd = 0x5000

        self.foreground = self.prior_hwnd
        self.restore_calls: list[int] = []
        self.windows: dict[int, dict] = {
            self.prior_hwnd: {
                "pid": 1000,
                "tid": 1001,
                "cls": "Notepad",
                "title": "Prior",
                "visible": True,
                "iconic": False,
                "rect": (100, 100, 900, 700),
            },
        }
        if self.tray_hwnd:
            self.windows[self.tray_hwnd] = {
                "pid": 1100,
                "tid": 1101,
                "cls": "Shell_TrayWnd",
                "title": "",
                "visible": True,
                "iconic": False,
                "rect": (0, 1040, 1920, 1080),
            }

        self.island_hwnds: list[int] = []
        self.center_active = False
        self.settings: dict = {}
        self.island_enabled = True
        self.render_frames = 10
        self.renderer_generation = 1
        self.renderer_paused = False
        self.trigger_hwnd = 0
        self.trigger_monitor = 0
        self.last_hide_fullscreen = True
        self.timers: dict[str, dict] = {}
        self.timer_seq = 0
        self.re_enabled_under_tray = False

    def _spawn_island_windows(self) -> None:
        self.island_hwnds.clear()
        for idx in range(1 + self.extra_island_windows):
            hwnd = 0x4001 + idx
            self.island_hwnds.append(hwnd)
            self.windows[hwnd] = {
                "pid": self.island_pid,
                "tid": 4101,
                "cls": "DotIsle.Core.Poc",
                "title": "DotIsle POC",
                "visible": True,
                "iconic": False,
                "rect": (700, 10, 1220, 80),
            }

    def _is_fullscreen_rect(self, r: tuple[int, int, int, int]) -> bool:
        ml, mt, mr, mb = self.monitor_rect
        return r[0] <= ml + 2 and r[1] <= mt + 2 and r[2] >= mr - 2 and r[3] >= mb - 2

    def _is_eligible_fullscreen(self, hwnd: int) -> bool:
        win = self.windows.get(hwnd)
        if not win or not win["visible"] or win["iconic"]:
            return False
        if win["pid"] in {self.island_pid, self.center_pid}:
            return False
        if win["cls"] == "Shell_TrayWnd":
            return False
        return self._is_fullscreen_rect(win["rect"])

    def _is_transient_or_self(self, hwnd: int) -> bool:
        win = self.windows.get(hwnd)
        if not win:
            return False
        return win["pid"] in {self.island_pid, self.center_pid} or win["cls"] == "Shell_TrayWnd"

    def evaluate_fullscreen(self) -> tuple[bool, bool]:
        hide_cfg = bool(self.settings.get("HideIslandWhenFullscreen", True))
        fg_full = self._is_eligible_fullscreen(self.foreground)
        if not hide_cfg:
            self.trigger_hwnd = 0
            self.trigger_monitor = 0
            return False, fg_full

        if self.re_enabled_under_tray and self.resurrect_stale_on_reenable:
            # 模拟缺陷：重开配置后在托盘焦点下错误复活过期句柄
            self.trigger_hwnd = 0x5000
            self.trigger_monitor = 1
            return True, True

        if fg_full:
            self.trigger_hwnd = self.foreground
            self.trigger_monitor = 1
            return True, True

        if self.trigger_hwnd:
            if not self._is_eligible_fullscreen(self.trigger_hwnd):
                self.trigger_hwnd = 0
                self.trigger_monitor = 0
                return False, False
            if self._is_transient_or_self(self.foreground):
                return True, True
            self.trigger_hwnd = 0
            self.trigger_monitor = 0
            return False, False

        return False, False

    def build_state(self) -> dict:
        suppressed, fg_full = self.evaluate_fullscreen()
        visible = self.island_enabled and not suppressed
        if visible:
            if self.renderer_paused:
                self.renderer_paused = False
            self.render_frames += 1
            for hwnd in self.island_hwnds:
                self.windows[hwnd]["visible"] = True
        else:
            self.renderer_paused = True
            for hwnd in self.island_hwnds:
                # 若当前焦点正落在该自身窗口（临时 SW_SHOW），保持其可见态直到脚本恢复 SW_HIDE
                if self.foreground != hwnd:
                    self.windows[hwnd]["visible"] = False
        return {
            "success": True,
            "processId": self.island_pid,
            "islandVisible": visible,
            "islandEnabled": self.island_enabled,
            "foregroundFullscreen": fg_full,
            "fullscreenSuppressed": suppressed,
            "fullscreenTriggerWindow": self.trigger_hwnd,
            "fullscreenTriggerMonitor": self.trigger_monitor,
            "renderFrames": self.render_frames,
            "rendererGeneration": self.renderer_generation,
            "settings": dict(self.settings),
            "timers": [dict(t) for t in self.timers.values()],
        }

    def build_fake_modules(self):
        env = self

        class FakeKernel:
            GetCurrentThreadId = _FakeFunc(lambda: 9001)

        class FakeUser:
            MonitorFromPoint = _FakeFunc(lambda pt, flags: 1)

            def _get_monitor_info(hmon, info_ptr):
                info = info_ptr._obj
                l, t, r, b = env.monitor_rect
                info.monitor.left, info.monitor.top, info.monitor.right, info.monitor.bottom = l, t, r, b
                info.work.left, info.work.top, info.work.right, info.work.bottom = l, t, r, b - 40
                return 1

            GetMonitorInfoW = _FakeFunc(_get_monitor_info)

            def _create_window(ex, cls, title, style, x, y, width, height, *rest):
                hwnd = env.next_hwnd
                env.next_hwnd += 1
                env.windows[hwnd] = {
                    "pid": 9000,
                    "tid": 9001,
                    "cls": str(cls),
                    "title": str(title),
                    "visible": False,
                    "iconic": False,
                    "rect": (x, y, x + width, y + height),
                }
                return hwnd

            CreateWindowExW = _FakeFunc(_create_window)

            def _get_wtpid(hwnd, pid_ptr):
                win = env.windows.get(int(hwnd))
                if not win:
                    return 0
                if pid_ptr is not None:
                    pid_ptr._obj.value = win["pid"]
                return win["tid"]

            GetWindowThreadProcessId = _FakeFunc(_get_wtpid)
            IsWindow = _FakeFunc(lambda hwnd: 1 if int(hwnd) in env.windows else 0)
            IsWindowVisible = _FakeFunc(lambda hwnd: 1 if env.windows.get(int(hwnd), {}).get("visible") else 0)
            IsIconic = _FakeFunc(lambda hwnd: 1 if env.windows.get(int(hwnd), {}).get("iconic") else 0)
            GetForegroundWindow = _FakeFunc(lambda: env.foreground)

            def _set_foreground(hwnd):
                target = int(hwnd)
                if target == env.prior_hwnd:
                    env.restore_calls.append(target)
                if target in env.fail_focus_targets:
                    return 0
                win = env.windows.get(target)
                if not win:
                    return 0
                if win["pid"] == env.island_pid and not win["visible"]:
                    return 0
                env.foreground = target
                return 1

            SetForegroundWindow = _FakeFunc(_set_foreground)
            BringWindowToTop = _FakeFunc(lambda hwnd: 1)
            AllowSetForegroundWindow = _FakeFunc(lambda pid: 1)
            AttachThreadInput = _FakeFunc(lambda a, b, attach: 1)

            def _find_window(cls, title):
                if cls == "Shell_TrayWnd":
                    return env.tray_hwnd
                return 0

            FindWindowW = _FakeFunc(_find_window)

            def _show_window(hwnd, cmd):
                win = env.windows.get(int(hwnd))
                if not win:
                    return 0
                if cmd == 0:  # SW_HIDE
                    win["visible"] = False
                elif cmd == 6:  # SW_MINIMIZE
                    win["iconic"] = True
                elif cmd in {5, 9}:  # SW_SHOW / SW_RESTORE
                    win["visible"] = True
                    win["iconic"] = False
                return 1

            ShowWindow = _FakeFunc(_show_window)

            def _destroy_window(hwnd):
                env.windows.pop(int(hwnd), None)
                return 1

            DestroyWindow = _FakeFunc(_destroy_window)

            def _post_message(hwnd, msg, wparam, lparam):
                if msg == 0x0010 and int(hwnd) == env.center_hwnd:
                    env.center_active = False
                    env.windows.pop(env.center_hwnd, None)
                    return 1
                return 1

            PostMessageW = _FakeFunc(_post_message)

            def _set_window_pos(hwnd, after, x, y, cx, cy, flags):
                win = env.windows.get(int(hwnd))
                if not win:
                    return 0
                win["rect"] = (x, y, x + cx, y + cy)
                if flags & 0x0040:
                    win["visible"] = True
                    win["iconic"] = False
                return 1

            SetWindowPos = _FakeFunc(_set_window_pos)

            def _get_window_rect(hwnd, rect_ptr):
                win = env.windows.get(int(hwnd))
                if not win:
                    return 0
                l, t, r, b = win["rect"]
                rect_ptr._obj.left, rect_ptr._obj.top, rect_ptr._obj.right, rect_ptr._obj.bottom = l, t, r, b
                return 1

            GetWindowRect = _FakeFunc(_get_window_rect)

            def _get_class_name(hwnd, buf, length):
                cls = env.windows.get(int(hwnd), {}).get("cls", "")
                buf.value = cls[: length - 1]
                return len(buf.value)

            GetClassNameW = _FakeFunc(_get_class_name)

            def _get_window_text(hwnd, buf, length):
                title = env.windows.get(int(hwnd), {}).get("title", "")
                buf.value = title[: length - 1]
                return len(buf.value)

            GetWindowTextW = _FakeFunc(_get_window_text)

            def _enum_windows(cb, lparam):
                for hwnd in list(env.windows.keys()):
                    if not cb(hwnd, lparam):
                        break
                return 1

            EnumWindows = _FakeFunc(_enum_windows)
            PeekMessageW = _FakeFunc(lambda *args: 0)
            DispatchMessageW = _FakeFunc(lambda *args: 0)

        class FakeProcess:
            def __init__(self):
                self.pid = env.island_pid

            def wait(self, timeout=None):
                return 0

            def poll(self):
                return None

        class FakeRuntime:
            def __init__(self, runtime, data):
                self.runtime = runtime
                self.data = data
                self.pipe = r"\\.\pipe\LyricIsland.Settings.test.pomodoro.fake"
                self.process = None

            def launch(self, *, args=(), env=None, creationflags=0):
                settings_path = self.data / "settings.json"
                loaded = json.loads(settings_path.read_text(encoding="utf-8"))
                if "HideIslandWhenFullscreen" not in loaded:
                    loaded["HideIslandWhenFullscreen"] = True
                self._env_ref().settings = loaded
                self._env_ref().island_enabled = True
                self._env_ref().trigger_hwnd = 0
                self._env_ref().trigger_monitor = 0
                self._env_ref()._spawn_island_windows()
                self.process = FakeProcess()
                return self.request("state")

            def _env_ref(self):
                return env

            def request(self, command, value=None):
                if command == "state":
                    return env.build_state()
                if command == "update":
                    key, val = value["key"], value["value"]
                    was = env.settings.get(key, True)
                    env.settings[key] = val
                    if key == "HideIslandWhenFullscreen":
                        if not val:
                            env.trigger_hwnd = 0
                            env.trigger_monitor = 0
                        elif not was and val and env.foreground == env.tray_hwnd:
                            env.re_enabled_under_tray = True
                    (self.data / "settings.json").write_text(json.dumps(env.settings), encoding="utf-8")
                    return {"success": True}
                if command == "settings":
                    if env.center_launches:
                        env.center_active = True
                        env.windows[env.center_hwnd] = {
                            "pid": env.center_pid,
                            "tid": 4201,
                            "cls": "MyGoWindow",
                            "title": "点屿 · 控制中心",
                            "visible": True,
                            "iconic": False,
                            "rect": (300, 200, 1200, 800),
                        }
                    return {"success": True}
                if command == "toggleVisibility":
                    env.island_enabled = not env.island_enabled
                    return {"success": True}
                if command == "prepareUpdateExit":
                    (self.data / "settings.json").write_text(json.dumps(env.settings), encoding="utf-8")
                    return {"success": True}
                return {"success": True}

            def create(self, value):
                env.timer_seq += 1
                tid = f"t-{env.timer_seq}"
                env.timers[tid] = {"id": tid, "elapsedMs": 1200, "revision": 1}
                return tid

            def timer(self, tid):
                return dict(env.timers[tid])

            def act(self, tid, action):
                if action == "delete":
                    env.timers.pop(tid, None)
                return {"success": True}

            def stop(self):
                for hwnd in env.island_hwnds:
                    env.windows.pop(hwnd, None)
                env.island_hwnds.clear()
                self.process = None

        def fake_center_children(app):
            return [{"pid": env.center_pid, "name": "LyricIsland.Center.exe"}] if env.center_active else []

        fake_wintypes = types.ModuleType("ctypes.wintypes")
        fake_wintypes.DWORD = ctypes.c_uint32
        fake_wintypes.BOOL = ctypes.c_int
        fake_wintypes.HANDLE = ctypes.c_void_p
        fake_wintypes.HWND = ctypes.c_void_p
        fake_wintypes.HMENU = ctypes.c_void_p
        fake_wintypes.HINSTANCE = ctypes.c_void_p
        fake_wintypes.LPCWSTR = ctypes.c_wchar_p
        fake_wintypes.UINT = ctypes.c_uint
        fake_wintypes.WPARAM = ctypes.c_size_t
        fake_wintypes.LPARAM = ctypes.c_ssize_t
        fake_wintypes.RECT = _FakeRect
        fake_wintypes.POINT = _FakePoint
        fake_wintypes.MSG = _FakeMsg

        fake_harness = types.ModuleType("e2e_harness")
        fake_harness.Runtime = FakeRuntime
        fake_harness.WindowCallback = lambda fn: fn
        fake_harness.center_children = fake_center_children
        fake_harness.kernel = FakeKernel()
        fake_harness.user = FakeUser()
        from e2e_harness import detect_runtime_version, write_consent_json

        fake_harness.detect_runtime_version = detect_runtime_version
        fake_harness.write_consent_json = write_consent_json

        return fake_wintypes, fake_harness


def _load_script(fake_env: FakeWin32Environment):
    fake_wintypes, fake_harness = fake_env.build_fake_modules()
    injected = {
        "ctypes.wintypes": fake_wintypes,
        "e2e_harness": fake_harness,
    }
    mod_name = "_verify_fullscreen_auto_hide_under_test"
    spec = importlib.util.spec_from_file_location(mod_name, SCRIPT_PATH)
    assert spec and spec.loader
    module = importlib.util.module_from_spec(spec)
    with (
        mock.patch.dict(sys.modules, injected),
        mock.patch.object(ctypes, "wintypes", fake_wintypes, create=True),
    ):
        spec.loader.exec_module(module)
    return module


class FullscreenAutoHideE2eTests(unittest.TestCase):
    def test_island_window_classes_uses_dotisle_core_poc_only(self) -> None:
        env = FakeWin32Environment(extra_island_windows=1)
        mod = _load_script(env)
        self.assertEqual(mod.ISLAND_WINDOW_CLASSES, {"DotIsle.Core.Poc"})
        env._spawn_island_windows()
        handles = mod.island_windows(env.island_pid)
        self.assertEqual(len(handles), 2)
        for key in handles:
            self.assertTrue(key.startswith("DotIsle.Core.Poc#0x"), key)

    def test_visibility_matcher_handles_empty_and_multi_window_states(self) -> None:
        env = FakeWin32Environment()
        mod = _load_script(env)
        self.assertFalse(mod.island_window_visibility_matches({}, True, False))
        self.assertFalse(mod.island_window_visibility_matches({}, False, True))
        self.assertTrue(mod.island_window_visibility_matches({"DotIsle.Core.Poc#0x1": True}, True, False))
        self.assertFalse(
            mod.island_window_visibility_matches(
                {"DotIsle.Core.Poc#0x1": True, "DotIsle.Core.Poc#0x2": False},
                True,
                False,
            )
        )
        self.assertTrue(
            mod.island_window_visibility_matches(
                {"DotIsle.Core.Poc#0x1": False, "DotIsle.Core.Poc#0x2": False},
                False,
                True,
            )
        )
        self.assertFalse(
            mod.island_window_visibility_matches(
                {"DotIsle.Core.Poc#0x1": False, "DotIsle.Core.Poc#0x2": True},
                False,
                True,
            )
        )

    def test_full_positive_flow_passes_and_restores_prior_focus(self) -> None:
        env = FakeWin32Environment()
        mod = _load_script(env)
        with tempfile.TemporaryDirectory(prefix="fs-e2e-ok-") as tmp:
            runtime = Path(tmp) / "runtime"
            runtime.mkdir()
            report = Path(tmp) / "report.json"
            # 缩短 time.sleep 以便单测秒级完成，同时保持真实时间比较逻辑
            real_sleep = mod.time.sleep
            with mock.patch.object(mod.time, "sleep", side_effect=lambda s: real_sleep(min(s, 0.005))):
                mod.verify(runtime, report)
            payload = json.loads(report.read_text(encoding="utf-8"))
            self.assertTrue(payload["success"])
            self.assertGreaterEqual(len(payload["checks"]), 20)
            self.assertIn(env.prior_hwnd, env.restore_calls)
            self.assertEqual(env.foreground, env.prior_hwnd)

    def test_missing_tray_window_fails_hard_and_restores_prior(self) -> None:
        env = FakeWin32Environment(tray_present=False)
        mod = _load_script(env)
        with tempfile.TemporaryDirectory(prefix="fs-e2e-notray-") as tmp:
            runtime = Path(tmp) / "runtime"
            runtime.mkdir()
            report = Path(tmp) / "report.json"
            real_sleep = mod.time.sleep
            with (
                mock.patch.object(mod.time, "sleep", side_effect=lambda s: real_sleep(min(s, 0.005))),
                self.assertRaises(AssertionError) as ctx,
            ):
                mod.verify(runtime, report)
            self.assertIn("Shell_TrayWnd", str(ctx.exception))
            self.assertIn(env.prior_hwnd, env.restore_calls)

    def test_tray_focus_failure_fails_hard_without_silent_skip(self) -> None:
        env = FakeWin32Environment(fail_focus_targets={0x2001})
        mod = _load_script(env)
        with tempfile.TemporaryDirectory(prefix="fs-e2e-trayfail-") as tmp:
            runtime = Path(tmp) / "runtime"
            runtime.mkdir()
            report = Path(tmp) / "report.json"
            real_sleep = mod.time.sleep
            real_monotonic = mod.time.monotonic
            t = [0.0]

            def fast_monotonic():
                t[0] += 0.25
                return real_monotonic() + t[0]

            with (
                mock.patch.object(mod.time, "sleep", side_effect=lambda s: real_sleep(min(s, 0.001))),
                mock.patch.object(mod.time, "monotonic", side_effect=fast_monotonic),
                self.assertRaises(AssertionError) as ctx,
            ):
                mod.verify(runtime, report)
            self.assertIn("Shell_TrayWnd", str(ctx.exception))
            self.assertIn(env.prior_hwnd, env.restore_calls)

    def test_stale_handle_resurrection_fails_hard_and_unconditionally_restores_prior(self) -> None:
        env = FakeWin32Environment(resurrect_stale_on_reenable=True)
        mod = _load_script(env)
        with tempfile.TemporaryDirectory(prefix="fs-e2e-resurrect-") as tmp:
            runtime = Path(tmp) / "runtime"
            runtime.mkdir()
            report = Path(tmp) / "report.json"
            real_sleep = mod.time.sleep
            real_monotonic = mod.time.monotonic
            t = [0.0]

            def fast_monotonic():
                t[0] += 0.3
                return real_monotonic() + t[0]

            with (
                mock.patch.object(mod.time, "sleep", side_effect=lambda s: real_sleep(min(s, 0.001))),
                mock.patch.object(mod.time, "monotonic", side_effect=fast_monotonic),
                self.assertRaises(AssertionError),
            ):
                mod.verify(runtime, report)
            # 断言失败时焦点曾停留在托盘，cleanup 必须无条件恢复 prior
            self.assertIn(env.prior_hwnd, env.restore_calls)
            self.assertEqual(env.foreground, env.prior_hwnd)


if __name__ == "__main__":
    unittest.main()
