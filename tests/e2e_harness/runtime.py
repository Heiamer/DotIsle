"""Shared packaged Runtime driver and Win32 window/process helpers for DotIsle E2E scripts."""

from __future__ import annotations

import ctypes
import os
import subprocess
import time
import uuid
from pathlib import Path
from typing import Any

from .consent import write_consent_json, write_isolated_settings
from .pipe import wait_pipe_request
from .polling import wait_until

if os.name == "nt":
    from ctypes import wintypes as w

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.WaitNamedPipeW.argtypes = [w.LPCWSTR, w.DWORD]
    kernel.WaitNamedPipeW.restype = w.BOOL
    kernel.PeekNamedPipe.argtypes = [
        w.HANDLE,
        ctypes.c_void_p,
        w.DWORD,
        ctypes.c_void_p,
        ctypes.POINTER(w.DWORD),
        ctypes.c_void_p,
    ]
    kernel.PeekNamedPipe.restype = w.BOOL
    kernel.CreateToolhelp32Snapshot.argtypes = [w.DWORD, w.DWORD]
    kernel.CreateToolhelp32Snapshot.restype = w.HANDLE
    kernel.CloseHandle.argtypes = [w.HANDLE]

    native = ctypes.WinDLL("ntdll")
    native.NtSuspendProcess.argtypes = [w.HANDLE]
    native.NtSuspendProcess.restype = ctypes.c_long
    native.NtResumeProcess.argtypes = [w.HANDLE]
    native.NtResumeProcess.restype = ctypes.c_long

    user = ctypes.WinDLL("user32", use_last_error=True)
    WindowCallback = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
    user.EnumWindows.argtypes = [WindowCallback, w.LPARAM]
    user.GetWindowThreadProcessId.argtypes = [w.HWND, ctypes.POINTER(w.DWORD)]
    user.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, ctypes.c_int]
    user.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, ctypes.c_int]
    user.IsWindowVisible.argtypes = [w.HWND]
    user.GetWindowRect.argtypes = [w.HWND, ctypes.POINTER(w.RECT)]
    user.GetWindowRgn.argtypes = [w.HWND, w.HANDLE]
    user.GetDpiForSystem.restype = w.UINT
    user.SetProcessDpiAwarenessContext.argtypes = [w.HANDLE]
    user.SetProcessDpiAwarenessContext(w.HANDLE(-4))

    gdi = ctypes.WinDLL("gdi32", use_last_error=True)
    gdi.CreateRectRgn.argtypes = [ctypes.c_int] * 4
    gdi.CreateRectRgn.restype = w.HANDLE
    gdi.PtInRegion.argtypes = [w.HANDLE, ctypes.c_int, ctypes.c_int]
    gdi.DeleteObject.argtypes = [w.HANDLE]

    class Process(ctypes.Structure):
        _fields_ = [
            ("size", w.DWORD),
            ("usage", w.DWORD),
            ("pid", w.DWORD),
            ("heap", ctypes.c_size_t),
            ("module", w.DWORD),
            ("threads", w.DWORD),
            ("parent", w.DWORD),
            ("priority", w.LONG),
            ("flags", w.DWORD),
            ("name", w.WCHAR * 260),
        ]

    class Module(ctypes.Structure):
        _fields_ = [
            ("size", w.DWORD),
            ("id", w.DWORD),
            ("pid", w.DWORD),
            ("globalUse", w.DWORD),
            ("use", w.DWORD),
            ("base", ctypes.c_void_p),
            ("bytes", w.DWORD),
            ("handle", w.HMODULE),
            ("name", w.WCHAR * 256),
            ("path", w.WCHAR * 260),
        ]

    for _fn_name, _record in [
        ("Process32FirstW", Process),
        ("Process32NextW", Process),
        ("Module32FirstW", Module),
        ("Module32NextW", Module),
    ]:
        _fn = getattr(kernel, _fn_name)
        _fn.argtypes = [w.HANDLE, ctypes.POINTER(_record)]
        _fn.restype = w.BOOL

    _CREATE_NO_WINDOW = subprocess.CREATE_NO_WINDOW
else:
    w = None  # type: ignore[assignment]
    kernel = None  # type: ignore[assignment]
    native = None  # type: ignore[assignment]
    user = None  # type: ignore[assignment]
    gdi = None  # type: ignore[assignment]
    WindowCallback = None  # type: ignore[assignment]
    Process = None  # type: ignore[assignment]
    Module = None  # type: ignore[assignment]
    _CREATE_NO_WINDOW = 0


class Runtime:
    """Isolated packaged LyricIsland.exe runtime controller for Windows E2E verification."""

    def __init__(self, runtime: Path, data: Path, *, pipe_prefix: str = "LyricIsland.Settings.test.e2e.") -> None:
        self.runtime = Path(runtime).resolve()
        self.data = Path(data).resolve()
        self.pipe = "\\\\.\\pipe\\" + pipe_prefix + uuid.uuid4().hex
        self.process: subprocess.Popen[bytes] | None = None
        self.log: Any = None

    def start(self, preserve_settings: bool = False) -> dict[str, Any]:
        self.data.mkdir(parents=True, exist_ok=True)
        if not preserve_settings:
            self.write_settings()
        return self.launch()

    def write_settings(self, **overrides: Any) -> None:
        write_consent_json(self.data, runtime=self.runtime)
        write_isolated_settings(self.data, **overrides)

    def launch(
        self,
        *,
        args: tuple[str, ...] = (),
        env: dict[str, str] | None = None,
        creationflags: int = _CREATE_NO_WINDOW,
    ) -> dict[str, Any]:
        environment = dict(os.environ, **(env or {}))
        environment["LYRICISLAND_TEST_PIPE"] = self.pipe.split("\\")[-1]
        self.log = (self.data / "process.log").open("ab")
        try:
            self.process = subprocess.Popen(
                [str(self.runtime / "LyricIsland.exe"), "--data-dir", str(self.data), "--startup", *args],
                cwd=self.runtime,
                env=environment,
                stdout=self.log,
                stderr=self.log,
                creationflags=creationflags,
            )
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                if self.process.poll() is not None:
                    raise RuntimeError(f"Native process exited: {self.process.returncode}")
                try:
                    reply = self.request("state")
                    if reply is not None:
                        return reply
                except (OSError, TimeoutError):
                    time.sleep(0.1)
            raise TimeoutError("Native test pipe did not start")
        except BaseException:
            self.stop()
            raise

    def request(self, command: str, value: Any = None) -> dict[str, Any]:
        reply = wait_pipe_request(self.pipe, command, value, timeout=8.0, connect_timeout=4.0)
        assert reply is not None
        return reply

    def create(self, value: Any) -> str:
        reply = self.request("timerCreate", value)
        assert reply["success"], reply
        return reply["id"]

    def timer(self, identifier: str) -> dict[str, Any]:
        return next(t for t in self.request("state")["timers"] if t["id"] == identifier)

    def act(self, identifier: str, action: str, revision: int | None = None) -> dict[str, Any]:
        if revision is None:
            revision = self.timer(identifier)["revision"]
        return self.request("timerAction", {"id": identifier, "action": action, "revision": revision})

    def stall(self, seconds: float) -> None:
        if os.name != "nt" or native is None or self.process is None:
            raise RuntimeError("Runtime.stall requires a running Windows child process")
        assert native.NtSuspendProcess(int(self.process._handle)) == 0
        try:
            time.sleep(seconds)
        finally:
            assert native.NtResumeProcess(int(self.process._handle)) == 0

    def stop(self) -> None:
        try:
            if self.process is not None and self.process.poll() is None:
                self.process.terminate()
                try:
                    self.process.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    self.process.kill()
                    self.process.wait(timeout=5)
        finally:
            if self.log is not None:
                self.log.close()
                self.log = None


def snapshot(flag: int, pid: int, record: Any, prefix: str) -> list[dict[str, Any]]:
    if os.name != "nt" or kernel is None:
        return []
    handle = kernel.CreateToolhelp32Snapshot(flag, pid)
    if handle == ctypes.c_void_p(-1).value:
        return []
    try:
        row = record()
        row.size = ctypes.sizeof(row)
        items: list[dict[str, Any]] = []
        more = getattr(kernel, prefix + "FirstW")(handle, ctypes.byref(row))
        fields = ("pid", "name") + (("parent",) if record is Process else ())
        while more:
            items.append({name: getattr(row, name) for name in fields})
            more = getattr(kernel, prefix + "NextW")(handle, ctypes.byref(row))
        return items
    finally:
        kernel.CloseHandle(handle)


def children(app: Runtime) -> list[dict[str, Any]]:
    assert app.process is not None
    return [p for p in snapshot(2, 0, Process, "Process32") if p["parent"] == app.process.pid]


def widget_windows(pid: int) -> list[int]:
    if os.name != "nt" or user is None or WindowCallback is None or w is None:
        return []
    windows: list[int] = []

    @WindowCallback
    def collect(hwnd: int, _: int) -> bool:
        owner = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user.IsWindowVisible(hwnd):
            title = ctypes.create_unicode_buffer(256)
            user.GetWindowTextW(hwnd, title, len(title))
            if title.value == "DotIsle Allegro Canvas":
                windows.append(hwnd)
        return True

    user.EnumWindows(collect, 0)
    return windows


def widget_coverage(pid: int, points: list[tuple[int, int]]) -> list[bool]:
    covered = [False] * len(points)
    if os.name != "nt" or user is None or gdi is None or w is None:
        return covered
    for hwnd in widget_windows(pid):
        bounds = w.RECT()
        region = gdi.CreateRectRgn(0, 0, 0, 0)
        if not region:
            continue
        try:
            if user.GetWindowRect(hwnd, ctypes.byref(bounds)) and user.GetWindowRgn(hwnd, region) > 1:
                for i, (x, y) in enumerate(points):
                    covered[i] |= bool(gdi.PtInRegion(region, x - bounds.left, y - bounds.top))
        finally:
            gdi.DeleteObject(region)
    return covered


def real_center_window(pid: int) -> bool:
    if os.name != "nt" or user is None or WindowCallback is None or w is None:
        return False
    matches: list[int] = []

    @WindowCallback
    def collect(hwnd: int, _: int) -> bool:
        owner = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user.IsWindowVisible(hwnd):
            title = ctypes.create_unicode_buffer(256)
            cls = ctypes.create_unicode_buffer(256)
            user.GetWindowTextW(hwnd, title, len(title))
            user.GetClassNameW(hwnd, cls, len(cls))
            if title.value.startswith("点屿 · 控制中心") and cls.value and cls.value != "#32770":
                matches.append(hwnd)
        return True

    user.EnumWindows(collect, 0)
    return bool(matches)


def wait(predicate: Any, label: str, seconds: float = 35) -> Any:
    return wait_until(predicate, timeout=seconds, interval=0.1, label=label, error_cls=AssertionError)


_WORKER_CACHE: dict[int, bool] = {}


def is_lyrics_worker(pid: int) -> bool:
    if pid not in _WORKER_CACHE:
        try:
            cmd = subprocess.check_output(
                [
                    "powershell",
                    "-NoProfile",
                    "-Command",
                    f'(Get-CimInstance Win32_Process -Filter "ProcessId={pid}").CommandLine',
                ],
                encoding="utf-8",
                errors="replace",
                creationflags=_CREATE_NO_WINDOW,
                timeout=5,
            )
            _WORKER_CACHE[pid] = "--lyrics-worker" in cmd
        except (OSError, subprocess.SubprocessError):
            _WORKER_CACHE[pid] = False
    return _WORKER_CACHE[pid]


def center_children(app: Runtime) -> list[dict[str, Any]]:
    return [p for p in children(app) if p["name"] == "LyricIsland.Center.exe" and not is_lyrics_worker(p["pid"])]


def host(app: Runtime) -> int | None:
    centers = center_children(app)
    if len(centers) != 1:
        return None
    pid = centers[0]["pid"]
    workers = [
        p["pid"]
        for p in snapshot(2, 0, Process, "Process32")
        if p["parent"] == pid and p["name"] == "LyricIsland.Center.exe"
    ]
    for owner in workers or [pid]:
        names = {m["name"].lower() for m in snapshot(0x18, owner, Module, "Module32")}
        if "dotisle_desktop.dll" in names:
            return owner
    return None


def stop(app: Runtime) -> None:
    try:
        if app.process is not None and app.process.poll() is None:
            assert app.request("prepareUpdateExit")["success"]
            app.process.wait(timeout=20)
    finally:
        app.stop()
