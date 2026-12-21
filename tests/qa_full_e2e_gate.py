#!/usr/bin/env python3
r"""DotIsle 全链路最严格实机 E2E 校验套件（支持 Windows CI 实跑与跨平台单测）。

核心校验维度：
1. 三态启动真进程 E2E（LyricIsland.exe 及可选/必需 LyricIsland.Center.exe）：
   - 状态 A：全新零配置（隔离空目录启动存活、无崩溃退出码、优雅退出）；
   - 状态 B：旧版配置升级（预置旧版 settings.json，平滑加载且保留用户关键配置）；
   - 状态 C：畸形/损坏 settings.json（容错启动不崩溃，退出前后损坏文件 SHA-256 与字节内容 100% 不变）。
2. 双进程真机联调（当提供 --center-exe 或开启 --require-center 时执行）：
   - LyricIsland.Center.exe --lyrics-worker 无头模式启动、存活与优雅退出；
   - LyricIsland.Center.exe --page=<route>（默认 general 等多路由）启动与优雅退出；
   - 同时拉起 LyricIsland.exe 与 LyricIsland.Center.exe，校验 Named Pipe
     （默认 \\.\pipe\LyricIsland.Native.Settings.v1）连接探测/双向配置同步与双进程零僵尸残留优雅退出。
3. 打包产物完整性与零残留门禁：
   - 校验产物目录必需二进制、Assets/Locales/ 有效 JSON、Assets/ 字体与图标资源；
   - 严禁产物中残留 DotIsle.Center.Native.exe 或 yoga 动态库/残留文件；
   - 可选 --check-repo-zero-residue 扫描仓库源码/构建/CI 是否残留历史原生控制中心或 Yoga 依赖（默认关闭）。
4. 自动输出 Markdown 详细报告到 --summary-out 与 GITHUB_STEP_SUMMARY。
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Protocol

try:
    import qa_legacy_e2e_runner as legacy_runner
    import qa_ota_upgrade_e2e as ota_e2e
    import qa_post_package_smoke_e2e as post_pkg_e2e
    import qa_windows_uia_e2e as uia_e2e
except ImportError:  # pragma: no cover - imported via package path tests.qa_full_e2e_gate
    from tests import qa_legacy_e2e_runner as legacy_runner
    from tests import qa_ota_upgrade_e2e as ota_e2e
    from tests import qa_post_package_smoke_e2e as post_pkg_e2e
    from tests import qa_windows_uia_e2e as uia_e2e

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_PIPE_NAME = "LyricIsland.Native.Settings.v1"
DEFAULT_CENTER_ROUTES: tuple[str, ...] = uia_e2e.DEFAULT_UIA_CENTER_ROUTES
WM_CLOSE = 0x0010

LEGACY_SETTINGS_SEED: dict[str, Any] = {
    "SettingsTheme": "Dark",
    "Language": "zh-CN",
    "OffsetMilliseconds": -250,
    "IslandSizeMode": "Compact",
    "AutoStart": False,
    "AutoCheckUpdatesEnabled": False,
    "GestureTutorialSeen": True,
    "LegacyCompatibilityMarker": "v5.5-user-pref",
}

LEGACY_PRESERVED_KEYS: tuple[str, ...] = (
    "SettingsTheme",
    "OffsetMilliseconds",
    "IslandSizeMode",
    "AutoStart",
)

CORRUPT_SETTINGS_BYTES = b'{"SettingsTheme": "Dark", "OffsetMilliseconds": [corrupted_json\x00\xff\n'

CONSENT_REVISION = "2026-11-17.1"

REQUIRED_CORE_BINARIES: tuple[str, ...] = (
    "LyricIsland.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
)

CENTER_BINARY_NAME = "LyricIsland.Center.exe"
CENTER_SHIM_GUI_DISABLED_MARKER = "interactive GUI is not enabled in this build"

OFFICIAL_RELEASE_BINARIES: tuple[str, ...] = (
    "LyricIsland.exe",
    CENTER_BINARY_NAME,
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
)

ARTIFACT_FORBIDDEN_NAME_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("DotIsle.Center.Native", re.compile(r"dotisle\.center\.native", re.IGNORECASE)),
    ("DotIsle.ControlCenter", re.compile(r"dotisle\.controlcenter", re.IGNORECASE)),
    ("yoga library/residue", re.compile(r"(^|[._-])yoga([._-]|core|\.dll|\.lib|\.pdb|\.exe|$)", re.IGNORECASE)),
)

REPO_RESIDUE_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("Cpp/control-center", re.compile(r"Cpp[/\\]control-center", re.IGNORECASE)),
    ("DotIsle.Center.Native", re.compile(r"DotIsle\.Center\.Native", re.IGNORECASE)),
    ("facebook/yoga", re.compile(r"facebook/yoga", re.IGNORECASE)),
    ("yoga::yogacore", re.compile(r"yoga::yogacore", re.IGNORECASE)),
    ("YGNode", re.compile(r"\bYGNode\w*")),
    ("find_package(yoga", re.compile(r"find_package\s*\(\s*yoga\b", re.IGNORECASE)),
    ("FetchContent_Declare(yoga", re.compile(r"FetchContent_Declare\s*\(\s*yoga\b", re.IGNORECASE)),
)

REPO_RESIDUE_EXEMPT_FILES: frozenset[str] = frozenset(
    {
        "tools/pr_gate.py",
        "tests/test_pr_gate.py",
        "tests/qa_full_e2e_gate.py",
        "tests/test_qa_full_e2e_gate.py",
        "build/e2e_cpp_release.py",
        "tests/test_e2e_cpp_release.py",
    }
)

REPO_SCAN_EXTENSIONS: frozenset[str] = frozenset(
    {
        ".py",
        ".yml",
        ".yaml",
        ".cmake",
        ".txt",
        ".json",
        ".cmd",
        ".bat",
        ".ps1",
        ".sh",
        ".go",
        ".c",
        ".cc",
        ".cpp",
        ".cxx",
        ".h",
        ".hpp",
    }
)

REPO_SKIP_DIRS: frozenset[str] = frozenset(
    {
        ".git",
        ".venv",
        "__pycache__",
        "node_modules",
        "build-native",
        "build-ninja",
        "publish",
    }
)

FONT_EXTENSIONS: frozenset[str] = frozenset({".ttf", ".otf", ".ttc", ".woff", ".woff2"})
ICON_EXTENSIONS: frozenset[str] = frozenset({".ico", ".png", ".svg"})

DEFAULT_SOAK_SECONDS = 30.0
DEFAULT_SOAK_SAMPLE_INTERVAL_S = 2.5
DEFAULT_SOAK_WARMUP_S = 5.0
DEFAULT_SOAK_MAX_AVG_CPU_PCT = 5.0
DEFAULT_SOAK_MAX_MEM_SLOPE_MB_PER_MIN = 15.0
DEFAULT_SOAK_MAX_MEM_DELTA_MB = 64.0


class ManagedProcess(Protocol):
    pid: int

    def poll(self) -> int | None: ...

    def terminate(self) -> None: ...

    def kill(self) -> None: ...

    def wait(self, timeout: float | None = None) -> int: ...


ProcessLauncher = Callable[[list[str], dict[str, str], Path | None], ManagedProcess]
PipeRequester = Callable[[str, str, Any, float], dict[str, Any]]
TaskkillRunner = Callable[[list[str]], int]
ResourceSampler = Callable[[int], tuple[float, float, float]]


@dataclass
class ProcessResourceSample:
    elapsed_s: float
    cpu_time_s: float
    working_set_mb: float
    private_bytes_mb: float
    cpu_pct: float | None = None


@dataclass
class SoakMetricsSummary:
    sample_count: int
    steady_sample_count: int
    duration_s: float
    warmup_s: float
    avg_cpu_pct: float
    peak_cpu_pct: float
    ws_start_mb: float
    ws_end_mb: float
    ws_delta_mb: float
    ws_slope_mb_per_min: float
    private_start_mb: float
    private_end_mb: float
    private_delta_mb: float
    private_slope_mb_per_min: float


@dataclass
class CaseResult:
    case_id: str
    category: str
    status: str  # "PASS", "FAIL", "SKIP"
    duration_s: float
    detail: str = ""


@dataclass
class GateConfig:
    island_exe: Path | None = None
    center_exe: Path | None = None
    require_center: bool = False
    expect_center_gui: bool = False
    artifact_dir: Path | None = None
    pipe_name: str = DEFAULT_PIPE_NAME
    center_routes: tuple[str, ...] = DEFAULT_CENTER_ROUTES
    uia_center_routes: tuple[str, ...] = uia_e2e.DEFAULT_UIA_CENTER_ROUTES
    skip_uia_gui: bool = False
    skip_post_package_smoke: bool = False
    skip_ota_upgrade: bool = False
    skip_soak_metrics: bool = False
    skip_legacy_e2e: bool = False
    legacy_e2e_evidence_dir: Path | None = None
    soak_seconds: float = DEFAULT_SOAK_SECONDS
    soak_sample_interval_s: float = DEFAULT_SOAK_SAMPLE_INTERVAL_S
    soak_warmup_s: float = DEFAULT_SOAK_WARMUP_S
    soak_max_avg_cpu_pct: float = DEFAULT_SOAK_MAX_AVG_CPU_PCT
    soak_max_mem_slope_mb_per_min: float = DEFAULT_SOAK_MAX_MEM_SLOPE_MB_PER_MIN
    soak_max_mem_delta_mb: float = DEFAULT_SOAK_MAX_MEM_DELTA_MB
    startup_hold_s: float = 2.5
    shutdown_timeout_s: float = 6.0
    pipe_timeout_s: float = 8.0
    check_repo_zero_residue: bool = False
    repo_root: Path = REPO_ROOT
    summary_out: Path | None = None
    json_out: Path | None = None
    work_dir: Path | None = None


@dataclass
class SuiteReport:
    results: list[CaseResult] = field(default_factory=list)
    total_duration_s: float = 0.0
    environment: dict[str, str] = field(default_factory=dict)

    @property
    def passed_count(self) -> int:
        return sum(1 for r in self.results if r.status == "PASS")

    @property
    def failed_count(self) -> int:
        return sum(1 for r in self.results if r.status == "FAIL")

    @property
    def skipped_count(self) -> int:
        return sum(1 for r in self.results if r.status == "SKIP")

    @property
    def passed(self) -> bool:
        return self.failed_count == 0


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def default_process_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> ManagedProcess:
    kwargs: dict[str, Any] = {
        "env": env,
        "cwd": str(cwd) if cwd else None,
        "stdout": subprocess.DEVNULL,
        "stderr": subprocess.DEVNULL,
    }
    if sys.platform == "win32":
        kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    return subprocess.Popen(cmd, **kwargs)


def default_pipe_request(pipe_path: str, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
    """通过 Windows Named Pipe 发送换行分隔 JSON 请求并返回应答。"""
    if sys.platform != "win32":
        raise RuntimeError(f"Named Pipe IPC 仅支持在 Windows 平台执行：{pipe_path}")

    import msvcrt
    from ctypes import wintypes

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
    kernel.WaitNamedPipeW.restype = wintypes.BOOL
    kernel.PeekNamedPipe.argtypes = [
        wintypes.HANDLE,
        ctypes.c_void_p,
        wintypes.DWORD,
        ctypes.c_void_p,
        ctypes.POINTER(wintypes.DWORD),
        ctypes.c_void_p,
    ]
    kernel.PeekNamedPipe.restype = wintypes.BOOL

    deadline = time.monotonic() + timeout_s
    stream = None
    last_err: int | str | None = None
    while True:
        if kernel.WaitNamedPipeW(pipe_path, 150):
            try:
                stream = open(pipe_path, "r+b", buffering=0)
                break
            except OSError as exc:
                last_err = getattr(exc, "winerror", None) or exc.errno or str(exc)
        else:
            last_err = ctypes.get_last_error()
        if time.monotonic() >= deadline:
            raise TimeoutError(f"无法连接 Named Pipe：{pipe_path}（命令 {command}，last_err={last_err}）")
        time.sleep(0.05)

    with stream:
        packet = json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False) + "\n"
        stream.write(packet.encode("utf-8"))
        response = bytearray()
        read_deadline = time.monotonic() + timeout_s
        while time.monotonic() < read_deadline:
            available = ctypes.c_ulong()
            if not kernel.PeekNamedPipe(
                msvcrt.get_osfhandle(stream.fileno()),
                None,
                0,
                None,
                ctypes.byref(available),
                None,
            ):
                err = ctypes.get_last_error()
                raise OSError(err, f"PeekNamedPipe failed with Win32 error {err}")
            if available.value:
                chunk = stream.read(min(available.value, 65536))
                if chunk:
                    response.extend(chunk)
                    if b"\n" in response:
                        line = response.split(b"\n", 1)[0]
                        return json.loads(line.decode("utf-8", "replace"))
            time.sleep(0.01)

    raise TimeoutError(f"等待 Named Pipe 应答超时：{pipe_path}（命令 {command}）")


def _build_isolated_env(data_dir: Path, pipe_name: str) -> dict[str, str]:
    env = dict(os.environ)
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["DOTISLE_CENTER_IDLE_EXIT"] = "1"
    return env


def _is_crash_exit_code(code: int | None) -> bool:
    if code is None or code == 0:
        return False
    # Windows NTSTATUS crash codes (0xC0000005 etc.) appear as large unsigned or negative ints
    if code < 0:
        return True
    if code >= 0x80000000:
        return True
    return code != 0


def _is_center_shim_disabled_exit(code: int | None, stderr_text: str) -> bool:
    """识别当前 main 无 GUI 垫片模式（PR #182 合入前）的预期诊断退出（exit=1 + 明确诊断文本）。"""
    return code == 1 and CENTER_SHIM_GUI_DISABLED_MARKER in stderr_text


def _read_stderr_text(proc: Any, stderr_file: Any | None) -> str:
    if stderr_file is not None:
        try:
            stderr_file.flush()
            stderr_file.seek(0)
            return stderr_file.read(4096).decode("utf-8", "replace")
        except OSError:
            return ""
    text = getattr(proc, "stderr_text", None)
    if isinstance(text, str):
        return text
    stderr_stream = getattr(proc, "stderr", None)
    if stderr_stream is not None and not getattr(stderr_stream, "closed", False):
        try:
            raw = stderr_stream.read()
            if isinstance(raw, bytes):
                return raw.decode("utf-8", "replace")
            if isinstance(raw, str):
                return raw
        except OSError:
            return ""
    return ""


def _launch_with_captured_stderr(cmd: list[str], env: dict[str, str], cwd: Path | None) -> tuple[ManagedProcess, Any]:
    stderr_file = tempfile.TemporaryFile(mode="w+b")
    kwargs: dict[str, Any] = {
        "env": env,
        "cwd": str(cwd) if cwd else None,
        "stdout": subprocess.DEVNULL,
        "stderr": stderr_file,
    }
    if sys.platform == "win32":
        kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    try:
        proc = subprocess.Popen(cmd, **kwargs)
    except Exception:
        stderr_file.close()
        raise
    return proc, stderr_file


def _default_taskkill_runner(cmd: list[str]) -> int:
    completed = subprocess.run(
        cmd,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        timeout=10.0,
        check=False,
    )
    return int(completed.returncode)


def _kill_process_tree(
    proc: ManagedProcess,
    *,
    wait_timeout_s: float = 5.0,
    is_windows: bool | None = None,
    taskkill_runner: TaskkillRunner | None = None,
) -> int | None:
    """强制终止进程及其派生子进程树并等待进程完全退出（释放文件句柄）。"""
    win = (sys.platform == "win32") if is_windows is None else is_windows
    runner = _default_taskkill_runner if taskkill_runner is None else taskkill_runner
    if win and (taskkill_runner is not None or isinstance(proc, subprocess.Popen)):
        try:
            runner(["taskkill", "/PID", str(proc.pid), "/T", "/F"])
        except Exception:
            pass
    if proc.poll() is None:
        try:
            proc.kill()
        except OSError:
            pass
    try:
        return proc.wait(timeout=wait_timeout_s)
    except Exception:
        return proc.poll()


def _wait_for_dir_unlocked(
    target_dir: Path,
    *,
    timeout_s: float = 3.0,
    is_windows: bool | None = None,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> None:
    """在 Windows 上等待刚终止的子进程树完成内核文件句柄释放（超时不掩盖，仍由清理阶段严格抛错）。"""
    win = (sys.platform == "win32") if is_windows is None else is_windows
    if not win or not target_dir.is_dir():
        return
    deadline = time.monotonic() + max(0.0, timeout_s)
    while True:
        locked = False
        try:
            for item in target_dir.rglob("*"):
                if not item.is_file():
                    continue
                try:
                    with item.open("r+b"):
                        pass
                except PermissionError:
                    locked = True
                    break
                except OSError:
                    continue
        except OSError:
            locked = True
        if not locked or time.monotonic() >= deadline:
            return
        sleep_fn(0.05)


def _post_wm_close_to_pid(pid: int) -> int:
    """在 Windows 上向指定 PID 拥有的所有顶层窗口投递 WM_CLOSE，返回投递数量。"""
    if sys.platform != "win32":
        return 0
    from ctypes import wintypes

    user32 = ctypes.windll.user32
    enum_proc_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = [enum_proc_type, wintypes.LPARAM]
    user32.EnumWindows.restype = wintypes.BOOL
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user32.PostMessageW.restype = wintypes.BOOL

    posted = 0

    def _callback(hwnd: int, _lparam: int) -> bool:
        nonlocal posted
        win_pid = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(win_pid))
        if int(win_pid.value) == pid:
            if user32.PostMessageW(hwnd, WM_CLOSE, 0, 0):
                posted += 1
        return True

    callback = enum_proc_type(_callback)
    user32.EnumWindows(callback, 0)
    return posted


def verify_temp_dir_removable(
    target_dir: Path,
    *,
    timeout_s: float = 3.0,
    sleep_fn: Callable[[float], None] = time.sleep,
    rmtree_fn: Callable[[Path], Any] = shutil.rmtree,
) -> tuple[bool, str]:
    """进程退出后验证临时数据目录可被彻底删除，用于捕获残留文件句柄锁/句柄泄漏。"""
    if not target_dir.exists():
        return True, f"临时数据目录已清理：{target_dir}"
    deadline = time.monotonic() + max(0.0, timeout_s)
    last_err: Exception | None = None
    while True:
        try:
            rmtree_fn(target_dir)
            if not target_dir.exists():
                return True, f"临时数据目录已干净删除，无文件句柄泄漏：{target_dir}"
            last_err = OSError(f"删除后目录仍存在：{target_dir}")
        except (PermissionError, OSError) as exc:
            last_err = exc
        if time.monotonic() >= deadline:
            return (
                False,
                f"进程退出后临时数据目录无法删除（存在残留文件句柄锁/句柄泄漏）：{target_dir} ({last_err})",
            )
        sleep_fn(0.05)


def _graceful_stop(
    proc: ManagedProcess,
    timeout_s: float,
    *,
    is_windows: bool | None = None,
    taskkill_runner: TaskkillRunner | None = None,
    pipe_path: str | None = None,
    pipe_requester: PipeRequester | None = None,
    wm_close_fn: Callable[[int], int] | None = None,
    tray_resident_on_wm_close: bool = False,
) -> tuple[bool, int | None, str]:
    """优先尝试优雅退出（Named Pipe `exit` 或 Win32 `WM_CLOSE`）并检查退出码，超时再强制回收进程树。

    当 ``tray_resident_on_wm_close=True``（仅用于 ``LyricIsland.Center.exe`` 托盘常驻进程）时，
    若 ``WM_CLOSE`` 隐藏窗口后进程仍正常存活，视为预期托盘常驻行为并安全终止进程树；
    若进程在停机前或收到 ``WM_CLOSE`` 后发生崩溃/非零退出，仍严格判定失败。
    """
    existing_rc = proc.poll()
    if existing_rc is not None:
        if _is_crash_exit_code(existing_rc):
            return False, existing_rc, f"进程在终止前以异常/崩溃退出码退出（exit={existing_rc}）"
        return True, existing_rc, "进程在终止前已自行退出"

    win = (sys.platform == "win32") if is_windows is None else is_windows

    # 1. 优先尝试优雅退出（Named Pipe exit -> Win32 WM_CLOSE），并校验退出码以捕获退出期崩溃
    graceful_channel: str | None = None
    if pipe_path is not None and (win or (pipe_requester is not None and pipe_requester is not default_pipe_request)):
        req = default_pipe_request if pipe_requester is None else pipe_requester
        try:
            req(pipe_path, "exit", None, min(3.0, max(0.5, timeout_s)))
            graceful_channel = "Named Pipe exit"
        except Exception:
            # 收到 exit 后服务端可能立刻关闭管道；若进程已开始退出仍进入 wait 校验退出码
            graceful_channel = "Named Pipe exit"
    elif wm_close_fn is not None or (win and isinstance(proc, subprocess.Popen)):
        closer = _post_wm_close_to_pid if wm_close_fn is None else wm_close_fn
        try:
            if closer(proc.pid) > 0:
                graceful_channel = "Win32 WM_CLOSE"
        except Exception:
            graceful_channel = None

    if graceful_channel is not None:
        wait_s = (
            min(1.5, timeout_s) if (tray_resident_on_wm_close and graceful_channel == "Win32 WM_CLOSE") else timeout_s
        )
        try:
            rc = proc.wait(timeout=wait_s)
            if _is_crash_exit_code(rc):
                return False, rc, f"{graceful_channel} 优雅退出捕获到退出期崩溃/非零退出码（exit={rc}）"
            return True, rc, f"{graceful_channel} 优雅退出完成（exit={rc}）"
        except subprocess.TimeoutExpired:
            if tray_resident_on_wm_close and graceful_channel == "Win32 WM_CLOSE":
                rc = _kill_process_tree(
                    proc,
                    wait_timeout_s=max(3.0, timeout_s),
                    is_windows=win,
                    taskkill_runner=taskkill_runner,
                )
                if proc.poll() is None:
                    return False, rc, f"{graceful_channel} 后托盘常驻进程安全终止失败，仍有残留（exit={rc}）"
                return True, rc, f"{graceful_channel} 后托盘常驻进程按预期隐藏存活，已安全终止进程树（exit={rc}）"
            # 优雅退出超时，回退到强杀路径
            pass

    # 2. 兜底路径：Windows 上通过 taskkill /PID <pid> /T /F 回收整个进程树
    if win and (taskkill_runner is not None or isinstance(proc, subprocess.Popen)):
        runner = _default_taskkill_runner if taskkill_runner is None else taskkill_runner
        try:
            runner(["taskkill", "/PID", str(proc.pid), "/T", "/F"])
        except Exception:
            try:
                proc.terminate()
            except OSError as exc:
                return False, proc.poll(), f"terminate() 失败：{exc}"
        try:
            rc = proc.wait(timeout=timeout_s)
            if graceful_channel is not None:
                return False, rc, f"{graceful_channel} 超过 {timeout_s:.1f}s 未退出，已强制终止进程树（exit={rc}）"
            return True, rc, f"进程树终止完成（exit={rc}）"
        except subprocess.TimeoutExpired:
            rc = _kill_process_tree(proc, wait_timeout_s=3.0, is_windows=True, taskkill_runner=runner)
            return False, rc, f"超过 {timeout_s:.1f}s 未退出，已强制终止进程树（exit={rc}）"

    try:
        proc.terminate()
    except OSError as exc:
        return False, proc.poll(), f"terminate() 失败：{exc}"

    try:
        rc = proc.wait(timeout=timeout_s)
        if _is_crash_exit_code(rc):
            return False, rc, f"退出期捕获到非零/崩溃退出码（exit={rc}）"
        return True, rc, f"优雅退出完成（exit={rc}）"
    except subprocess.TimeoutExpired:
        try:
            rc = _kill_process_tree(proc, wait_timeout_s=3.0, is_windows=win, taskkill_runner=taskkill_runner)
            return False, rc, f"超过 {timeout_s:.1f}s 未优雅退出，已强制 kill（exit={rc}）"
        except Exception as exc:  # pragma: no cover - defensive fallback
            return False, proc.poll(), f"强制 kill 后仍存在残留：{exc}"


def _run_process_lifecycle(
    *,
    cmd: list[str],
    env: dict[str, str],
    cwd: Path | None,
    hold_s: float,
    shutdown_timeout_s: float,
    launcher: ProcessLauncher,
    sleep_fn: Callable[[float], None] = time.sleep,
    allow_clean_early_exit: bool = False,
    allow_shim_diagnostic_exit: bool = False,
    pipe_path: str | None = None,
    pipe_requester: PipeRequester | None = None,
    tray_resident_on_wm_close: bool = False,
) -> tuple[bool, str]:
    stderr_file: Any | None = None
    if allow_shim_diagnostic_exit and launcher is default_process_launcher:
        proc, stderr_file = _launch_with_captured_stderr(cmd, env, cwd)
    else:
        proc = launcher(cmd, env, cwd)
    try:
        deadline = time.monotonic() + max(0.0, hold_s)
        step = min(0.1, max(0.01, hold_s / 5.0)) if hold_s > 0 else 0.0
        while True:
            early_rc = proc.poll()
            if early_rc is not None:
                if allow_shim_diagnostic_exit and _is_center_shim_disabled_exit(
                    early_rc, _read_stderr_text(proc, stderr_file)
                ):
                    return True, f"进程在无 GUI 垫片模式下返回预期诊断并退出（pid={proc.pid}, rc=1）"
                if _is_crash_exit_code(early_rc):
                    return False, f"进程启动后异常提前退出（exit={early_rc}）"
                if allow_clean_early_exit:
                    return True, f"进程以 exit=0 正常完成退出（pid={proc.pid}, rc=0）"
                return False, f"进程未持续存活即退出（exit={early_rc}）"
            if time.monotonic() >= deadline:
                break
            sleep_fn(step)

        stopped_cleanly, rc, stop_note = _graceful_stop(
            proc,
            shutdown_timeout_s,
            pipe_path=pipe_path,
            pipe_requester=pipe_requester,
            tray_resident_on_wm_close=tray_resident_on_wm_close,
        )
        if not stopped_cleanly:
            return False, stop_note
        if proc.poll() is None:
            return False, "退出后进程仍处于存活/僵尸残留状态"
        return True, f"存活 {hold_s:.2f}s 无崩溃，{stop_note}（pid={proc.pid}, rc={rc}）"
    finally:
        if proc.poll() is None:
            _kill_process_tree(proc, wait_timeout_s=5.0)
        if stderr_file is not None:
            try:
                stderr_file.close()
            except OSError:
                pass


def _run_lyrics_worker_check(
    *,
    cmd: list[str],
    env: dict[str, str],
    cwd: Path | None,
    hold_s: float,
    shutdown_timeout_s: float,
    launcher: ProcessLauncher,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> tuple[bool, str]:
    """校验 LyricIsland.Center.exe --lyrics-worker 的 stdin/stdout 无头协议生命周期。

    - 真实进程模式（default_process_launcher）：挂载 stdin/stdout/stderr 管道，确认 stdin 打开期间
      无异常崩溃退出码，随后关闭 stdin（发送空 EOF）并断言进程在超时内以 exit=0 优雅退出；
    - 单测 mock 模式（自定义 ProcessLauncher）：保持对 (cmd, env, cwd) 签名的兼容，
      将 exit=0 视为正常无头 EOF 退出（PASS），严格拦截非零/崩溃退出码（FAIL）。
    """
    if launcher is default_process_launcher:
        popen_kwargs: dict[str, Any] = {
            "env": env,
            "cwd": str(cwd) if cwd else None,
            "stdin": subprocess.PIPE,
            "stdout": subprocess.PIPE,
            "stderr": subprocess.PIPE,
        }
        if sys.platform == "win32":
            popen_kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
        proc: Any = subprocess.Popen(cmd, **popen_kwargs)
        try:
            probe_s = min(0.25, max(0.0, hold_s))
            deadline = time.monotonic() + probe_s
            step = min(0.05, max(0.01, probe_s / 5.0)) if probe_s > 0 else 0.0
            while True:
                early_rc = proc.poll()
                if early_rc is not None:
                    if _is_crash_exit_code(early_rc):
                        return False, f"--lyrics-worker 异常退出（exit={early_rc}）"
                    return True, f"--lyrics-worker 在 stdin 探针期间正常退出（pid={proc.pid}, exit=0）"
                if time.monotonic() >= deadline:
                    break
                sleep_fn(step)

            if proc.stdin is not None and not proc.stdin.closed:
                try:
                    proc.stdin.close()
                except OSError:
                    pass

            try:
                rc = proc.wait(timeout=shutdown_timeout_s)
            except subprocess.TimeoutExpired:
                rc = _kill_process_tree(proc, wait_timeout_s=5.0)
                return (
                    False,
                    f"--lyrics-worker 关闭 stdin (EOF) 后超过 {shutdown_timeout_s:.1f}s 未退出，已强制 kill（exit={rc}）",
                )

            if _is_crash_exit_code(rc):
                return False, f"--lyrics-worker 收到空 stdin EOF 后返回非零退出码（exit={rc}）"
            return (
                True,
                f"--lyrics-worker 在 stdin 保持期间无崩溃且关闭 stdin (EOF) 后以 exit=0 优雅退出（pid={proc.pid}）",
            )
        finally:
            if proc.poll() is None:
                _kill_process_tree(proc, wait_timeout_s=5.0)
            for stream in (getattr(proc, "stdin", None), getattr(proc, "stdout", None), getattr(proc, "stderr", None)):
                if stream is not None and not stream.closed:
                    try:
                        stream.close()
                    except OSError:
                        pass

    proc = launcher(cmd, env, cwd)
    try:
        deadline = time.monotonic() + max(0.0, hold_s)
        step = min(0.1, max(0.01, hold_s / 5.0)) if hold_s > 0 else 0.0
        while True:
            early_rc = proc.poll()
            if early_rc is not None:
                if _is_crash_exit_code(early_rc):
                    return False, f"--lyrics-worker 异常退出（exit={early_rc}）"
                return True, f"--lyrics-worker 在空 stdin/EOF 下正常退出（pid={proc.pid}, exit=0）"
            if time.monotonic() >= deadline:
                break
            sleep_fn(step)

        stdin_stream = getattr(proc, "stdin", None)
        if stdin_stream is not None and not getattr(stdin_stream, "closed", False):
            try:
                stdin_stream.close()
            except OSError:
                pass
            try:
                rc = proc.wait(timeout=shutdown_timeout_s)
            except subprocess.TimeoutExpired:
                stopped_cleanly, rc, stop_note = _graceful_stop(proc, shutdown_timeout_s)
                if not stopped_cleanly:
                    return False, stop_note
            if _is_crash_exit_code(rc):
                return False, f"--lyrics-worker 关闭 stdin 后异常退出（exit={rc}）"
            return True, f"--lyrics-worker 关闭 stdin 后以 exit=0 优雅退出（pid={proc.pid}）"

        stopped_cleanly, rc, stop_note = _graceful_stop(proc, shutdown_timeout_s)
        if not stopped_cleanly:
            return False, stop_note
        if _is_crash_exit_code(rc):
            return False, f"--lyrics-worker 退出返回异常退出码（exit={rc}）"
        if proc.poll() is None:
            return False, "退出后进程仍处于存活/僵尸残留状态"
        return True, f"--lyrics-worker 存活 {hold_s:.2f}s 无崩溃，{stop_note}（pid={proc.pid}, rc={rc}）"
    finally:
        if proc.poll() is None:
            _kill_process_tree(proc, wait_timeout_s=5.0)


def write_consent_record(data_dir: Path) -> Path:
    """在隔离数据目录预写合法 consent.json，避免无头自动化环境被首次免责声明模态弹窗阻塞。

    与 Cpp/island-core/src/consent.cpp 及 Go/settings-center/consent/consent_windows.go 保持一致：
    二者均校验 `data/consent.json` 中的 `accepted == true` 与 `acceptedAtUnix > 0`。
    """
    data_dir.mkdir(parents=True, exist_ok=True)
    consent_path = data_dir / "consent.json"
    payload = {
        "accepted": True,
        "acceptedAtUnix": 1,
        "revision": CONSENT_REVISION,
    }
    consent_path.write_text(json.dumps(payload, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    return consent_path


def prepare_state_a_dir(base_dir: Path, *, seed_consent: bool = True) -> Path:
    """状态 A：全新零配置隔离目录（不创建 settings.json；默认预写 consent.json 避免无头弹窗阻塞）。"""
    state_dir = base_dir / "state_a_zero_config"
    state_dir.mkdir(parents=True, exist_ok=True)
    settings_path = state_dir / "settings.json"
    if settings_path.exists():
        settings_path.unlink()
    if seed_consent:
        write_consent_record(state_dir)
    return state_dir


def prepare_state_b_dir(base_dir: Path, seed: dict[str, Any] | None = None) -> tuple[Path, Path, dict[str, Any]]:
    """状态 B：旧版配置升级隔离目录（预写合法 consent.json 与旧版 settings.json）。"""
    state_dir = base_dir / "state_b_legacy_upgrade"
    state_dir.mkdir(parents=True, exist_ok=True)
    write_consent_record(state_dir)
    payload = dict(seed if seed is not None else LEGACY_SETTINGS_SEED)
    settings_path = state_dir / "settings.json"
    settings_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return state_dir, settings_path, payload


def prepare_state_c_dir(base_dir: Path, raw_bytes: bytes = CORRUPT_SETTINGS_BYTES) -> tuple[Path, Path, str]:
    """状态 C：畸形/损坏 settings.json 隔离目录（预写合法 consent.json），返回 (dir, settings_path, expected_sha256)。"""
    state_dir = base_dir / "state_c_corrupt_settings"
    state_dir.mkdir(parents=True, exist_ok=True)
    write_consent_record(state_dir)
    settings_path = state_dir / "settings.json"
    settings_path.write_bytes(raw_bytes)
    return state_dir, settings_path, sha256_bytes(raw_bytes)


def verify_corrupt_settings_untouched(
    settings_path: Path, expected_bytes: bytes, expected_sha256: str
) -> tuple[bool, str]:
    if not settings_path.is_file():
        return False, f"损坏配置文件在运行后被删除：{settings_path}"
    actual_bytes = settings_path.read_bytes()
    actual_sha256 = sha256_bytes(actual_bytes)
    if actual_sha256 != expected_sha256 or actual_bytes != expected_bytes:
        return (
            False,
            f"损坏配置文件被覆写！预期 SHA-256={expected_sha256}（{len(expected_bytes)}B），"
            f"实际 SHA-256={actual_sha256}（{len(actual_bytes)}B）",
        )
    return True, f"损坏文件 SHA-256 与字节内容 100% 保持原样（{actual_sha256[:16]}..., {len(actual_bytes)}B）"


def verify_legacy_settings_preserved(settings_path: Path, expected_seed: dict[str, Any]) -> tuple[bool, str]:
    if not settings_path.is_file():
        return False, f"旧版配置文件升级后丢失：{settings_path}"
    try:
        loaded = json.loads(settings_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        return False, f"旧版配置文件升级后无法解析为合法 JSON：{exc}"
    if not isinstance(loaded, dict):
        return False, "旧版配置文件升级后根结构不再是 JSON 对象"

    missing_or_changed: list[str] = []
    for key in LEGACY_PRESERVED_KEYS:
        if key not in expected_seed:
            continue
        if loaded.get(key) != expected_seed[key]:
            missing_or_changed.append(f"{key}: expected={expected_seed[key]!r}, actual={loaded.get(key)!r}")
    if missing_or_changed:
        return False, "旧版用户关键配置未保留：" + "; ".join(missing_or_changed)
    return True, f"旧版配置平滑升级且 {len(LEGACY_PRESERVED_KEYS)} 项关键用户配置完好保留"


def run_three_state_startup_checks(
    config: GateConfig,
    work_dir: Path,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> list[CaseResult]:
    results: list[CaseResult] = []
    if config.island_exe is None:
        results.append(
            CaseResult(
                case_id="startup-three-state",
                category="三态启动 E2E",
                status="SKIP",
                duration_s=0.0,
                detail="未指定 --island-exe，跳过三态启动真进程校验",
            )
        )
        return results

    if not config.island_exe.is_file():
        results.append(
            CaseResult(
                case_id="startup-three-state",
                category="三态启动 E2E",
                status="FAIL",
                duration_s=0.0,
                detail=f"指定的 LyricIsland.exe 不存在：{config.island_exe}",
            )
        )
        return results

    exe = config.island_exe
    cwd = exe.parent

    # 状态 A：全新零配置（无 settings.json，预写合法 consent.json 避免无头环境被首次同意模态弹窗阻塞）
    t0 = time.monotonic()
    state_a_dir = prepare_state_a_dir(work_dir, seed_consent=True)
    pipe_a = f"{config.pipe_name}.StateA.{os.getpid()}"
    env_a = _build_isolated_env(state_a_dir, pipe_a)
    ok_a, detail_a = _run_process_lifecycle(
        cmd=[str(exe), "--startup"],
        env=env_a,
        cwd=cwd,
        hold_s=config.startup_hold_s,
        shutdown_timeout_s=config.shutdown_timeout_s,
        launcher=launcher,
        sleep_fn=sleep_fn,
        pipe_path=f"\\\\.\\pipe\\{pipe_a}",
    )
    results.append(
        CaseResult(
            case_id="startup-state-a-zero-config",
            category="三态启动 E2E",
            status="PASS" if ok_a else "FAIL",
            duration_s=time.monotonic() - t0,
            detail=f"{detail_a}（零 settings.json；已预写 consent.json 规避无头首次同意弹窗）",
        )
    )

    # 状态 B：旧版配置升级
    t0 = time.monotonic()
    state_b_dir, settings_b, seed_b = prepare_state_b_dir(work_dir)
    pipe_b = f"{config.pipe_name}.StateB.{os.getpid()}"
    env_b = _build_isolated_env(state_b_dir, pipe_b)
    ok_b_run, detail_b_run = _run_process_lifecycle(
        cmd=[str(exe), "--startup"],
        env=env_b,
        cwd=cwd,
        hold_s=config.startup_hold_s,
        shutdown_timeout_s=config.shutdown_timeout_s,
        launcher=launcher,
        sleep_fn=sleep_fn,
        pipe_path=f"\\\\.\\pipe\\{pipe_b}",
    )
    if ok_b_run:
        ok_b_preserve, detail_b_preserve = verify_legacy_settings_preserved(settings_b, seed_b)
        ok_b = ok_b_preserve
        detail_b = f"{detail_b_run}；{detail_b_preserve}"
    else:
        ok_b = False
        detail_b = detail_b_run
    results.append(
        CaseResult(
            case_id="startup-state-b-legacy-upgrade",
            category="三态启动 E2E",
            status="PASS" if ok_b else "FAIL",
            duration_s=time.monotonic() - t0,
            detail=detail_b,
        )
    )

    # 状态 C：畸形/损坏 settings.json
    t0 = time.monotonic()
    state_c_dir, settings_c, expected_sha = prepare_state_c_dir(work_dir, CORRUPT_SETTINGS_BYTES)
    pipe_c = f"{config.pipe_name}.StateC.{os.getpid()}"
    env_c = _build_isolated_env(state_c_dir, pipe_c)
    ok_c_run, detail_c_run = _run_process_lifecycle(
        cmd=[str(exe), "--startup"],
        env=env_c,
        cwd=cwd,
        hold_s=config.startup_hold_s,
        shutdown_timeout_s=config.shutdown_timeout_s,
        launcher=launcher,
        sleep_fn=sleep_fn,
        pipe_path=f"\\\\.\\pipe\\{pipe_c}",
    )
    ok_c_hash, detail_c_hash = verify_corrupt_settings_untouched(settings_c, CORRUPT_SETTINGS_BYTES, expected_sha)
    ok_c = ok_c_run and ok_c_hash
    detail_c = f"{detail_c_run}；{detail_c_hash}"
    results.append(
        CaseResult(
            case_id="startup-state-c-corrupt-immutable",
            category="三态启动 E2E",
            status="PASS" if ok_c else "FAIL",
            duration_s=time.monotonic() - t0,
            detail=detail_c,
        )
    )

    return results


def run_dual_process_checks(
    config: GateConfig,
    work_dir: Path,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> list[CaseResult]:
    results: list[CaseResult] = []
    if config.center_exe is None:
        if config.require_center:
            results.append(
                CaseResult(
                    case_id="dual-center-required",
                    category="双进程真机联调",
                    status="FAIL",
                    duration_s=0.0,
                    detail="已开启 --require-center 但未提供 --center-exe",
                )
            )
        else:
            results.append(
                CaseResult(
                    case_id="dual-process-suite",
                    category="双进程真机联调",
                    status="SKIP",
                    duration_s=0.0,
                    detail="未提供 --center-exe 且未开启 --require-center，跳过双进程联调",
                )
            )
        return results

    if not config.center_exe.is_file():
        results.append(
            CaseResult(
                case_id="dual-center-exists",
                category="双进程真机联调",
                status="FAIL",
                duration_s=0.0,
                detail=f"指定的 LyricIsland.Center.exe 不存在：{config.center_exe}",
            )
        )
        return results

    center_exe = config.center_exe
    center_cwd = center_exe.parent

    # 2a. --lyrics-worker 无头 stdin/stdout 协议模式
    t0 = time.monotonic()
    worker_dir = work_dir / "center_lyrics_worker"
    write_consent_record(worker_dir)
    worker_env = _build_isolated_env(worker_dir, f"{config.pipe_name}.Worker.{os.getpid()}")
    ok_w, detail_w = _run_lyrics_worker_check(
        cmd=[str(center_exe), "--lyrics-worker"],
        env=worker_env,
        cwd=center_cwd,
        hold_s=config.startup_hold_s,
        shutdown_timeout_s=config.shutdown_timeout_s,
        launcher=launcher,
        sleep_fn=sleep_fn,
    )
    results.append(
        CaseResult(
            case_id="center-lyrics-worker",
            category="双进程真机联调",
            status="PASS" if ok_w else "FAIL",
            duration_s=time.monotonic() - t0,
            detail=detail_w,
        )
    )

    # 2b. --page=<route> 多路由拉起与退出校验（区分垫片模式与 MyGo GUI 驻留模式）
    for route in config.center_routes:
        t0 = time.monotonic()
        route_dir = work_dir / f"center_page_{route}"
        write_consent_record(route_dir)
        route_env = _build_isolated_env(route_dir, f"{config.pipe_name}.Page.{route}.{os.getpid()}")
        ok_r, detail_r = _run_process_lifecycle(
            cmd=[str(center_exe), f"--page={route}"],
            env=route_env,
            cwd=center_cwd,
            hold_s=config.startup_hold_s,
            shutdown_timeout_s=config.shutdown_timeout_s,
            launcher=launcher,
            sleep_fn=sleep_fn,
            allow_clean_early_exit=not config.expect_center_gui,
            allow_shim_diagnostic_exit=not config.expect_center_gui,
            tray_resident_on_wm_close=True,
        )
        results.append(
            CaseResult(
                case_id=f"center-page-{route}",
                category="双进程真机联调",
                status="PASS" if ok_r else "FAIL",
                duration_s=time.monotonic() - t0,
                detail=detail_r,
            )
        )

    # 2c. 双进程同时拉起 + Named Pipe 探测/双向配置同步 + 无僵尸残留
    if config.island_exe is None or not config.island_exe.is_file():
        results.append(
            CaseResult(
                case_id="dual-process-named-pipe-sync",
                category="双进程真机联调",
                status="SKIP" if not config.require_center else "FAIL",
                duration_s=0.0,
                detail="缺少有效的 --island-exe，无法执行双进程 Named Pipe 联调",
            )
        )
        return results

    t0 = time.monotonic()
    dual_dir = work_dir / "dual_process_ipc"
    write_consent_record(dual_dir)
    pipe_name = f"{config.pipe_name}.Dual.{os.getpid()}"
    pipe_path = f"\\\\.\\pipe\\{pipe_name}"
    dual_env = _build_isolated_env(dual_dir, pipe_name)

    island_proc: ManagedProcess | None = None
    center_proc: ManagedProcess | None = None
    island_stderr_file: Any | None = None
    center_stderr_file: Any | None = None

    def _dual_diag() -> str:
        parts: list[str] = [
            f"island_rc={island_proc.poll() if island_proc is not None else None}",
            f"center_rc={center_proc.poll() if center_proc is not None else None}",
        ]
        i_err = _read_stderr_text(island_proc, island_stderr_file).strip() if island_proc is not None else ""
        c_err = _read_stderr_text(center_proc, center_stderr_file).strip() if center_proc is not None else ""
        if i_err:
            parts.append(f"island_stderr={i_err[-240:]!r}")
        if c_err:
            parts.append(f"center_stderr={c_err[-240:]!r}")
        return ", ".join(parts)

    try:
        if launcher is default_process_launcher:
            island_proc, island_stderr_file = _launch_with_captured_stderr(
                [str(config.island_exe), "--startup"], dual_env, config.island_exe.parent
            )
        else:
            island_proc = launcher([str(config.island_exe), "--startup"], dual_env, config.island_exe.parent)

        # 先等待 LyricIsland.exe Named Pipe 就绪并完成首次 state 连通，再拉起 Center.exe，
        # 避免 Center.exe 启动过早误判 island 未运行而自行 spawnIsland 造成竞态。
        if island_proc.poll() is not None:
            results.append(
                CaseResult(
                    case_id="dual-process-named-pipe-sync",
                    category="双进程真机联调",
                    status="FAIL",
                    duration_s=time.monotonic() - t0,
                    detail=f"LyricIsland.exe 在双进程联调阶段提前退出（{_dual_diag()}）",
                )
            )
            return results

        ready_resp = pipe_requester(pipe_path, "state", None, config.pipe_timeout_s)
        if not isinstance(ready_resp, dict) or ready_resp.get("success") is not True:
            raise RuntimeError(f"LyricIsland.exe 就绪前 Named Pipe state 探测失败：{ready_resp}")
        if island_proc.poll() is not None:
            results.append(
                CaseResult(
                    case_id="dual-process-named-pipe-sync",
                    category="双进程真机联调",
                    status="FAIL",
                    duration_s=time.monotonic() - t0,
                    detail=f"LyricIsland.exe 在 Named Pipe 就绪探测后异常退出（{_dual_diag()}）",
                )
            )
            return results

        if launcher is default_process_launcher:
            center_proc, center_stderr_file = _launch_with_captured_stderr(
                [str(center_exe), "--page=settings"], dual_env, center_cwd
            )
        else:
            center_proc = launcher([str(center_exe), "--page=settings"], dual_env, center_cwd)
        sleep_fn(min(1.0, config.startup_hold_s))
        if island_proc.poll() is not None:
            results.append(
                CaseResult(
                    case_id="dual-process-named-pipe-sync",
                    category="双进程真机联调",
                    status="FAIL",
                    duration_s=time.monotonic() - t0,
                    detail=f"LyricIsland.exe 在拉起 Center.exe 后提前退出（{_dual_diag()}）",
                )
            )
            return results

        center_early_rc = center_proc.poll()
        center_is_shim_diag = False
        if center_early_rc is not None:
            center_is_shim_diag = not config.expect_center_gui and _is_center_shim_disabled_exit(
                center_early_rc, _read_stderr_text(center_proc, center_stderr_file)
            )
            if not center_is_shim_diag and _is_crash_exit_code(center_early_rc):
                results.append(
                    CaseResult(
                        case_id="dual-process-named-pipe-sync",
                        category="双进程真机联调",
                        status="FAIL",
                        duration_s=time.monotonic() - t0,
                        detail=f"LyricIsland.Center.exe 在双进程联调阶段异常退出（{_dual_diag()}）",
                    )
                )
                return results
            if config.expect_center_gui:
                results.append(
                    CaseResult(
                        case_id="dual-process-named-pipe-sync",
                        category="双进程真机联调",
                        status="FAIL",
                        duration_s=time.monotonic() - t0,
                        detail=f"LyricIsland.Center.exe 在 GUI 驻留模式下提前退出（{_dual_diag()}）",
                    )
                )
                return results

        # 双进程共存下校验 Named Pipe state 探测、update 写入、state 回读及磁盘 settings.json 同步
        state_resp = pipe_requester(pipe_path, "state", None, config.pipe_timeout_s)
        if not isinstance(state_resp, dict) or state_resp.get("success") is not True:
            raise RuntimeError(f"双进程共存下 Named Pipe state 探测失败：{state_resp}")

        upd_resp = pipe_requester(
            pipe_path,
            "update",
            {"key": "SettingsTheme", "value": "Dark"},
            config.pipe_timeout_s,
        )
        if not isinstance(upd_resp, dict) or upd_resp.get("success") is not True:
            raise RuntimeError(f"双进程共存下 Named Pipe update 双向配置同步失败：{upd_resp}")

        verify_resp = pipe_requester(pipe_path, "state", None, config.pipe_timeout_s)
        synced_theme = (
            (verify_resp.get("settings") or {}).get("SettingsTheme") if isinstance(verify_resp, dict) else None
        )
        if synced_theme != "Dark":
            raise RuntimeError(f"双向配置同步回读不一致：expected='Dark', actual={synced_theme!r}")

        settings_json_path = dual_dir / "settings.json"
        if launcher is default_process_launcher or settings_json_path.is_file():
            if not settings_json_path.is_file():
                raise RuntimeError(f"双进程 update 后未落盘 settings.json：{settings_json_path}")
            disk_settings = json.loads(settings_json_path.read_text(encoding="utf-8"))
            disk_theme = disk_settings.get("SettingsTheme") if isinstance(disk_settings, dict) else None
            if disk_theme != "Dark":
                raise RuntimeError(f"磁盘 settings.json 同步不一致：expected='Dark', actual={disk_theme!r}")

        if center_is_shim_diag:
            ok_stop_center, rc_c, note_c = True, center_early_rc, "无 GUI 垫片模式已按预期返回诊断并退出（rc=1）"
        else:
            ok_stop_center, rc_c, note_c = _graceful_stop(
                center_proc, config.shutdown_timeout_s, tray_resident_on_wm_close=True
            )
        ok_stop_island, rc_i, note_i = _graceful_stop(
            island_proc,
            config.shutdown_timeout_s,
            pipe_path=pipe_path if (sys.platform == "win32" or launcher is default_process_launcher) else None,
            pipe_requester=pipe_requester,
        )
        if not (ok_stop_center and ok_stop_island):
            results.append(
                CaseResult(
                    case_id="dual-process-named-pipe-sync",
                    category="双进程真机联调",
                    status="FAIL",
                    duration_s=time.monotonic() - t0,
                    detail=f"双进程优雅退出异常：center=({note_c}), island=({note_i})（{_dual_diag()}）",
                )
            )
        else:
            results.append(
                CaseResult(
                    case_id="dual-process-named-pipe-sync",
                    category="双进程真机联调",
                    status="PASS",
                    duration_s=time.monotonic() - t0,
                    detail=(
                        f"Named Pipe `{pipe_path}` 就绪探测与双进程共存下 SettingsTheme='Dark' 双向同步通过，"
                        f"双进程优雅退出无残留（center_rc={rc_c}, island_rc={rc_i}）"
                    ),
                )
            )
    except Exception as exc:
        results.append(
            CaseResult(
                case_id="dual-process-named-pipe-sync",
                category="双进程真机联调",
                status="FAIL",
                duration_s=time.monotonic() - t0,
                detail=f"双进程 Named Pipe 联调异常：{exc}（{_dual_diag()}）",
            )
        )
    finally:
        for proc in (center_proc, island_proc):
            if proc is not None and proc.poll() is None:
                _kill_process_tree(proc, wait_timeout_s=5.0)
        for fh in (center_stderr_file, island_stderr_file):
            if fh is not None:
                try:
                    fh.close()
                except OSError:
                    pass
        _wait_for_dir_unlocked(dual_dir, timeout_s=3.0, sleep_fn=sleep_fn)

    return results


def run_artifact_integrity_checks(config: GateConfig) -> list[CaseResult]:
    results: list[CaseResult] = []
    if config.artifact_dir is None:
        results.append(
            CaseResult(
                case_id="artifact-integrity",
                category="产物完整性与零残留",
                status="SKIP",
                duration_s=0.0,
                detail="未指定 --artifact-dir，跳过打包产物完整性校验",
            )
        )
        return results

    artifact_dir = config.artifact_dir
    if not artifact_dir.is_dir():
        results.append(
            CaseResult(
                case_id="artifact-dir-exists",
                category="产物完整性与零残留",
                status="FAIL",
                duration_s=0.0,
                detail=f"指定的产物目录不存在：{artifact_dir}",
            )
        )
        return results

    # 3a. 必需二进制检查（对齐 5 个正式二进制清单；未开启 --require-center 时 LyricIsland.Center.exe 可选）
    t0 = time.monotonic()
    missing_bins: list[str] = []
    present: list[str] = []
    for name in REQUIRED_CORE_BINARIES:
        target = artifact_dir / name
        if not target.is_file() or target.stat().st_size == 0:
            missing_bins.append(name)
        else:
            present.append(name)

    center_bin = artifact_dir / CENTER_BINARY_NAME
    if config.require_center:
        if not center_bin.is_file() or center_bin.stat().st_size == 0:
            missing_bins.append(CENTER_BINARY_NAME)
        else:
            present.append(CENTER_BINARY_NAME)
    elif center_bin.is_file():
        if center_bin.stat().st_size == 0:
            missing_bins.append(CENTER_BINARY_NAME)
        else:
            present.append(CENTER_BINARY_NAME)

    if missing_bins:
        results.append(
            CaseResult(
                case_id="artifact-required-binaries",
                category="产物完整性与零残留",
                status="FAIL",
                duration_s=time.monotonic() - t0,
                detail="产物目录缺少必需二进制文件或文件为空：" + ", ".join(missing_bins),
            )
        )
    else:
        results.append(
            CaseResult(
                case_id="artifact-required-binaries",
                category="产物完整性与零残留",
                status="PASS",
                duration_s=time.monotonic() - t0,
                detail="必需二进制完整：" + ", ".join(present),
            )
        )

    # 3b. Assets/Locales/ JSON 校验
    t0 = time.monotonic()
    locales_dir = artifact_dir / "Assets" / "Locales"
    locale_errors: list[str] = []
    valid_locales: list[str] = []
    if not locales_dir.is_dir():
        locale_errors.append(f"缺少目录：{locales_dir}")
    else:
        json_files = sorted(locales_dir.glob("*.json"))
        if not json_files:
            locale_errors.append("Assets/Locales/ 下未发现任何 .json 语言包")
        for jf in json_files:
            try:
                parsed = json.loads(jf.read_text(encoding="utf-8"))
                if not isinstance(parsed, dict) or not parsed:
                    locale_errors.append(f"{jf.name} 不是非空 JSON 对象")
                else:
                    valid_locales.append(f"{jf.name}({len(parsed)} keys)")
            except (OSError, json.JSONDecodeError) as exc:
                locale_errors.append(f"{jf.name} JSON 解析失败：{exc}")

    results.append(
        CaseResult(
            case_id="artifact-locales-json",
            category="产物完整性与零残留",
            status="PASS" if not locale_errors else "FAIL",
            duration_s=time.monotonic() - t0,
            detail=("语言包校验通过：" + ", ".join(valid_locales)) if not locale_errors else "; ".join(locale_errors),
        )
    )

    # 3c. Assets/ 字体与图标资源检查
    t0 = time.monotonic()
    assets_dir = artifact_dir / "Assets"
    fonts: list[str] = []
    icons: list[str] = []
    if assets_dir.is_dir():
        for item in assets_dir.rglob("*"):
            if not item.is_file():
                continue
            ext = item.suffix.lower()
            if ext in FONT_EXTENSIONS:
                fonts.append(str(item.relative_to(artifact_dir)))
            if ext in ICON_EXTENSIONS:
                icons.append(str(item.relative_to(artifact_dir)))

    asset_missing: list[str] = []
    if not fonts:
        asset_missing.append("Assets/ 下未发现字体资源（.ttf/.otf/.ttc/.woff/.woff2）")
    if not icons:
        asset_missing.append("Assets/ 下未发现图标资源（.ico/.png/.svg）")

    results.append(
        CaseResult(
            case_id="artifact-fonts-and-icons",
            category="产物完整性与零残留",
            status="PASS" if not asset_missing else "FAIL",
            duration_s=time.monotonic() - t0,
            detail=(
                f"资源完备：字体 {len(fonts)} 个，图标 {len(icons)} 个"
                if not asset_missing
                else "; ".join(asset_missing)
            ),
        )
    )

    # 3d. 产物零残留门禁（严禁 DotIsle.Center.Native.exe / dotisle.controlcenter.exe 或 yoga 动态库/残留文件）
    t0 = time.monotonic()
    residues: list[str] = []
    for item in sorted(artifact_dir.rglob("*")):
        rel = item.relative_to(artifact_dir).as_posix()
        name = item.name
        for label, pattern in ARTIFACT_FORBIDDEN_NAME_PATTERNS:
            if pattern.search(name) or pattern.search(rel):
                residues.append(f"{rel}（命中 {label}）")
                break

    results.append(
        CaseResult(
            case_id="artifact-zero-residue",
            category="产物完整性与零残留",
            status="PASS" if not residues else "FAIL",
            duration_s=time.monotonic() - t0,
            detail=(
                "产物目录零历史残留（无 DotIsle.Center.Native、dotisle.controlcenter 或 yoga 相关文件）"
                if not residues
                else "检测到禁止残留文件：" + ", ".join(residues)
            ),
        )
    )

    return results


def run_repo_zero_residue_check(config: GateConfig) -> CaseResult:
    if not config.check_repo_zero_residue:
        return CaseResult(
            case_id="repo-zero-residue",
            category="仓库源码零残留扫描",
            status="SKIP",
            duration_s=0.0,
            detail="未开启 --check-repo-zero-residue（默认关闭，待 PR #181 合入后由 CI 开启）",
        )

    t0 = time.monotonic()
    root = config.repo_root
    findings: list[str] = []

    cc_dir = root / "Cpp" / "control-center"
    if cc_dir.exists():
        findings.append("目录仍存在：Cpp/control-center/")

    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in REPO_SKIP_DIRS]
        base = Path(dirpath)
        for fname in filenames:
            fpath = base / fname
            rel = fpath.relative_to(root).as_posix()
            if rel in REPO_RESIDUE_EXEMPT_FILES:
                continue
            if fpath.suffix.lower() not in REPO_SCAN_EXTENSIONS and fname != "CMakeLists.txt":
                continue
            try:
                content = fpath.read_text(encoding="utf-8", errors="ignore")
            except OSError:
                continue
            for label, pattern in REPO_RESIDUE_PATTERNS:
                if pattern.search(content):
                    findings.append(f"{rel}（命中 {label}）")
                    break

    return CaseResult(
        case_id="repo-zero-residue",
        category="仓库源码零残留扫描",
        status="PASS" if not findings else "FAIL",
        duration_s=time.monotonic() - t0,
        detail=(
            "仓库源码/构建/CI 零历史残留"
            if not findings
            else f"检测到 {len(findings)} 处历史残留：" + "; ".join(findings[:20])
        ),
    )


def sample_windows_process_resources(pid: int) -> tuple[float, float, float]:
    """在 Windows 上无外部依赖采样进程累计 CPU 时间（秒）、WorkingSet（MB）与 PrivateBytes（MB）。"""
    if sys.platform != "win32":
        raise RuntimeError("Windows 进程资源采样仅支持在 Windows 平台执行")

    from ctypes import wintypes

    class FILETIME(ctypes.Structure):
        _fields_ = [
            ("dwLowDateTime", wintypes.DWORD),
            ("dwHighDateTime", wintypes.DWORD),
        ]

    class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("PageFaultCount", wintypes.DWORD),
            ("PeakWorkingSetSize", ctypes.c_size_t),
            ("WorkingSetSize", ctypes.c_size_t),
            ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPagedPoolUsage", ctypes.c_size_t),
            ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
            ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
            ("PagefileUsage", ctypes.c_size_t),
            ("PeakPagefileUsage", ctypes.c_size_t),
            ("PrivateUsage", ctypes.c_size_t),
        ]

    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    PROCESS_VM_READ = 0x0010

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.OpenProcess.restype = wintypes.HANDLE
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL
    kernel32.GetProcessTimes.argtypes = [
        wintypes.HANDLE,
        ctypes.POINTER(FILETIME),
        ctypes.POINTER(FILETIME),
        ctypes.POINTER(FILETIME),
        ctypes.POINTER(FILETIME),
    ]
    kernel32.GetProcessTimes.restype = wintypes.BOOL

    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, False, pid)
    if not handle:
        handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if handle:
        try:
            creation = FILETIME()
            exit_t = FILETIME()
            kernel_t = FILETIME()
            user_t = FILETIME()
            if not kernel32.GetProcessTimes(
                handle,
                ctypes.byref(creation),
                ctypes.byref(exit_t),
                ctypes.byref(kernel_t),
                ctypes.byref(user_t),
            ):
                raise OSError(ctypes.get_last_error(), "GetProcessTimes 失败")

            kernel_100ns = (kernel_t.dwHighDateTime << 32) | kernel_t.dwLowDateTime
            user_100ns = (user_t.dwHighDateTime << 32) | user_t.dwLowDateTime
            cpu_time_s = (kernel_100ns + user_100ns) / 10_000_000.0

            counters = PROCESS_MEMORY_COUNTERS_EX()
            counters.cb = ctypes.sizeof(PROCESS_MEMORY_COUNTERS_EX)
            psapi = ctypes.WinDLL("psapi", use_last_error=True)
            psapi.GetProcessMemoryInfo.argtypes = [
                wintypes.HANDLE,
                ctypes.POINTER(PROCESS_MEMORY_COUNTERS_EX),
                wintypes.DWORD,
            ]
            psapi.GetProcessMemoryInfo.restype = wintypes.BOOL
            if not psapi.GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.cb):
                raise OSError(ctypes.get_last_error(), "GetProcessMemoryInfo 失败")

            ws_mb = counters.WorkingSetSize / (1024.0 * 1024.0)
            priv_raw = counters.PrivateUsage or counters.PagefileUsage
            priv_mb = priv_raw / (1024.0 * 1024.0)
            return cpu_time_s, ws_mb, priv_mb
        finally:
            kernel32.CloseHandle(handle)

    # PowerShell Get-Process 兜底采样
    ps_cmd = (
        f"$p = Get-Process -Id {int(pid)} -ErrorAction Stop; "
        "[PSCustomObject]@{cpu=[double]($p.CPU); ws=[double]($p.WorkingSet64); priv=[double]($p.PrivateMemorySize64)} "
        "| ConvertTo-Json -Compress"
    )
    completed = subprocess.run(
        ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", ps_cmd],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=10.0,
        check=False,
    )
    if completed.returncode != 0 or not completed.stdout.strip():
        raise RuntimeError(f"无法采样进程 pid={pid} 资源：{completed.stderr.strip()}")
    data = json.loads(completed.stdout.strip())
    return (
        float(data.get("cpu", 0.0) or 0.0),
        float(data.get("ws", 0.0) or 0.0) / (1024.0 * 1024.0),
        float(data.get("priv", 0.0) or 0.0) / (1024.0 * 1024.0),
    )


def compute_linear_regression_slope_mb_per_min(points: list[tuple[float, float]]) -> float:
    """对 (elapsed_seconds, memory_mb) 序列执行最小二乘线性回归，返回增长斜率（MB/min）。"""
    n = len(points)
    if n < 2:
        return 0.0
    mean_x = sum(x for x, _ in points) / n
    mean_y = sum(y for _, y in points) / n
    numer = sum((x - mean_x) * (y - mean_y) for x, y in points)
    denom = sum((x - mean_x) ** 2 for x, _ in points)
    if denom <= 1e-12:
        return 0.0
    return (numer / denom) * 60.0


def evaluate_soak_resource_samples(
    samples: list[ProcessResourceSample],
    *,
    warmup_s: float = DEFAULT_SOAK_WARMUP_S,
    max_avg_cpu_pct: float = DEFAULT_SOAK_MAX_AVG_CPU_PCT,
    max_mem_slope_mb_per_min: float = DEFAULT_SOAK_MAX_MEM_SLOPE_MB_PER_MIN,
    max_mem_delta_mb: float = DEFAULT_SOAK_MAX_MEM_DELTA_MB,
    cpu_count: int | None = None,
) -> tuple[bool, SoakMetricsSummary, list[str]]:
    """剔除冷启动预热期，计算稳态空闲 CPU% 与内存线性回归斜率并执行硬门槛判定。"""
    errors: list[str] = []
    cores = max(1, int(cpu_count if cpu_count is not None else (os.cpu_count() or 1)))

    if len(samples) < 2:
        empty_summary = SoakMetricsSummary(
            sample_count=len(samples),
            steady_sample_count=0,
            duration_s=samples[-1].elapsed_s - samples[0].elapsed_s if samples else 0.0,
            warmup_s=warmup_s,
            avg_cpu_pct=0.0,
            peak_cpu_pct=0.0,
            ws_start_mb=samples[0].working_set_mb if samples else 0.0,
            ws_end_mb=samples[-1].working_set_mb if samples else 0.0,
            ws_delta_mb=0.0,
            ws_slope_mb_per_min=0.0,
            private_start_mb=samples[0].private_bytes_mb if samples else 0.0,
            private_end_mb=samples[-1].private_bytes_mb if samples else 0.0,
            private_delta_mb=0.0,
            private_slope_mb_per_min=0.0,
        )
        return False, empty_summary, [f"有效资源采样点不足（{len(samples)} < 2）"]

    # 计算相邻采样区间 CPU%（若调用方未显式注入 cpu_pct）
    enriched: list[ProcessResourceSample] = []
    for idx, sample in enumerate(samples):
        cpu_pct = sample.cpu_pct
        if cpu_pct is None and idx > 0:
            prev = samples[idx - 1]
            dt = sample.elapsed_s - prev.elapsed_s
            dcpu = max(0.0, sample.cpu_time_s - prev.cpu_time_s)
            if dt > 1e-6:
                cpu_pct = (dcpu / (dt * cores)) * 100.0
        enriched.append(
            ProcessResourceSample(
                elapsed_s=sample.elapsed_s,
                cpu_time_s=sample.cpu_time_s,
                working_set_mb=sample.working_set_mb,
                private_bytes_mb=sample.private_bytes_mb,
                cpu_pct=cpu_pct,
            )
        )

    steady = [s for s in enriched if s.elapsed_s >= warmup_s]
    if len(steady) < 2:
        steady = enriched[-2:]

    steady_cpus = [s.cpu_pct for s in steady if s.cpu_pct is not None]
    if not steady_cpus:
        steady_cpus = [s.cpu_pct for s in enriched if s.cpu_pct is not None]
    avg_cpu_pct = (sum(steady_cpus) / len(steady_cpus)) if steady_cpus else 0.0
    peak_cpu_pct = max(steady_cpus) if steady_cpus else 0.0

    ws_start = steady[0].working_set_mb
    ws_end = steady[-1].working_set_mb
    ws_delta = ws_end - ws_start
    ws_slope = compute_linear_regression_slope_mb_per_min([(s.elapsed_s, s.working_set_mb) for s in steady])

    priv_start = steady[0].private_bytes_mb
    priv_end = steady[-1].private_bytes_mb
    priv_delta = priv_end - priv_start
    priv_slope = compute_linear_regression_slope_mb_per_min([(s.elapsed_s, s.private_bytes_mb) for s in steady])

    summary = SoakMetricsSummary(
        sample_count=len(enriched),
        steady_sample_count=len(steady),
        duration_s=enriched[-1].elapsed_s - enriched[0].elapsed_s,
        warmup_s=warmup_s,
        avg_cpu_pct=avg_cpu_pct,
        peak_cpu_pct=peak_cpu_pct,
        ws_start_mb=ws_start,
        ws_end_mb=ws_end,
        ws_delta_mb=ws_delta,
        ws_slope_mb_per_min=ws_slope,
        private_start_mb=priv_start,
        private_end_mb=priv_end,
        private_delta_mb=priv_delta,
        private_slope_mb_per_min=priv_slope,
    )

    if avg_cpu_pct > max_avg_cpu_pct:
        errors.append(f"稳态平均空闲 CPU={avg_cpu_pct:.2f}% 超过硬门槛 {max_avg_cpu_pct:.2f}%")
    if ws_slope > max_mem_slope_mb_per_min:
        errors.append(
            f"WorkingSet 线性回归增长斜率={ws_slope:.2f} MB/min 超过硬门槛 {max_mem_slope_mb_per_min:.2f} MB/min"
        )
    if priv_slope > max_mem_slope_mb_per_min:
        errors.append(
            f"PrivateBytes 线性回归增长斜率={priv_slope:.2f} MB/min 超过硬门槛 {max_mem_slope_mb_per_min:.2f} MB/min"
        )
    if ws_delta > max_mem_delta_mb:
        errors.append(f"WorkingSet 净增长={ws_delta:.2f} MB 超过硬门槛 {max_mem_delta_mb:.2f} MB")
    if priv_delta > max_mem_delta_mb:
        errors.append(f"PrivateBytes 净增长={priv_delta:.2f} MB 超过硬门槛 {max_mem_delta_mb:.2f} MB")

    return len(errors) == 0, summary, errors


def run_soak_resource_checks(
    config: GateConfig,
    work_dir: Path,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    resource_sampler: ResourceSampler | None = None,
    sleep_fn: Callable[[float], None] = time.sleep,
    clock_fn: Callable[[], float] = time.monotonic,
    is_windows: bool | None = None,
) -> list[CaseResult]:
    """执行 30s Soak 稳态空闲 CPU%（<= 5%）与内存线性回归斜率（<= 15 MB/min）硬门禁。"""
    category = "30s Soak 稳态资源门禁"
    if config.skip_soak_metrics:
        return [
            CaseResult(
                case_id="soak-resource-gate",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="已显式开启 --skip-soak-metrics，跳过 30s Soak 稳态资源门禁",
            )
        ]

    if config.island_exe is None:
        return [
            CaseResult(
                case_id="soak-resource-gate",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="未指定 --island-exe，跳过 30s Soak 稳态资源门禁",
            )
        ]

    if not config.island_exe.is_file():
        return [
            CaseResult(
                case_id="soak-resource-gate",
                category=category,
                status="FAIL",
                duration_s=0.0,
                detail=f"指定的 LyricIsland.exe 不存在：{config.island_exe}",
            )
        ]

    win = (sys.platform == "win32") if is_windows is None else is_windows
    if not win and resource_sampler is None:
        return [
            CaseResult(
                case_id="soak-resource-gate",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail=f"当前平台为 {sys.platform}，非 Windows 环境跳过 30s Soak 进程资源采样",
            )
        ]

    sampler = sample_windows_process_resources if resource_sampler is None else resource_sampler
    t0 = clock_fn()
    soak_dir = work_dir / "soak_resource_gate"
    write_consent_record(soak_dir)
    pipe_name = f"{config.pipe_name}.Soak.{os.getpid()}"
    pipe_path = f"\\\\.\\pipe\\{pipe_name}"
    env = _build_isolated_env(soak_dir, pipe_name)
    proc = launcher([str(config.island_exe), "--startup"], env, config.island_exe.parent)

    samples: list[ProcessResourceSample] = []
    try:
        # 确认 Named Pipe 就绪（允许单测跳过未注入的真实 pipe）
        if win or pipe_requester is not default_pipe_request:
            ready_resp = pipe_requester(pipe_path, "state", None, config.pipe_timeout_s)
            if not isinstance(ready_resp, dict) or ready_resp.get("success") is not True:
                return [
                    CaseResult(
                        case_id="soak-resource-gate",
                        category=category,
                        status="FAIL",
                        duration_s=max(0.0, clock_fn() - t0),
                        detail=f"Soak 启动后 Named Pipe state 就绪探测失败：{ready_resp}",
                    )
                ]

        soak_start = clock_fn()
        target_duration = max(1.0, config.soak_seconds)
        interval = max(0.2, min(config.soak_sample_interval_s, target_duration / 2.0))

        while True:
            rc = proc.poll()
            if rc is not None:
                return [
                    CaseResult(
                        case_id="soak-resource-gate",
                        category=category,
                        status="FAIL",
                        duration_s=max(0.0, clock_fn() - t0),
                        detail=f"LyricIsland.exe 在 30s Soak 期间提前退出（exit={rc}，已采样 {len(samples)} 点）",
                    )
                ]

            elapsed = max(0.0, clock_fn() - soak_start)
            cpu_s, ws_mb, priv_mb = sampler(proc.pid)
            samples.append(
                ProcessResourceSample(
                    elapsed_s=elapsed,
                    cpu_time_s=cpu_s,
                    working_set_mb=ws_mb,
                    private_bytes_mb=priv_mb,
                )
            )
            if elapsed >= target_duration:
                break
            sleep_fn(min(interval, max(0.0, target_duration - elapsed)))

        ok_stop, stop_rc, stop_note = _graceful_stop(
            proc,
            config.shutdown_timeout_s,
            pipe_path=pipe_path if (win or launcher is default_process_launcher) else None,
            pipe_requester=pipe_requester,
        )
        passed, summary, errors = evaluate_soak_resource_samples(
            samples,
            warmup_s=config.soak_warmup_s,
            max_avg_cpu_pct=config.soak_max_avg_cpu_pct,
            max_mem_slope_mb_per_min=config.soak_max_mem_slope_mb_per_min,
            max_mem_delta_mb=config.soak_max_mem_delta_mb,
        )
        if not ok_stop:
            passed = False
            errors.append(f"Soak 结束后优雅退出异常：{stop_note}（exit={stop_rc}）")

        metrics_note = (
            f"采样={summary.sample_count}点(稳态{summary.steady_sample_count}点, "
            f"时长={summary.duration_s:.1f}s, 预热剔除={summary.warmup_s:.1f}s), "
            f"空闲CPU均值={summary.avg_cpu_pct:.2f}%/峰值={summary.peak_cpu_pct:.2f}%, "
            f"WorkingSet={summary.ws_start_mb:.1f}->{summary.ws_end_mb:.1f}MB"
            f"(Δ={summary.ws_delta_mb:+.2f}MB, 斜率={summary.ws_slope_mb_per_min:+.2f}MB/min), "
            f"Private={summary.private_start_mb:.1f}->{summary.private_end_mb:.1f}MB"
            f"(Δ={summary.private_delta_mb:+.2f}MB, 斜率={summary.private_slope_mb_per_min:+.2f}MB/min)"
        )
        detail = (
            f"30s Soak 稳态资源门禁通过：{metrics_note}"
            if passed
            else f"30s Soak 稳态资源门禁失败：{'; '.join(errors)} | {metrics_note}"
        )
        return [
            CaseResult(
                case_id="soak-resource-gate",
                category=category,
                status="PASS" if passed else "FAIL",
                duration_s=max(0.0, clock_fn() - t0),
                detail=detail,
            )
        ]
    except Exception as exc:
        return [
            CaseResult(
                case_id="soak-resource-gate",
                category=category,
                status="FAIL",
                duration_s=max(0.0, clock_fn() - t0),
                detail=f"30s Soak 稳态资源门禁执行异常：{exc}",
            )
        ]
    finally:
        if proc.poll() is None:
            _kill_process_tree(proc, wait_timeout_s=5.0)
        _wait_for_dir_unlocked(soak_dir, timeout_s=3.0, sleep_fn=sleep_fn)


def run_post_package_smoke_checks(
    config: GateConfig,
    work_dir: Path,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    sleep_fn: Callable[[float], None] = time.sleep,
    is_windows: bool | None = None,
) -> list[CaseResult]:
    """执行最终发布包 ZIP 打包校验与空白目录解压即跑真机冒烟。"""
    category = "发布包解压即跑冒烟"
    if config.skip_post_package_smoke:
        return [
            CaseResult(
                case_id="post-package-smoke",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="已显式开启 --skip-post-package-smoke，跳过发布包解压即跑冒烟",
            )
        ]

    if config.artifact_dir is None or not config.artifact_dir.is_dir():
        return [
            CaseResult(
                case_id="post-package-smoke",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="未指定有效的 --artifact-dir，跳过发布包解压即跑冒烟",
            )
        ]

    win = (sys.platform == "win32") if is_windows is None else is_windows
    run_live = config.island_exe is not None and (win or launcher is not default_process_launcher)
    version = post_pkg_e2e.detect_repo_version(config.repo_root)
    outcomes = post_pkg_e2e.run_post_package_smoke_suite(
        artifact_dir=config.artifact_dir,
        work_dir=work_dir,
        pipe_prefix=config.pipe_name,
        version=version,
        require_center=config.require_center,
        expect_center_gui=config.expect_center_gui,
        run_live_launch=run_live,
        pipe_timeout_s=config.pipe_timeout_s,
        shutdown_timeout_s=config.shutdown_timeout_s,
        hold_s=min(1.5, config.startup_hold_s),
        launcher=launcher,
        pipe_requester=pipe_requester if (win or pipe_requester is not default_pipe_request) else None,
        sleep_fn=sleep_fn,
    )
    return [
        CaseResult(
            case_id=item.case_id,
            category=item.category,
            status="PASS" if item.passed else "FAIL",
            duration_s=item.duration_s,
            detail=item.detail,
        )
        for item in outcomes
    ]


def run_ota_upgrade_checks(
    config: GateConfig,
    work_dir: Path,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    sleep_fn: Callable[[float], None] = time.sleep,
    is_windows: bool | None = None,
) -> list[CaseResult]:
    """执行 OTA 更新器真机负向安全拦截 + 原地自升级闭环校验。"""
    category = "OTA 更新器自升级闭环"
    if config.skip_ota_upgrade:
        return [
            CaseResult(
                case_id="ota-upgrade-suite",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="已显式开启 --skip-ota-upgrade，跳过 OTA 更新器自升级闭环校验",
            )
        ]

    if config.artifact_dir is None or not config.artifact_dir.is_dir():
        return [
            CaseResult(
                case_id="ota-upgrade-suite",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="未指定有效的 --artifact-dir，跳过 OTA 更新器自升级闭环校验",
            )
        ]

    win = (sys.platform == "win32") if is_windows is None else is_windows
    if config.island_exe is None or (not win and launcher is default_process_launcher):
        return [
            CaseResult(
                case_id="ota-upgrade-suite",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="未指定 --island-exe 或当前为非 Windows 无 mock 环境，跳过 OTA 更新器实机闭环校验",
            )
        ]

    outcomes = ota_e2e.run_ota_upgrade_e2e_suite(
        artifact_dir=config.artifact_dir,
        work_dir=work_dir,
        pipe_prefix=config.pipe_name,
        pipe_timeout_s=config.pipe_timeout_s,
        shutdown_timeout_s=config.shutdown_timeout_s,
        launcher=launcher,
        pipe_requester=pipe_requester if (win or pipe_requester is not default_pipe_request) else None,
        sleep_fn=sleep_fn,
        is_windows=win,
    )
    return [
        CaseResult(
            case_id=item.case_id,
            category=item.category,
            status="PASS" if item.passed else "FAIL",
            duration_s=item.duration_s,
            detail=item.detail,
        )
        for item in outcomes
    ]


def _verify_persisted_settings_theme(
    settings_path: Path,
    expected_theme: str,
    *,
    require_file: bool,
    max_attempts: int = 1,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> tuple[bool, str]:
    """校验沙箱 settings.json 是否已落盘且 SettingsTheme 与预期一致。"""
    last_reason = f"未落盘 settings.json：{settings_path}"
    attempts = max(1, max_attempts)
    for idx in range(attempts):
        if not settings_path.is_file():
            if not require_file:
                return True, "mock 模式未生成磁盘 settings.json（跳过落盘文件校验）"
            last_reason = f"沙箱 settings.json 不存在：{settings_path}"
        else:
            try:
                loaded = json.loads(settings_path.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError) as exc:
                last_reason = f"沙箱 settings.json 无法解析为合法 JSON：{exc}"
            else:
                if not isinstance(loaded, dict):
                    last_reason = f"沙箱 settings.json 根结构不是 JSON 对象（type={type(loaded).__name__}）"
                else:
                    actual_theme = loaded.get("SettingsTheme")
                    if actual_theme == expected_theme:
                        return True, f"settings.json 已落盘且 SettingsTheme={actual_theme!r}"
                    last_reason = (
                        f"settings.json 中 SettingsTheme 不一致：expected={expected_theme!r}, actual={actual_theme!r}"
                    )
        if idx + 1 < attempts:
            sleep_fn(0.1)
    return False, last_reason


def run_dual_process_persist_sync_restart_check(
    config: GateConfig,
    work_dir: Path,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    sleep_fn: Callable[[float], None] = time.sleep,
    uia_probe: uia_e2e.UiaProbeRunner | None = None,
    is_windows: bool | None = None,
    require_settings_file: bool = True,
) -> CaseResult:
    """深水区双进程配置持久化闭环 E2E：UIA 真实交互 -> settings.json 落盘 -> Named Pipe 实时同步 -> 双进程停启 -> 重启后配置保持。"""
    case_id = "dual-process-persist-sync-restart-retention"
    category = "双进程配置持久化闭环"

    if config.skip_uia_gui:
        return CaseResult(
            case_id=case_id,
            category=category,
            status="SKIP",
            duration_s=0.0,
            detail="已显式开启 --skip-uia-gui，跳过双进程配置持久化与重启闭环校验",
        )

    if config.island_exe is None or not config.island_exe.is_file():
        return CaseResult(
            case_id=case_id,
            category=category,
            status="FAIL" if config.require_center else "SKIP",
            duration_s=0.0,
            detail="缺少有效的 --island-exe，无法执行双进程配置持久化与重启闭环校验",
        )

    if config.center_exe is None or not config.center_exe.is_file():
        return CaseResult(
            case_id=case_id,
            category=category,
            status="FAIL" if config.require_center else "SKIP",
            duration_s=0.0,
            detail="缺少有效的 --center-exe，无法执行双进程配置持久化与重启闭环校验",
        )

    win = (sys.platform == "win32") if is_windows is None else is_windows
    if not win and uia_probe is None:
        return CaseResult(
            case_id=case_id,
            category=category,
            status="SKIP",
            duration_s=0.0,
            detail=f"当前平台为 {sys.platform}，非 Windows 环境跳过双进程 UIA 配置持久化闭环校验",
        )

    t0 = time.monotonic()
    persist_dir = work_dir / "dual_process_persist_restart"
    pipe_name_1 = f"{config.pipe_name}.PersistR1.{os.getpid()}"
    pipe_path_1 = f"\\\\.\\pipe\\{pipe_name_1}"
    pipe_name_2 = f"{config.pipe_name}.PersistR2.{os.getpid()}"
    pipe_path_2 = f"\\\\.\\pipe\\{pipe_name_2}"

    env_phase1 = uia_e2e.build_uia_sandbox_env(persist_dir, pipe_name_1)
    settings_json_path = Path(env_phase1["LYRICISLAND_NATIVE_DATA"]) / "settings.json"
    gui_launcher: uia_e2e.ProcessLauncher = (
        uia_e2e._default_gui_process_launcher if launcher is default_process_launcher else launcher
    )
    probe_fn = uia_e2e.default_windows_uia_probe if uia_probe is None else uia_probe
    poll_attempts = 20 if launcher is default_process_launcher else 1
    wait_timeout_s = max(10.0, config.pipe_timeout_s)

    island_proc_1: ManagedProcess | None = None
    center_proc_1: ManagedProcess | None = None
    island_proc_2: ManagedProcess | None = None
    center_proc_2: ManagedProcess | None = None

    try:
        # 1. 首次在独立临时沙箱目录同时拉起 LyricIsland.exe 与 LyricIsland.Center.exe --page=settings
        island_proc_1 = gui_launcher([str(config.island_exe), "--startup"], env_phase1, config.island_exe.parent)
        if island_proc_1.poll() is not None:
            raise RuntimeError(f"首次启动 LyricIsland.exe 提前退出（exit={island_proc_1.poll()}）")

        ready_resp_1 = pipe_requester(pipe_path_1, "state", None, config.pipe_timeout_s)
        if not isinstance(ready_resp_1, dict) or ready_resp_1.get("success") is not True:
            raise RuntimeError(f"首次启动 LyricIsland.exe Named Pipe state 探测失败：{ready_resp_1}")

        center_proc_1 = gui_launcher([str(config.center_exe), "--page=settings"], env_phase1, config.center_exe.parent)
        sleep_fn(min(1.0, config.startup_hold_s))
        if island_proc_1.poll() is not None:
            raise RuntimeError(f"首次拉起控制中心后 LyricIsland.exe 异常退出（exit={island_proc_1.poll()}）")
        if center_proc_1.poll() is not None:
            raise RuntimeError(f"首次拉起 LyricIsland.Center.exe 提前退出（exit={center_proc_1.poll()}）")

        # 2. 对控制中心执行真实 UIA 交互探针并检查零 #32770 弹窗，再写入 SettingsTheme="Dark" 校验落盘与实时同步
        center_probe_1 = probe_fn(
            center_proc_1.pid,
            mode="center",
            wait_timeout_s=wait_timeout_s,
            min_width=uia_e2e.CENTER_MIN_WIDTH,
            min_height=uia_e2e.CENTER_MIN_HEIGHT,
            interact=True,
        )
        ok_center_1, detail_center_1 = uia_e2e.evaluate_center_uia_probe(
            "settings",
            center_probe_1,
            process_exit_code=center_proc_1.poll(),
            require_interaction=True,
        )
        if not ok_center_1:
            raise RuntimeError(f"首次控制中心 UIA 交互校验失败：{detail_center_1}")

        island_probe_1 = probe_fn(
            island_proc_1.pid,
            mode="island",
            wait_timeout_s=wait_timeout_s,
            interact=False,
        )
        ok_island_1, detail_island_1 = uia_e2e.evaluate_island_uia_probe(
            island_probe_1,
            process_exit_code=island_proc_1.poll(),
        )
        if not ok_island_1:
            raise RuntimeError(f"首次 LyricIsland.exe UIA/弹窗校验失败：{detail_island_1}")

        upd_resp = pipe_requester(
            pipe_path_1,
            "update",
            {"key": "SettingsTheme", "value": "Dark"},
            config.pipe_timeout_s,
        )
        if not isinstance(upd_resp, dict) or upd_resp.get("success") is not True:
            raise RuntimeError(f"Named Pipe update 切换 SettingsTheme='Dark' 失败：{upd_resp}")

        sync_resp_1 = pipe_requester(pipe_path_1, "state", None, config.pipe_timeout_s)
        synced_theme_1 = (
            (sync_resp_1.get("settings") or {}).get("SettingsTheme") if isinstance(sync_resp_1, dict) else None
        )
        if not isinstance(sync_resp_1, dict) or sync_resp_1.get("success") is not True or synced_theme_1 != "Dark":
            raise RuntimeError(
                f"首次跨进程 Named Pipe 实时同步校验失败：expected='Dark', actual={synced_theme_1!r}, resp={sync_resp_1}"
            )

        ok_disk_1, disk_note_1 = _verify_persisted_settings_theme(
            settings_json_path,
            "Dark",
            require_file=require_settings_file,
            max_attempts=poll_attempts,
            sleep_fn=sleep_fn,
        )
        if not ok_disk_1:
            raise RuntimeError(f"首次落盘校验失败：{disk_note_1}")

        if island_proc_1.poll() is not None or center_proc_1.poll() is not None:
            raise RuntimeError(
                f"首次同步后存在进程异常退出（island_rc={island_proc_1.poll()}, center_rc={center_proc_1.poll()}）"
            )

        # 3. 优雅停止双进程并确认二者均已完全退出
        ok_stop_c1, rc_c1, note_c1 = _graceful_stop(
            center_proc_1, config.shutdown_timeout_s, tray_resident_on_wm_close=True
        )
        ok_stop_i1, rc_i1, note_i1 = _graceful_stop(
            island_proc_1,
            config.shutdown_timeout_s,
            pipe_path=pipe_path_1 if (win or launcher is default_process_launcher) else None,
            pipe_requester=pipe_requester,
        )
        if not (ok_stop_c1 and ok_stop_i1) or center_proc_1.poll() is None or island_proc_1.poll() is None:
            raise RuntimeError(
                f"首次停止双进程异常：center=({note_c1}, poll={center_proc_1.poll()}), "
                f"island=({note_i1}, poll={island_proc_1.poll()})"
            )
        _wait_for_dir_unlocked(persist_dir, timeout_s=3.0, sleep_fn=sleep_fn)

        # 4. 使用同一沙箱配置目录重新拉起双进程
        env_phase2 = uia_e2e.build_uia_sandbox_env(persist_dir, pipe_name_2)
        island_proc_2 = gui_launcher([str(config.island_exe), "--startup"], env_phase2, config.island_exe.parent)
        if island_proc_2.poll() is not None:
            raise RuntimeError(f"重启后 LyricIsland.exe 提前退出（exit={island_proc_2.poll()}）")

        restart_state_resp = pipe_requester(pipe_path_2, "state", None, config.pipe_timeout_s)
        restarted_theme = (
            (restart_state_resp.get("settings") or {}).get("SettingsTheme")
            if isinstance(restart_state_resp, dict)
            else None
        )
        if (
            not isinstance(restart_state_resp, dict)
            or restart_state_resp.get("success") is not True
            or restarted_theme != "Dark"
        ):
            raise RuntimeError(
                f"重启后 LyricIsland.exe Named Pipe state 未保持 Dark："
                f"expected='Dark', actual={restarted_theme!r}, resp={restart_state_resp}"
            )

        center_proc_2 = gui_launcher([str(config.center_exe), "--page=settings"], env_phase2, config.center_exe.parent)
        sleep_fn(max(2.2, min(2.5, config.startup_hold_s)))
        if island_proc_2.poll() is not None:
            raise RuntimeError(f"重启拉起控制中心后 LyricIsland.exe 异常退出（exit={island_proc_2.poll()}）")
        if center_proc_2.poll() is not None:
            raise RuntimeError(f"重启后 LyricIsland.Center.exe 提前退出（exit={center_proc_2.poll()}）")

        # 5. 验证重启后磁盘 settings.json 保持 Dark、UIA 可正常发现控制中心且双进程零 #32770 弹窗
        ok_disk_2, disk_note_2 = _verify_persisted_settings_theme(
            settings_json_path,
            "Dark",
            require_file=require_settings_file,
            max_attempts=poll_attempts,
            sleep_fn=sleep_fn,
        )
        if not ok_disk_2:
            raise RuntimeError(f"重启后配置持久化校验失败：{disk_note_2}")

        center_probe_2 = probe_fn(
            center_proc_2.pid,
            mode="center",
            wait_timeout_s=wait_timeout_s,
            min_width=uia_e2e.CENTER_MIN_WIDTH,
            min_height=uia_e2e.CENTER_MIN_HEIGHT,
            interact=False,
        )
        ok_center_2, detail_center_2 = uia_e2e.evaluate_center_uia_probe(
            "settings",
            center_probe_2,
            process_exit_code=center_proc_2.poll(),
            require_interaction=False,
        )
        if not ok_center_2 and "跳过开屏动画" in detail_center_2:
            sleep_fn(1.0)
            center_probe_2 = probe_fn(
                center_proc_2.pid,
                mode="center",
                wait_timeout_s=wait_timeout_s,
                min_width=uia_e2e.CENTER_MIN_WIDTH,
                min_height=uia_e2e.CENTER_MIN_HEIGHT,
                interact=False,
            )
            ok_center_2, detail_center_2 = uia_e2e.evaluate_center_uia_probe(
                "settings",
                center_probe_2,
                process_exit_code=center_proc_2.poll(),
                require_interaction=False,
            )
        if not ok_center_2:
            raise RuntimeError(f"重启后控制中心 UIA 窗口发现校验失败：{detail_center_2}")

        island_probe_2 = probe_fn(
            island_proc_2.pid,
            mode="island",
            wait_timeout_s=wait_timeout_s,
            interact=False,
        )
        ok_island_2, detail_island_2 = uia_e2e.evaluate_island_uia_probe(
            island_probe_2,
            process_exit_code=island_proc_2.poll(),
        )
        if not ok_island_2:
            raise RuntimeError(f"重启后 LyricIsland.exe UIA/弹窗校验失败：{detail_island_2}")

        # 6. 结束用例并优雅清理双进程，确认零进程残留
        ok_stop_c2, rc_c2, note_c2 = _graceful_stop(
            center_proc_2, config.shutdown_timeout_s, tray_resident_on_wm_close=True
        )
        ok_stop_i2, rc_i2, note_i2 = _graceful_stop(
            island_proc_2,
            config.shutdown_timeout_s,
            pipe_path=pipe_path_2 if (win or launcher is default_process_launcher) else None,
            pipe_requester=pipe_requester,
        )
        if not (ok_stop_c2 and ok_stop_i2) or center_proc_2.poll() is None or island_proc_2.poll() is None:
            raise RuntimeError(
                f"结束清理双进程异常：center=({note_c2}, poll={center_proc_2.poll()}), "
                f"island=({note_i2}, poll={island_proc_2.poll()})"
            )

        action_note = ""
        center_wins_1 = [w for w in center_probe_1.windows if not w.is_auxiliary_system_window and w.visible]
        if center_wins_1:
            primary_1 = max(center_wins_1, key=lambda w: w.rect.width * w.rect.height)
            action_note = f"{uia_e2e.format_control_action_summary(primary_1.interaction.control_action)}；"

        return CaseResult(
            case_id=case_id,
            category=category,
            status="PASS",
            duration_s=time.monotonic() - t0,
            detail=(
                f"双进程配置持久化闭环通过：{action_note}"
                f"首次落盘({disk_note_1})与 Named Pipe 实时同步 SettingsTheme='Dark'；"
                f"双进程停启(rc={rc_c1}/{rc_i1})后复用沙箱重启，重启后 {disk_note_2}、"
                f"Named Pipe 立即返回 'Dark'、UIA 发现重启后控制中心窗口且双进程零 #32770 弹窗；"
                f"清理退出零残留(rc={rc_c2}/{rc_i2})"
            ),
        )
    except Exception as exc:
        return CaseResult(
            case_id=case_id,
            category=category,
            status="FAIL",
            duration_s=time.monotonic() - t0,
            detail=f"双进程配置持久化闭环失败：{exc}",
        )
    finally:
        for proc in (center_proc_2, island_proc_2, center_proc_1, island_proc_1):
            if proc is not None and proc.poll() is None:
                _kill_process_tree(proc, wait_timeout_s=5.0)
        _wait_for_dir_unlocked(persist_dir, timeout_s=3.0, sleep_fn=sleep_fn)


def run_windows_uia_gui_checks(
    config: GateConfig,
    work_dir: Path,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    uia_probe: uia_e2e.UiaProbeRunner | None = None,
    is_windows: bool | None = None,
) -> list[CaseResult]:
    """在 Windows GUI 模式下执行基于原生 Windows UI Automation 的真实 GUI 交互遍历、几何防错位与截图检测。"""
    if config.skip_uia_gui:
        return [
            CaseResult(
                case_id="uia-gui-suite",
                category="Windows UIA 真实 GUI 交互",
                status="SKIP",
                duration_s=0.0,
                detail="已显式开启 --skip-uia-gui，跳过 Windows UIA GUI 交互遍历校验",
            )
        ]

    if not config.expect_center_gui and uia_probe is None:
        return []

    if config.center_exe is None and config.island_exe is None:
        return []

    win = (sys.platform == "win32") if is_windows is None else is_windows
    if not win and uia_probe is None:
        return [
            CaseResult(
                case_id="uia-gui-suite",
                category="Windows UIA 真实 GUI 交互",
                status="SKIP",
                duration_s=0.0,
                detail=f"当前平台为 {sys.platform}，非 Windows 环境跳过原生 UIA 真实 GUI 交互遍历",
            )
        ]

    gui_launcher: uia_e2e.ProcessLauncher = (
        uia_e2e._default_gui_process_launcher if launcher is default_process_launcher else launcher
    )
    probe_fn = uia_e2e.default_windows_uia_probe if uia_probe is None else uia_probe
    screenshots_dir = (
        (config.summary_out.parent / "screenshots") if config.summary_out is not None else (work_dir / "screenshots")
    )
    outcomes = uia_e2e.run_windows_uia_suite(
        island_exe=config.island_exe,
        center_exe=config.center_exe,
        work_dir=work_dir,
        pipe_prefix=config.pipe_name,
        center_routes=config.uia_center_routes,
        window_wait_timeout_s=max(10.0, config.pipe_timeout_s),
        shutdown_timeout_s=config.shutdown_timeout_s,
        launcher=gui_launcher,
        probe_runner=probe_fn,
        screenshots_dir=screenshots_dir,
    )
    return [
        CaseResult(
            case_id=item.case_id,
            category=item.category,
            status="PASS" if item.passed else "FAIL",
            duration_s=item.duration_s,
            detail=item.detail,
        )
        for item in outcomes
    ]


def run_legacy_batch1_e2e_checks(
    config: GateConfig,
    work_dir: Path,
    *,
    legacy_executor: legacy_runner.CommandExecutor | None = None,
    is_windows: bool | None = None,
    node_exe: str | None = None,
    holder_exe: str | None = None,
) -> list[CaseResult]:
    """默认纳入 Batch 1 + Batch 2（17 支历史实机 E2E/Benchmark 脚本）作为每个 PR 必跑硬门禁，零静默跳过。"""
    category = "历史实机 E2E 回归（Batch 1 + Batch 2）"
    if config.skip_legacy_e2e:
        return [
            CaseResult(
                case_id="legacy-e2e-batch1",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail="已显式开启 --skip-legacy-e2e，跳过 Batch 1 + Batch 2 历史实机 E2E 回归",
            )
        ]

    if config.island_exe is None and legacy_executor is None:
        return []

    runtime_dir: Path | None = None
    if config.artifact_dir is not None and config.artifact_dir.is_dir():
        runtime_dir = config.artifact_dir
    elif config.island_exe is not None and config.island_exe.parent.is_dir():
        runtime_dir = config.island_exe.parent

    if runtime_dir is None:
        return [
            CaseResult(
                case_id="legacy-e2e-batch1",
                category=category,
                status="FAIL",
                duration_s=0.0,
                detail="缺少有效的运行产物目录（--artifact-dir 或 --island-exe 所在目录），无法执行 Batch 1 历史实机 E2E",
            )
        ]

    win = (sys.platform == "win32") if is_windows is None else is_windows
    if not win and legacy_executor is None:
        return [
            CaseResult(
                case_id="legacy-e2e-batch1",
                category=category,
                status="SKIP",
                duration_s=0.0,
                detail=f"当前平台为 {sys.platform}，非 Windows 环境且未注入执行器，无法运行 Batch 1 实机 E2E",
            )
        ]

    evidence_dir = (
        config.legacy_e2e_evidence_dir
        if config.legacy_e2e_evidence_dir is not None
        else (config.summary_out.parent if config.summary_out is not None else work_dir)
    )
    outcomes = legacy_runner.run_legacy_e2e_batch(
        runtime_dir=runtime_dir,
        work_dir=work_dir,
        evidence_dir=evidence_dir,
        repo_root=config.repo_root,
        executor=legacy_executor if legacy_executor is not None else legacy_runner.default_command_executor,
        node_exe=node_exe,
        holder_exe=holder_exe,
    )
    mapped: list[CaseResult] = []
    for item in outcomes:
        detail = item.detail
        if item.log_path:
            detail = f"{detail} | log={item.log_path}"
        mapped.append(
            CaseResult(
                case_id=item.case_id,
                category=category,
                status="PASS" if item.passed else "FAIL",
                duration_s=item.duration_s,
                detail=detail,
            )
        )
    return mapped


def enforce_fail_closed_gate(
    results: list[CaseResult],
    config: GateConfig,
    *,
    is_windows: bool | None = None,
) -> CaseResult:
    """Fail-Closed 门禁审计：严禁任何必需子项静默 SKIP（skipped > 0）或必检用例缺失。"""
    win = (sys.platform == "win32") if is_windows is None else is_windows
    full_e2e_mode = config.island_exe is not None or config.require_center or config.expect_center_gui
    present_ids = {r.case_id for r in results}

    allowed_skips: set[str] = set()
    if not config.check_repo_zero_residue:
        allowed_skips.add("repo-zero-residue")
    if config.artifact_dir is None:
        allowed_skips.update({"artifact-integrity", "post-package-smoke", "ota-upgrade-suite"})
    if not full_e2e_mode:
        # 仅产物静态校验模式（未传 --island-exe / --require-center / --expect-center-gui）
        allowed_skips.update(
            {
                "startup-three-state",
                "dual-process-suite",
                "soak-resource-gate",
                "ota-upgrade-suite",
                "uia-gui-suite",
                "legacy-e2e-batch1",
            }
        )
    elif not win:
        # 非 Windows 平台（如 Linux 跨平台单测）未注入 Windows 探针/采样器/执行器时，仅豁免 Windows 专属硬件采集项
        if not config.skip_soak_metrics:
            allowed_skips.add("soak-resource-gate")
        if not config.skip_legacy_e2e:
            allowed_skips.add("legacy-e2e-batch1")
        if not config.skip_ota_upgrade:
            allowed_skips.add("ota-upgrade-suite")

    forbidden_skips = [
        f"{r.case_id} ({r.detail})" for r in results if r.status == "SKIP" and r.case_id not in allowed_skips
    ]

    required_ids: list[str] = []
    if config.artifact_dir is not None:
        required_ids.extend(
            [
                "artifact-required-binaries",
                "artifact-locales-json",
                "artifact-fonts-and-icons",
                "artifact-zero-residue",
                "post-package-zip-integrity",
            ]
        )

    if config.island_exe is not None:
        required_ids.extend(
            [
                "startup-state-a-zero-config",
                "startup-state-b-legacy-upgrade",
                "startup-state-c-corrupt-immutable",
            ]
        )
    if config.require_center:
        required_ids.extend(["center-lyrics-worker", "dual-process-named-pipe-sync"])
        required_ids.extend(f"center-page-{route}" for route in config.center_routes)
    if config.expect_center_gui:
        required_ids.extend(["uia-island-window-and-tree", "dual-process-persist-sync-restart-retention"])
        required_ids.extend(f"uia-center-page-{route}" for route in config.uia_center_routes)
    if win and config.island_exe is not None:
        required_ids.append("soak-resource-gate")
        if config.artifact_dir is not None:
            required_ids.extend(["ota-updater-negative-security", "ota-updater-inplace-upgrade"])
        required_ids.extend(spec.case_id for spec in legacy_runner.ALL_LEGACY_CASES)

    missing_required = [cid for cid in required_ids if cid not in present_ids]

    violations: list[str] = []
    if forbidden_skips:
        violations.append(f"检测到 {len(forbidden_skips)} 项禁止静默 SKIP：{'; '.join(forbidden_skips[:10])}")
    if missing_required:
        violations.append(f"缺少 {len(missing_required)} 项必检用例：{', '.join(missing_required[:12])}")

    if violations:
        return CaseResult(
            case_id="gate-fail-closed-audit",
            category="Fail-Closed 门禁审计",
            status="FAIL",
            duration_s=0.0,
            detail=" | ".join(violations),
        )
    return CaseResult(
        case_id="gate-fail-closed-audit",
        category="Fail-Closed 门禁审计",
        status="PASS",
        duration_s=0.0,
        detail=f"Fail-Closed 审计通过：零静默 SKIP，全部 {len(required_ids)} 项必检用例齐全",
    )


def run_full_e2e_suite(
    config: GateConfig,
    *,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    sleep_fn: Callable[[float], None] = time.sleep,
    uia_probe: uia_e2e.UiaProbeRunner | None = None,
    resource_sampler: ResourceSampler | None = None,
    legacy_executor: legacy_runner.CommandExecutor | None = None,
    dir_cleanup_fn: Callable[[Path], Any] = shutil.rmtree,
    clock_fn: Callable[[], float] = time.monotonic,
    is_windows: bool | None = None,
) -> SuiteReport:
    started = time.monotonic()
    env_info = {
        "平台": f"{platform.system()} {platform.release()} ({platform.machine()})",
        "Python": platform.python_version(),
        "执行时间 (UTC)": datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC"),
        "LyricIsland.exe": str(config.island_exe) if config.island_exe else "(未指定)",
        "LyricIsland.Center.exe": str(config.center_exe) if config.center_exe else "(未指定)",
        "产物目录": str(config.artifact_dir) if config.artifact_dir else "(未指定)",
    }

    results: list[CaseResult] = []

    def _run_work_dir_stages(work_root: Path) -> None:
        results.extend(run_three_state_startup_checks(config, work_root, launcher=launcher, sleep_fn=sleep_fn))
        results.extend(
            run_dual_process_checks(
                config,
                work_root,
                launcher=launcher,
                pipe_requester=pipe_requester,
                sleep_fn=sleep_fn,
            )
        )
        results.extend(
            run_windows_uia_gui_checks(
                config,
                work_root,
                launcher=launcher,
                uia_probe=uia_probe,
                is_windows=is_windows,
            )
        )
        if (
            (config.expect_center_gui or uia_probe is not None)
            and config.island_exe is not None
            and config.center_exe is not None
        ):
            results.append(
                run_dual_process_persist_sync_restart_check(
                    config,
                    work_root,
                    launcher=launcher,
                    pipe_requester=pipe_requester,
                    sleep_fn=sleep_fn,
                    uia_probe=uia_probe,
                    is_windows=is_windows,
                    require_settings_file=(launcher is default_process_launcher),
                )
            )
        results.extend(
            run_post_package_smoke_checks(
                config,
                work_root,
                launcher=launcher,
                pipe_requester=pipe_requester,
                sleep_fn=sleep_fn,
                is_windows=is_windows,
            )
        )
        results.extend(
            run_ota_upgrade_checks(
                config,
                work_root,
                launcher=launcher,
                pipe_requester=pipe_requester,
                sleep_fn=sleep_fn,
                is_windows=is_windows,
            )
        )
        results.extend(
            run_soak_resource_checks(
                config,
                work_root,
                launcher=launcher,
                pipe_requester=pipe_requester,
                resource_sampler=resource_sampler,
                sleep_fn=sleep_fn,
                clock_fn=clock_fn,
                is_windows=is_windows,
            )
        )
        results.extend(
            run_legacy_batch1_e2e_checks(
                config,
                work_root,
                legacy_executor=legacy_executor,
                is_windows=is_windows,
            )
        )

    if config.work_dir is not None:
        config.work_dir.mkdir(parents=True, exist_ok=True)
        _run_work_dir_stages(config.work_dir)
    else:
        work_root = Path(tempfile.mkdtemp(prefix="dotisle-full-e2e-"))
        try:
            _run_work_dir_stages(work_root)
        finally:
            _wait_for_dir_unlocked(work_root, timeout_s=3.0, sleep_fn=sleep_fn)
            rm_t0 = time.monotonic()
            rm_ok, rm_detail = verify_temp_dir_removable(
                work_root,
                timeout_s=3.0,
                sleep_fn=sleep_fn,
                rmtree_fn=dir_cleanup_fn,
            )
            results.append(
                CaseResult(
                    case_id="temp-dir-handle-leak-check",
                    category="资源与句柄释放校验",
                    status="PASS" if rm_ok else "FAIL",
                    duration_s=time.monotonic() - rm_t0,
                    detail=rm_detail,
                )
            )

    results.extend(run_artifact_integrity_checks(config))
    results.append(run_repo_zero_residue_check(config))
    results.append(enforce_fail_closed_gate(results, config, is_windows=is_windows))

    return SuiteReport(
        results=results,
        total_duration_s=time.monotonic() - started,
        environment=env_info,
    )


def render_markdown_summary(report: SuiteReport) -> str:
    verdict = "PASSED（全链路 E2E 校验通过）" if report.passed else "FAILED（存在失败用例）"
    lines: list[str] = [
        "## DotIsle 全链路实机 E2E 校验报告",
        "",
        f"- **总结论**: {verdict}",
        f"- **统计**: 通过 `{report.passed_count}` / 失败 `{report.failed_count}` / 跳过 `{report.skipped_count}` / 总计 `{len(report.results)}`",
        f"- **总耗时**: `{report.total_duration_s:.2f}s`",
        "",
        "### 执行环境",
        "",
    ]
    for k, v in report.environment.items():
        lines.append(f"- **{k}**: `{v}`")

    lines.extend(
        [
            "",
            "### 逐项用例矩阵",
            "",
            "| 用例编号 | 类别 | 状态 | 耗时 (s) | 实测详情 |",
            "| --- | --- | --- | ---: | --- |",
        ]
    )
    for item in report.results:
        safe_detail = item.detail.replace("|", "\\|").replace("\n", " ")
        lines.append(f"| `{item.case_id}` | {item.category} | {item.status} | {item.duration_s:.2f} | {safe_detail} |")

    return "\n".join(lines) + "\n"


def render_json_summary(report: SuiteReport) -> str:
    payload = {
        "passed": report.passed,
        "passed_count": report.passed_count,
        "failed_count": report.failed_count,
        "skipped_count": report.skipped_count,
        "total_count": len(report.results),
        "total_duration_s": round(report.total_duration_s, 3),
        "environment": dict(report.environment),
        "results": [
            {
                "case_id": item.case_id,
                "category": item.category,
                "status": item.status,
                "duration_s": round(item.duration_s, 3),
                "detail": item.detail,
            }
            for item in report.results
        ],
    }
    return json.dumps(payload, ensure_ascii=False, indent=2) + "\n"


def write_summary_files(
    markdown: str,
    *,
    summary_out: Path | None,
    github_step_summary: str | None,
    json_content: str | None = None,
    json_out: Path | None = None,
) -> None:
    if summary_out is not None:
        summary_out.parent.mkdir(parents=True, exist_ok=True)
        summary_out.write_text(markdown, encoding="utf-8")
    if json_out is not None and json_content is not None:
        json_out.parent.mkdir(parents=True, exist_ok=True)
        json_out.write_text(json_content, encoding="utf-8")
    if github_step_summary:
        step_path = Path(github_step_summary)
        step_path.parent.mkdir(parents=True, exist_ok=True)
        with step_path.open("a", encoding="utf-8") as fh:
            fh.write(markdown)
            if not markdown.endswith("\n"):
                fh.write("\n")


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 全链路最严格实机 E2E 校验套件")
    parser.add_argument("--island-exe", type=Path, default=None, help="LyricIsland.exe 路径")
    parser.add_argument("--center-exe", type=Path, default=None, help="LyricIsland.Center.exe 路径")
    parser.add_argument(
        "--require-center", action="store_true", help="强制要求 LyricIsland.Center.exe 存在并完成双进程联调"
    )
    parser.add_argument(
        "--expect-center-gui",
        action="store_true",
        help="强制要求 LyricIsland.Center.exe --page=<route> 持续驻留 GUI（MyGo 控制中心恢复合入后开启；默认允许垫片模式以 exit=0 正常退出）",
    )
    parser.add_argument("--artifact-dir", type=Path, default=None, help="打包/发布产物目录路径")
    parser.add_argument("--pipe", default=DEFAULT_PIPE_NAME, help=f"Named Pipe 名称（默认 {DEFAULT_PIPE_NAME}）")
    parser.add_argument(
        "--center-routes",
        default=",".join(DEFAULT_CENTER_ROUTES),
        help="控制中心 --page=<route> 逗号分隔路由列表",
    )
    parser.add_argument(
        "--uia-center-routes",
        default=",".join(uia_e2e.DEFAULT_UIA_CENTER_ROUTES),
        help="Windows UIA 真实 GUI 遍历的控制中心 --page=<route> 逗号分隔路由列表",
    )
    parser.add_argument(
        "--skip-uia-gui",
        action="store_true",
        help="显式跳过 Windows UIA 真实 GUI 交互遍历校验（默认在 Windows --expect-center-gui 下自动执行）",
    )
    parser.add_argument(
        "--skip-post-package-smoke",
        action="store_true",
        help="显式跳过最终发布包 ZIP 解压即跑真机冒烟",
    )
    parser.add_argument(
        "--skip-ota-upgrade",
        action="store_true",
        help="显式跳过 OTA 更新器自升级闭环与负向安全拦截校验",
    )
    parser.add_argument(
        "--skip-soak-metrics",
        action="store_true",
        help="显式跳过 30s Soak 稳态空闲 CPU% 与内存增长斜率硬门禁",
    )
    parser.add_argument(
        "--skip-legacy-e2e",
        action="store_true",
        help="显式跳过 Batch 1（10 支历史实机 E2E/Benchmark 脚本）硬门禁（注意：全链路 Fail-Closed 审计下跳过将阻断门禁）",
    )
    parser.add_argument(
        "--legacy-e2e-evidence-dir",
        type=Path,
        default=None,
        help="Batch 1 历史实机 E2E 完整日志落盘根目录（默认写入 --summary-out 同级目录或临时工作目录的 legacy-e2e/）",
    )
    parser.add_argument(
        "--soak-seconds",
        type=float,
        default=DEFAULT_SOAK_SECONDS,
        help=f"30s Soak 资源采样持续时长（默认 {DEFAULT_SOAK_SECONDS}s）",
    )
    parser.add_argument(
        "--soak-sample-interval-seconds",
        type=float,
        default=DEFAULT_SOAK_SAMPLE_INTERVAL_S,
        help=f"Soak 采样间隔秒数（默认 {DEFAULT_SOAK_SAMPLE_INTERVAL_S}s）",
    )
    parser.add_argument(
        "--soak-warmup-seconds",
        type=float,
        default=DEFAULT_SOAK_WARMUP_S,
        help=f"Soak 剔除的冷启动预热期秒数（默认 {DEFAULT_SOAK_WARMUP_S}s）",
    )
    parser.add_argument(
        "--soak-max-avg-cpu-pct",
        type=float,
        default=DEFAULT_SOAK_MAX_AVG_CPU_PCT,
        help=f"Soak 稳态空闲平均 CPU% 硬门槛（默认 {DEFAULT_SOAK_MAX_AVG_CPU_PCT}%）",
    )
    parser.add_argument(
        "--soak-max-mem-slope-mb-per-min",
        type=float,
        default=DEFAULT_SOAK_MAX_MEM_SLOPE_MB_PER_MIN,
        help=f"Soak 稳态内存线性回归增长斜率硬门槛（默认 {DEFAULT_SOAK_MAX_MEM_SLOPE_MB_PER_MIN} MB/min）",
    )
    parser.add_argument(
        "--soak-max-mem-delta-mb",
        type=float,
        default=DEFAULT_SOAK_MAX_MEM_DELTA_MB,
        help=f"Soak 稳态内存净增长硬门槛（默认 {DEFAULT_SOAK_MAX_MEM_DELTA_MB} MB）",
    )
    parser.add_argument("--startup-hold-seconds", type=float, default=2.5, help="进程启动后存活观察秒数")
    parser.add_argument("--shutdown-timeout-seconds", type=float, default=6.0, help="优雅退出超时秒数")
    parser.add_argument("--pipe-timeout-seconds", type=float, default=8.0, help="Named Pipe 探测超时秒数")
    parser.add_argument(
        "--check-repo-zero-residue",
        action="store_true",
        help="扫描仓库源码/构建/CI 是否残留 Cpp/control-center、DotIsle.Center.Native 或 yoga（默认关闭）",
    )
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT, help="仓库根目录")
    parser.add_argument("--summary-out", type=Path, default=None, help="输出 Markdown 详细报告路径")
    parser.add_argument("--json-out", type=Path, default=None, help="输出汇总 JSON 报告路径")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)
    routes = tuple(r.strip() for r in args.center_routes.split(",") if r.strip()) or DEFAULT_CENTER_ROUTES
    uia_routes = (
        tuple(r.strip() for r in args.uia_center_routes.split(",") if r.strip()) or uia_e2e.DEFAULT_UIA_CENTER_ROUTES
    )

    config = GateConfig(
        island_exe=args.island_exe,
        center_exe=args.center_exe,
        require_center=args.require_center,
        expect_center_gui=args.expect_center_gui,
        artifact_dir=args.artifact_dir,
        pipe_name=args.pipe,
        center_routes=routes,
        uia_center_routes=uia_routes,
        skip_uia_gui=args.skip_uia_gui,
        skip_post_package_smoke=args.skip_post_package_smoke,
        skip_ota_upgrade=args.skip_ota_upgrade,
        skip_soak_metrics=args.skip_soak_metrics,
        skip_legacy_e2e=args.skip_legacy_e2e,
        legacy_e2e_evidence_dir=args.legacy_e2e_evidence_dir,
        soak_seconds=args.soak_seconds,
        soak_sample_interval_s=args.soak_sample_interval_seconds,
        soak_warmup_s=args.soak_warmup_seconds,
        soak_max_avg_cpu_pct=args.soak_max_avg_cpu_pct,
        soak_max_mem_slope_mb_per_min=args.soak_max_mem_slope_mb_per_min,
        soak_max_mem_delta_mb=args.soak_max_mem_delta_mb,
        startup_hold_s=args.startup_hold_seconds,
        shutdown_timeout_s=args.shutdown_timeout_seconds,
        pipe_timeout_s=args.pipe_timeout_seconds,
        check_repo_zero_residue=args.check_repo_zero_residue,
        repo_root=args.repo_root,
        summary_out=args.summary_out,
        json_out=args.json_out,
    )

    report = run_full_e2e_suite(config)
    markdown = render_markdown_summary(report)
    json_summary = render_json_summary(report) if config.json_out is not None else None
    sys.stdout.write(markdown)
    write_summary_files(
        markdown,
        summary_out=config.summary_out,
        github_step_summary=os.environ.get("GITHUB_STEP_SUMMARY"),
        json_content=json_summary,
        json_out=config.json_out,
    )
    if not report.passed:
        for item in report.results:
            if item.status == "FAIL":
                safe_detail = (item.detail or "failed").replace("\r", " ").replace("\n", " ")[:220]
                sys.stdout.write(f"::error title={item.case_id}::{safe_detail}\n")
        sys.stdout.flush()
    return 0 if report.passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
