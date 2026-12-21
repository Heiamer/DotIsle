#!/usr/bin/env python3
"""DotIsle 真实编译产物进程级 E2E + 三态启动 + 打包产物完整性校验自动化测试脚本。

本脚本面向 Windows Release 真实编译产物（LyricIsland.exe）执行 6 大严格质量门禁，
同时在模块结构与纯逻辑层保持 Linux / Windows 双平台可导入与可单元测试：

1. 阶段 1：打包产物与运行目录完整性校验（核心二进制、字体/资源、crystal.hlsl SHA-256、
   旧版控制中心残留排查、`LyricIsland.exe --module-check`）；
2. 阶段 2：三态启动实机测试 —— 状态 A：全新零配置冷启动（进程存活、Named Pipe `state`
   安全默认值、Win32 顶层窗口枚举/消息循环响应/无全屏遮罩/开屏浮层鼠标穿透、优雅退出）；
3. 阶段 3：三态启动实机测试 —— 状态 B：旧配置升级兼容启动（旧字段保留、热更新落盘回读）；
4. 阶段 4：三态启动实机测试 —— 状态 C：畸形/损坏 `settings.json` 容错启动（不崩溃、
   修改配置命令后磁盘原文件逐字节 100% 不被破坏或覆盖）；
5. 阶段 5：真实跨进程 Named Pipe 全链路业务回归（配置读写、待办、计时器、快速提醒、
   应用规则、桌面微件、音效选择与应答型命令）；
6. 阶段 6：结构化长篇中文测试报告生成（Markdown + JSON）与零僵尸进程清理。

用法示例：
    python tests/qa_process_e2e.py \\
        --exe publish/DotIsle/LyricIsland.exe \\
        --build-dir publish/DotIsle \\
        --report-md validation/qa-process-e2e-report.md \\
        --report-json validation/qa-process-e2e-report.json \\
        --timeout 30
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
import uuid
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Callable, Sequence

try:
    from _harness import pipe_request, write_consent
except ImportError:  # pragma: no cover - imported via package path tests.qa_process_e2e
    from tests._harness import pipe_request, write_consent

# 默认锁定的 crystal.hlsl SHA-256（与 build/e2e_cpp_release.py 保持同步）
DEFAULT_CRYSTAL_HLSL_SHA256 = "2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3"

# 阶段 1 必需 C++ 核心运行产物（兼容仅编译 C++ install 目录的实机运行）
REQUIRED_CORE_FILES: tuple[str, ...] = (
    "LyricIsland.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
)

# Go 控制中心 / 在线歌词工作进程二进制名称
CENTER_BINARY_NAME: str = "LyricIsland.Center.exe"

# main 当前 5 个正式交付二进制清单
OFFICIAL_RELEASE_BINARIES: tuple[str, ...] = (
    "LyricIsland.exe",
    CENTER_BINARY_NAME,
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
)

# 禁止意外残留的已废弃旧版控制中心或遗留调试产物（小写比较）
_DEPRECATED_NATIVE_CENTER_EXE: str = ".".join(("dotisle", "center", "native", "exe"))
LEGACY_CONTROL_CENTER_FILES: tuple[str, ...] = (
    _DEPRECATED_NATIVE_CENTER_EXE,
    "dotisle.controlcenter.exe",
    "yoga.dll",
    "yogacore.dll",
    "island_poc.exe",
)

# 允许的字体扩展名
FONT_EXTENSIONS: frozenset[str] = frozenset({".ttf", ".otf"})

# 阶段 4 损坏 settings.json 原始字节（必须 100% 保持原样）
CORRUPT_SETTINGS_BYTES: bytes = b"{ broken json"

# Win32 常量
WM_NULL = 0x0000
WM_CLOSE = 0x0010
SMTO_ABORTIFHUNG = 0x0002
GWL_EXSTYLE = -20
WS_EX_TRANSPARENT = 0x00000020
SM_CXSCREEN = 0
SM_CYSCREEN = 1
CREATE_NO_WINDOW = 0x08000000


@dataclass
class CheckResult:
    """单项断言/用例执行结果。"""

    stage: str
    name: str
    passed: bool
    duration_ms: float = 0.0
    detail: str = ""
    skipped: bool = False


@dataclass
class WindowInfo:
    """Win32 顶层窗口枚举信息。"""

    hwnd: int
    pid: int
    class_name: str
    title: str
    visible: bool
    left: int
    top: int
    right: int
    bottom: int
    ex_style: int
    responsive: bool

    @property
    def width(self) -> int:
        return max(0, self.right - self.left)

    @property
    def height(self) -> int:
        return max(0, self.bottom - self.top)

    def to_dict(self) -> dict[str, Any]:
        data = asdict(self)
        data["width"] = self.width
        data["height"] = self.height
        data["ex_style_hex"] = f"0x{self.ex_style:08X}"
        data["is_transparent"] = bool(self.ex_style & WS_EX_TRANSPARENT)
        return data


@dataclass
class ProcessDiagnostics:
    """子进程诊断信息（退出码与 stdout/stderr 片段）。"""

    stage: str
    pid: int | None = None
    pipe_name: str = ""
    data_dir: str = ""
    returncode: int | None = None
    stdout_tail: str = ""
    stderr_tail: str = ""


@dataclass
class StageReport:
    """单个门禁阶段汇总。"""

    stage_id: str
    title: str
    passed: bool = True
    duration_ms: float = 0.0
    checks: list[CheckResult] = field(default_factory=list)
    windows: list[dict[str, Any]] = field(default_factory=list)
    diagnostics: list[dict[str, Any]] = field(default_factory=list)
    metadata: dict[str, Any] = field(default_factory=dict)

    def add_check(
        self,
        name: str,
        passed: bool,
        detail: str = "",
        *,
        duration_ms: float = 0.0,
        skipped: bool = False,
    ) -> CheckResult:
        item = CheckResult(
            stage=self.stage_id,
            name=name,
            passed=passed,
            duration_ms=round(duration_ms, 2),
            detail=detail,
            skipped=skipped,
        )
        self.checks.append(item)
        if not passed and not skipped:
            self.passed = False
        return item


class PipeClient:
    """换行分隔 JSON 的 Windows Named Pipe 客户端（复用 tests/_harness.pipe_request）。"""

    def __init__(self, pipe_name: str, *, connect_timeout: float = 10.0) -> None:
        self.pipe_name = pipe_name
        self.path = pipe_name if pipe_name.startswith("\\\\.\\pipe\\") else "\\\\.\\pipe\\" + pipe_name
        self.connect_timeout = connect_timeout

    def request(
        self,
        command: str,
        value: Any = None,
        *,
        timeout_s: float = 8.0,
        allow_closed: bool = False,
    ) -> Any:
        return pipe_request(
            self.path,
            command,
            value,
            timeout=timeout_s,
            connect_timeout=self.connect_timeout,
            ensure_ascii=False,
            allow_closed=allow_closed,
            connect_error=lambda: ConnectionError(f"无法连接命名管道 {self.path}"),
        )


def sha256_file(path: Path) -> str:
    """计算文件 SHA-256（大写十六进制）。"""
    digest = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest().upper()


def load_locked_crystal_sha256(repo_root: Path) -> str:
    """从 build/e2e_cpp_release.py 读取锁定的 CRYSTAL_HLSL_SHA256，缺失时回退默认常量。"""
    script = repo_root / "build" / "e2e_cpp_release.py"
    if script.is_file():
        text = script.read_text(encoding="utf-8", errors="replace")
        match = re.search(r'CRYSTAL_HLSL_SHA256\s*=\s*["\']([0-9a-fA-F]{64})["\']', text)
        if match:
            return match.group(1).upper()
    return DEFAULT_CRYSTAL_HLSL_SHA256


def resolve_repo_root(explicit_repo: str | Path | None = None) -> Path | None:
    """解析仓库根目录（优先显式参数，其次从脚本位置自动探测）。"""
    if explicit_repo:
        candidate = Path(explicit_repo).resolve()
        return candidate if candidate.is_dir() else None
    script_repo = Path(__file__).resolve().parents[1]
    if (script_repo / "Cpp" / "island-core" / "shaders" / "crystal.hlsl").is_file():
        return script_repo
    cwd = Path.cwd().resolve()
    if (cwd / "Cpp" / "island-core" / "shaders" / "crystal.hlsl").is_file():
        return cwd
    return None


def resolve_paths(exe: str | None, build_dir: str | None) -> tuple[Path, Path]:
    """根据 --exe 和 --build-dir 解析出 (exe_path, build_dir_path)。"""
    if exe and build_dir:
        exe_path = Path(exe).resolve()
        dir_path = Path(build_dir).resolve()
        return exe_path, dir_path
    if exe:
        exe_path = Path(exe).resolve()
        return exe_path, exe_path.parent
    if build_dir:
        dir_path = Path(build_dir).resolve()
        return dir_path / "LyricIsland.exe", dir_path
    raise ValueError("必须至少指定 --exe 或 --build-dir 之一")


def _read_tail(path: Path | None, max_chars: int = 2000) -> str:
    if path is None or not path.is_file():
        return ""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
        return text[-max_chars:]
    except OSError:
        return ""


def _post_wm_close_to_pid(pid: int) -> int:
    """在 Windows 上向指定 PID 的所有顶层窗口投递 WM_CLOSE，返回投递窗口数量。"""
    if os.name != "nt":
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
    data_dir: Path,
    *,
    timeout_s: float = 3.0,
    sleep_fn: Callable[[float], None] = time.sleep,
    rmtree_fn: Callable[[Path], Any] = shutil.rmtree,
) -> tuple[bool, str]:
    """进程退出后尝试彻底删除临时数据目录，若存在残留文件句柄锁则直接判 FAIL。"""
    if not data_dir.exists():
        return True, f"临时数据目录已清理: {data_dir}"
    deadline = time.monotonic() + max(0.0, timeout_s)
    last_err: Exception | None = None
    while True:
        try:
            rmtree_fn(data_dir)
            if not data_dir.exists():
                return True, f"临时数据目录已干净删除，无文件句柄泄漏: {data_dir}"
            last_err = OSError(f"删除后目录仍存在: {data_dir}")
        except (PermissionError, OSError) as exc:
            last_err = exc
        if time.monotonic() >= deadline:
            return (
                False,
                f"进程退出后临时数据目录无法删除（疑似文件句柄泄漏或锁未释放）: {data_dir} ({last_err})",
            )
        sleep_fn(0.05)


class ManagedProcess:
    """带可靠清理保障的子进程句柄，确保优先优雅退出、捕获退出崩溃且绝不遗留僵尸进程。"""

    def __init__(
        self,
        proc: subprocess.Popen[Any],
        *,
        stage: str,
        pipe_name: str,
        data_dir: Path,
        stdout_path: Path,
        stderr_path: Path,
        stdout_fh: Any,
        stderr_fh: Any,
    ) -> None:
        self.proc = proc
        self.stage = stage
        self.pipe_name = pipe_name
        self.data_dir = data_dir
        self.stdout_path = stdout_path
        self.stderr_path = stderr_path
        self._stdout_fh = stdout_fh
        self._stderr_fh = stderr_fh
        self._closed = False

    @property
    def pid(self) -> int:
        return self.proc.pid

    def poll(self) -> int | None:
        return self.proc.poll()

    def wait(self, timeout: float) -> int:
        return self.proc.wait(timeout=timeout)

    def terminate_and_cleanup(
        self,
        grace_timeout: float = 3.0,
        *,
        pipe_client: PipeClient | None = None,
        wm_close_fn: Callable[[int], int] | None = None,
    ) -> tuple[bool, int | None, str]:
        """优先尝试优雅退出（Named Pipe exit / Win32 WM_CLOSE）并检查退出码，超时再 terminate/kill，最后关闭句柄。"""
        stopped_cleanly = True
        exit_code = self.proc.poll()
        detail = "进程在清理前已退出"
        try:
            if exit_code is None:
                graceful_sent = False
                if pipe_client is not None:
                    try:
                        pipe_client.request("exit", timeout_s=min(2.0, grace_timeout), allow_closed=True)
                        graceful_sent = True
                    except Exception:
                        pass
                if not graceful_sent:
                    closer = _post_wm_close_to_pid if wm_close_fn is None else wm_close_fn
                    try:
                        graceful_sent = closer(self.proc.pid) > 0
                    except Exception:
                        graceful_sent = False

                if graceful_sent:
                    try:
                        exit_code = self.proc.wait(timeout=grace_timeout)
                        if exit_code == 0:
                            detail = "优雅退出完成 (exit=0)"
                        else:
                            stopped_cleanly = False
                            detail = f"优雅退出捕获到非零/崩溃退出码 (exit={exit_code})"
                    except subprocess.TimeoutExpired:
                        exit_code = None

                if exit_code is None and self.proc.poll() is None:
                    stopped_cleanly = False
                    self.proc.terminate()
                    try:
                        exit_code = self.proc.wait(timeout=grace_timeout)
                        detail = f"优雅退出超时，回退 terminate 后退出 (exit={exit_code})"
                    except subprocess.TimeoutExpired:
                        self.proc.kill()
                        try:
                            exit_code = self.proc.wait(timeout=3.0)
                        except subprocess.TimeoutExpired:
                            exit_code = self.proc.poll()
                        detail = f"terminate 超时，已强制 kill (exit={exit_code})"
            elif exit_code != 0:
                stopped_cleanly = False
                detail = f"进程退出码非零/疑似崩溃 (exit={exit_code})"
        finally:
            if not self._closed:
                for fh in (self._stdout_fh, self._stderr_fh):
                    try:
                        fh.flush()
                        fh.close()
                    except OSError:
                        pass
                self._closed = True
        return stopped_cleanly, exit_code, detail

    def diagnostics(self) -> ProcessDiagnostics:
        for fh in (self._stdout_fh, self._stderr_fh):
            try:
                if not fh.closed:
                    fh.flush()
            except OSError:
                pass
        return ProcessDiagnostics(
            stage=self.stage,
            pid=self.proc.pid,
            pipe_name=self.pipe_name,
            data_dir=str(self.data_dir),
            returncode=self.proc.poll(),
            stdout_tail=_read_tail(self.stdout_path),
            stderr_tail=_read_tail(self.stderr_path),
        )


def launch_island_process(
    exe_path: Path,
    *,
    stage: str,
    data_dir: Path,
    pipe_name: str,
    log_dir: Path,
    extra_args: Sequence[str] = (),
    extra_env: dict[str, str] | None = None,
) -> ManagedProcess:
    """以完全隔离的临时目录与命名管道拉起真实 LyricIsland.exe 进程。"""
    data_dir.mkdir(parents=True, exist_ok=True)
    log_dir.mkdir(parents=True, exist_ok=True)

    # 写入最小化本机协议同意记录（consent.json），避免无头自动化环境被模态免责声明弹窗阻塞；
    # settings.json 本身严格保持由各阶段按场景决定（状态 A 不创建 settings.json）。
    write_consent(data_dir, minimal=True)

    env = dict(os.environ)
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["DOTISLE_TEST_STORE"] = "1"
    if extra_env:
        env.update(extra_env)

    stdout_path = log_dir / f"{stage}_stdout.log"
    stderr_path = log_dir / f"{stage}_stderr.log"
    stdout_fh = stdout_path.open("w", encoding="utf-8", errors="replace")
    stderr_fh = stderr_path.open("w", encoding="utf-8", errors="replace")

    cmd = [str(exe_path), "--data-dir", str(data_dir), *extra_args]
    popen_kwargs: dict[str, Any] = {
        "cwd": str(exe_path.parent),
        "env": env,
        "stdout": stdout_fh,
        "stderr": stderr_fh,
    }
    if os.name == "nt":
        popen_kwargs["creationflags"] = CREATE_NO_WINDOW

    try:
        proc = subprocess.Popen(cmd, **popen_kwargs)
    except Exception:
        stdout_fh.close()
        stderr_fh.close()
        raise

    return ManagedProcess(
        proc,
        stage=stage,
        pipe_name=pipe_name,
        data_dir=data_dir,
        stdout_path=stdout_path,
        stderr_path=stderr_path,
        stdout_fh=stdout_fh,
        stderr_fh=stderr_fh,
    )


def enumerate_process_windows(pid: int) -> tuple[list[WindowInfo], int, int]:
    """使用 ctypes.windll.user32 枚举指定 pid 拥有的所有顶层 Win32 窗口并返回主屏分辨率。"""
    if os.name != "nt":
        return [], 1920, 1080

    from ctypes import wintypes

    user32 = ctypes.windll.user32
    enum_proc_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    user32.GetSystemMetrics.argtypes = [ctypes.c_int]
    user32.GetSystemMetrics.restype = ctypes.c_int
    user32.EnumWindows.argtypes = [enum_proc_type, wintypes.LPARAM]
    user32.EnumWindows.restype = wintypes.BOOL
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetClassNameW.restype = ctypes.c_int
    user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetWindowTextW.restype = ctypes.c_int
    user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.GetWindowRect.restype = wintypes.BOOL
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.IsWindowVisible.restype = wintypes.BOOL
    user32.GetWindowLongW.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.GetWindowLongW.restype = wintypes.LONG
    user32.SendMessageTimeoutW.argtypes = [
        wintypes.HWND,
        wintypes.UINT,
        wintypes.WPARAM,
        wintypes.LPARAM,
        wintypes.UINT,
        wintypes.UINT,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    user32.SendMessageTimeoutW.restype = ctypes.c_ssize_t

    screen_w = int(user32.GetSystemMetrics(SM_CXSCREEN)) or 1920
    screen_h = int(user32.GetSystemMetrics(SM_CYSCREEN)) or 1080

    windows: list[WindowInfo] = []

    def _callback(hwnd: int, _lparam: int) -> bool:
        win_pid = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(win_pid))
        if int(win_pid.value) != pid:
            return True

        class_buf = ctypes.create_unicode_buffer(256)
        user32.GetClassNameW(hwnd, class_buf, 256)
        title_buf = ctypes.create_unicode_buffer(256)
        user32.GetWindowTextW(hwnd, title_buf, 256)

        rect = wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        visible = bool(user32.IsWindowVisible(hwnd))
        ex_style = int(user32.GetWindowLongW(hwnd, GWL_EXSTYLE))

        result_ptr = ctypes.c_size_t(0)
        send_ok = bool(
            user32.SendMessageTimeoutW(
                hwnd,
                WM_NULL,
                0,
                0,
                SMTO_ABORTIFHUNG,
                2000,
                ctypes.byref(result_ptr),
            )
        )

        windows.append(
            WindowInfo(
                hwnd=int(hwnd),
                pid=pid,
                class_name=class_buf.value,
                title=title_buf.value,
                visible=visible,
                left=int(rect.left),
                top=int(rect.top),
                right=int(rect.right),
                bottom=int(rect.bottom),
                ex_style=ex_style,
                responsive=send_ok,
            )
        )
        return True

    callback = enum_proc_type(_callback)
    user32.EnumWindows(callback, 0)
    return windows, screen_w, screen_h


def evaluate_process_windows(
    windows: Sequence[WindowInfo],
    screen_width: int,
    screen_height: int,
) -> list[tuple[str, bool, str]]:
    """纯逻辑校验 Win32 顶层窗口合规性（便于跨平台单元测试）。"""
    results: list[tuple[str, bool, str]] = []
    safe_w = max(1, screen_width)
    safe_h = max(1, screen_height)

    # 1. 至少存在真实顶层 Win32 窗口
    results.append(
        (
            "Win32 顶层窗口存在性",
            len(windows) > 0,
            f"枚举到 {len(windows)} 个顶层窗口（主屏 {safe_w}x{safe_h}）",
        )
    )

    # 2. 消息循环响应（SendMessageTimeoutW WM_NULL）
    responsive_count = sum(1 for w in windows if w.responsive)
    unresponsive = [w for w in windows if w.visible and not w.responsive]
    msg_ok = len(windows) > 0 and responsive_count > 0 and not unresponsive
    results.append(
        (
            "Win32 消息循环响应 (WM_NULL)",
            msg_ok,
            f"响应窗口 {responsive_count}/{len(windows)}，无响应可见窗口={len(unresponsive)}",
        )
    )

    # 3. 所有可见顶层窗口绝不得出现全屏遮罩（宽高不得同时 >= 主屏分辨率 90%）
    fullscreen_offenders: list[str] = []
    for w in windows:
        if not w.visible:
            continue
        if w.width >= safe_w * 0.9 and w.height >= safe_h * 0.9:
            fullscreen_offenders.append(f"{w.class_name or '<unnamed>'}({w.width}x{w.height})")
    results.append(
        (
            "禁止全屏遮罩窗口 (<90% 主屏)",
            len(fullscreen_offenders) == 0,
            "未发现全屏遮罩窗口"
            if not fullscreen_offenders
            else f"发现疑似全屏遮罩: {', '.join(fullscreen_offenders)}",
        )
    )

    # 4. 若存在 StartupSignature 开屏浮层窗口，断言尺寸紧凑且具备 WS_EX_TRANSPARENT
    signature_windows = [w for w in windows if "StartupSignature" in w.class_name]
    if signature_windows:
        bad_sig: list[str] = []
        for w in signature_windows:
            compact = w.width < safe_w * 0.9 and w.height < safe_h * 0.9
            transparent = bool(w.ex_style & WS_EX_TRANSPARENT)
            if not compact or not transparent:
                bad_sig.append(
                    f"{w.class_name}({w.width}x{w.height}, ex_style=0x{w.ex_style:08X}, "
                    f"compact={compact}, transparent={transparent})"
                )
        results.append(
            (
                "StartupSignature 开屏浮层紧凑且鼠标穿透",
                len(bad_sig) == 0,
                f"检测到 {len(signature_windows)} 个开屏浮层窗口且均合规"
                if not bad_sig
                else f"开屏浮层不合规: {', '.join(bad_sig)}",
            )
        )
    else:
        results.append(
            (
                "StartupSignature 开屏浮层检查",
                True,
                "当前时刻未枚举到活跃 StartupSignature 浮层（已结束或未启用）",
            )
        )

    return results


def _wait_for_state(
    client: PipeClient,
    proc: ManagedProcess,
    *,
    timeout_s: float,
) -> dict[str, Any]:
    """轮询 Named Pipe 直到拿到合法 state 快照，或进程提前崩溃/超时。"""
    deadline = time.monotonic() + timeout_s
    last_err: Exception | None = None
    while time.monotonic() < deadline:
        code = proc.poll()
        if code is not None:
            raise RuntimeError(f"LyricIsland.exe 提前退出，退出码={code}")
        try:
            reply = client.request("state", timeout_s=min(5.0, max(1.0, deadline - time.monotonic())))
            if isinstance(reply, dict) and reply.get("success") is True:
                return reply
            last_err = RuntimeError(f"state 响应异常: {str(reply)[:200]}")
        except Exception as exc:
            last_err = exc
        time.sleep(0.2)
    raise TimeoutError(f"在 {timeout_s:.1f}s 内未能通过命名管道获取合法 state: {last_err}")


def _graceful_exit(client: PipeClient, proc: ManagedProcess, *, timeout_s: float = 5.0) -> tuple[bool, str]:
    """发送 exit IPC 命令并断言进程在 timeout_s 秒内优雅退出（退出码 0）。"""
    try:
        client.request("exit", timeout_s=min(3.0, timeout_s), allow_closed=True)
    except Exception as exc:
        # 若进程收到 exit 后立即关闭管道导致 BrokenPipe，允许继续等待退出码
        if proc.poll() is None:
            return False, f"发送 exit 失败且进程仍在运行: {exc}"
    try:
        code = proc.wait(timeout=timeout_s)
    except subprocess.TimeoutExpired:
        return False, f"发送 exit 后超过 {timeout_s:.1f}s 仍未退出"
    if code != 0:
        return False, f"优雅退出返回非零退出码: {code}"
    return True, f"进程在 {timeout_s:.1f}s 内优雅退出 (exit=0)"


def stage_1_artifact_integrity(
    exe_path: Path,
    build_dir: Path,
    *,
    repo_root: Path | None = None,
    allow_legacy_cc: bool = False,
    require_center: bool = False,
    timeout_s: float = 30.0,
    run_module_check: Callable[[Path, Path, float], subprocess.CompletedProcess[str]] | None = None,
) -> StageReport:
    """阶段 1：打包产物与运行目录完整性校验。"""
    t0 = time.monotonic()
    report = StageReport(stage_id="stage_1", title="阶段 1：打包产物与运行目录完整性校验")
    report.metadata["exe_path"] = str(exe_path)
    report.metadata["build_dir"] = str(build_dir)
    report.metadata["require_center"] = require_center

    # 1.1 运行目录存在性
    if not build_dir.is_dir():
        report.add_check("运行目录存在性", False, f"目录不存在: {build_dir}")
        report.duration_ms = round((time.monotonic() - t0) * 1000, 2)
        return report
    report.add_check("运行目录存在性", True, str(build_dir))

    # 1.2 核心二进制产物校验（4 项 C++ 核心产物必检；开启 --require-center 时强制校验全部 5 项正式产物）
    expected_binaries = OFFICIAL_RELEASE_BINARIES if require_center else REQUIRED_CORE_FILES
    missing_core: list[str] = []
    empty_core: list[str] = []
    binary_sizes: dict[str, int] = {}
    for name in expected_binaries:
        target = build_dir / name
        if not target.is_file():
            missing_core.append(name)
        else:
            size = target.stat().st_size
            binary_sizes[name] = size
            if size <= 0:
                empty_core.append(name)
    if not require_center:
        center_target = build_dir / CENTER_BINARY_NAME
        if center_target.is_file():
            center_size = center_target.stat().st_size
            binary_sizes[CENTER_BINARY_NAME] = center_size
            if center_size <= 0:
                empty_core.append(CENTER_BINARY_NAME)
    report.metadata["core_binary_sizes"] = binary_sizes
    core_ok = not missing_core and not empty_core
    if core_ok:
        found_count = len(binary_sizes)
        suffix = (
            "" if CENTER_BINARY_NAME in binary_sizes else f"（未开启 --require-center，可选跳过 {CENTER_BINARY_NAME}）"
        )
        core_detail = (
            f"{found_count} 项正式产物齐全且非空: {', '.join(f'{k}({v}B)' for k, v in binary_sizes.items())}{suffix}"
        )
    else:
        core_detail = f"缺失={missing_core or '无'}, 空文件={empty_core or '无'}"
    report.add_check("核心运行产物清单校验", core_ok, core_detail)

    # 1.3 Assets/Fonts 字体目录校验（至少包含 .ttf / .otf）
    fonts_dir = build_dir / "Assets" / "Fonts"
    font_files = (
        sorted(p.name for p in fonts_dir.rglob("*") if p.is_file() and p.suffix.lower() in FONT_EXTENSIONS)
        if fonts_dir.is_dir()
        else []
    )
    report.add_check(
        "Assets/Fonts 字体资源校验",
        fonts_dir.is_dir() and len(font_files) > 0,
        f"找到 {len(font_files)} 个字体文件: {', '.join(font_files[:6])}"
        if font_files
        else f"缺少 Assets/Fonts 或无 .ttf/.otf 字体: {fonts_dir}",
    )

    # 1.4 Assets/DemoCover.png 与 Locales/（必需产物，缺失直接 fail-closed，严禁静默 SKIP）
    demo_cover = build_dir / "Assets" / "DemoCover.png"
    if demo_cover.exists():
        cover_ok = demo_cover.is_file() and demo_cover.stat().st_size > 0
        report.add_check(
            "Assets/DemoCover.png 资源校验",
            cover_ok,
            f"大小 {demo_cover.stat().st_size}B" if cover_ok else "DemoCover.png 为空或非文件",
        )
    else:
        report.add_check(
            "Assets/DemoCover.png 资源校验",
            False,
            f"缺少必需资源文件 Assets/DemoCover.png（禁止静默跳过）: {demo_cover}",
        )

    locales_candidates = [build_dir / "Locales", build_dir / "Assets" / "Locales"]
    found_locales_dir = next((d for d in locales_candidates if d.is_dir()), None)
    if found_locales_dir is not None:
        locale_json_files = sorted(p.name for p in found_locales_dir.glob("*.json") if p.is_file())
        report.add_check(
            "Locales 语言包目录校验",
            len(locale_json_files) > 0,
            f"{found_locales_dir.relative_to(build_dir)} 包含 {len(locale_json_files)} 个语言包: "
            f"{', '.join(locale_json_files[:6])}",
        )
    else:
        report.add_check(
            "Locales 语言包目录校验",
            False,
            f"缺少必需语言包目录 Locales/ 或 Assets/Locales/（禁止静默跳过）: {build_dir}",
        )

    # 1.5 crystal.hlsl 锁定 SHA-256 校验（若在仓库根目录运行）
    if repo_root is not None:
        shader_path = repo_root / "Cpp" / "island-core" / "shaders" / "crystal.hlsl"
        expected_sha = load_locked_crystal_sha256(repo_root)
        if not shader_path.is_file():
            report.add_check("crystal.hlsl 锁定 SHA-256 校验", False, f"着色器文件不存在: {shader_path}")
        else:
            actual_sha = sha256_file(shader_path)
            report.metadata["crystal_hlsl_sha256"] = actual_sha
            report.metadata["crystal_hlsl_expected_sha256"] = expected_sha
            sha_ok = actual_sha == expected_sha
            report.add_check(
                "crystal.hlsl 锁定 SHA-256 校验",
                sha_ok,
                f"SHA-256 匹配 ({actual_sha})"
                if sha_ok
                else f"SHA-256 不一致: 实际 {actual_sha} != 锁定 {expected_sha}",
            )
    else:
        report.add_check(
            "crystal.hlsl 锁定 SHA-256 校验",
            True,
            "未检测到源码仓库根目录，跳过 crystal.hlsl 源码校验",
            skipped=True,
        )

    # 1.6 检查已废弃旧版控制中心或遗留调试残留文件
    present_legacy = sorted(
        p.name for p in build_dir.iterdir() if p.is_file() and p.name.lower() in LEGACY_CONTROL_CENTER_FILES
    )
    if allow_legacy_cc:
        report.add_check(
            "旧版控制中心残留排查",
            True,
            f"已启用 --allow-legacy-cc（发现: {', '.join(present_legacy) if present_legacy else '无'}）",
        )
    else:
        report.add_check(
            "旧版控制中心残留排查",
            len(present_legacy) == 0,
            "无已废弃旧版控制中心或调试残留文件"
            if not present_legacy
            else f"检测到意外残留旧版文件: {', '.join(present_legacy)}（如尚未移除可使用 --allow-legacy-cc）",
        )

    # 1.7 运行 LyricIsland.exe --module-check
    if not exe_path.is_file():
        report.add_check("LyricIsland.exe --module-check", False, f"可执行文件不存在: {exe_path}")
    else:
        mc_t0 = time.monotonic()
        try:
            if run_module_check is not None:
                proc = run_module_check(exe_path, build_dir, min(timeout_s, 20.0))
            else:
                proc = subprocess.run(
                    [str(exe_path), "--module-check"],
                    cwd=str(build_dir),
                    capture_output=True,
                    text=True,
                    timeout=min(timeout_s, 20.0),
                )
            mc_ms = (time.monotonic() - mc_t0) * 1000
            combined = "\n".join(part for part in ((proc.stdout or "").strip(), (proc.stderr or "").strip()) if part)
            lower_combined = combined.lower()
            has_error_marker = any(tok in lower_combined for tok in ("error", "fail", "fatal", "不兼容", "无法加载"))
            # 注意：LyricIsland.exe 为 Win32 GUI 子系统（wWinMain），--module-check 校验 dotisle_core.dll
            # ABI=1 & kind=1 通过后直接返回退出码 0（可能无控制台 stdout）；若存在输出则校验无错误标记。
            mc_ok = proc.returncode == 0 and not has_error_marker
            if mc_ok:
                readiness_msg = combined[:200] if combined else "模块就绪 (dotisle_core.dll ABI/Kind 校验通过, exit=0)"
                detail = f"exit=0; {readiness_msg}"
            else:
                detail = f"exit={proc.returncode}; output={combined[:300]}"
            report.add_check("LyricIsland.exe --module-check", mc_ok, detail, duration_ms=mc_ms)
        except Exception as exc:
            report.add_check(
                "LyricIsland.exe --module-check",
                False,
                f"执行 --module-check 异常: {exc}",
                duration_ms=(time.monotonic() - mc_t0) * 1000,
            )

    report.duration_ms = round((time.monotonic() - t0) * 1000, 2)
    return report


def _check_fresh_state_safety(state: dict[str, Any]) -> list[tuple[str, bool, str]]:
    """纯逻辑校验状态 A（全新零配置冷启动）的 state 快照安全性。"""
    checks: list[tuple[str, bool, str]] = []
    settings = state.get("settings")
    checks.append(
        (
            "state 返回合法 JSON 与 settings 对象",
            state.get("success") is True and isinstance(settings, dict),
            f"success={state.get('success')!r}, settings_keys={len(settings) if isinstance(settings, dict) else 0}",
        )
    )
    if not isinstance(settings, dict):
        return checks

    keep_visible = settings.get("IslandKeepVisibleEnabled")
    checks.append(
        (
            "默认设置安全：IslandKeepVisibleEnabled 为 false",
            keep_visible is False,
            f"IslandKeepVisibleEnabled={keep_visible!r}",
        )
    )

    persistent = state.get("persistent")
    persistent_enabled = persistent.get("enabled") if isinstance(persistent, dict) else False
    active_val = state.get("active")
    visible_val = state.get("visible")
    geometry = state.get("islandGeometry") if isinstance(state.get("islandGeometry"), dict) else {}
    satellite = geometry.get("satellite", False)
    active_component = state.get("activeComponent", "")

    idle_safe = (
        not bool(active_val)
        and not bool(visible_val)
        and not bool(persistent_enabled)
        and not bool(satellite)
        and not bool(active_component)
    )
    checks.append(
        (
            "无活动时不空载常驻且不弹出空卫星岛",
            idle_safe,
            f"active={active_val!r}, visible={visible_val!r}, persistent.enabled={persistent_enabled!r}, "
            f"satellite={satellite!r}, activeComponent={active_component!r}",
        )
    )
    return checks


def stage_2_fresh_cold_start(
    exe_path: Path,
    work_root: Path,
    *,
    timeout_s: float = 30.0,
    launcher: Callable[..., ManagedProcess] = launch_island_process,
    pipe_factory: Callable[[str], PipeClient] = PipeClient,
    window_enumerator: Callable[[int], tuple[list[WindowInfo], int, int]] = enumerate_process_windows,
) -> StageReport:
    """阶段 2：三态启动实机测试 —— 状态 A：全新零配置冷启动。"""
    t0 = time.monotonic()
    report = StageReport(stage_id="stage_2", title="阶段 2：三态启动 —— 状态 A：全新零配置冷启动")
    data_dir = work_root / "data_fresh"
    log_dir = work_root / "logs"
    pipe_name = f"LyricIsland.Settings.test.qa.fresh.{uuid.uuid4().hex[:10]}"
    report.metadata["pipe_name"] = pipe_name
    report.metadata["data_dir"] = str(data_dir)

    proc: ManagedProcess | None = None
    try:
        # 确认启动前无 settings.json
        data_dir.mkdir(parents=True, exist_ok=True)
        settings_file = data_dir / "settings.json"
        if settings_file.exists():
            settings_file.unlink()
        report.add_check("隔离空配置目录准备 (无 settings.json)", not settings_file.exists(), str(data_dir))

        proc = launcher(exe_path, stage="stage_2_fresh", data_dir=data_dir, pipe_name=pipe_name, log_dir=log_dir)
        client = pipe_factory(pipe_name)

        # 连接并拉取 state
        st_t0 = time.monotonic()
        state = _wait_for_state(client, proc, timeout_s=timeout_s)
        report.add_check(
            "冷启动进程存活与 Named Pipe 建连",
            proc.poll() is None,
            f"pid={proc.pid}, 耗时={(time.monotonic() - st_t0) * 1000:.0f}ms",
            duration_ms=(time.monotonic() - st_t0) * 1000,
        )

        for name, ok, detail in _check_fresh_state_safety(state):
            report.add_check(name, ok, detail)

        # Win32 顶层窗口枚举与合规校验
        win_t0 = time.monotonic()
        windows, screen_w, screen_h = window_enumerator(proc.pid)
        report.windows = [w.to_dict() for w in windows]
        for name, ok, detail in evaluate_process_windows(windows, screen_w, screen_h):
            report.add_check(name, ok, detail, duration_ms=(time.monotonic() - win_t0) * 1000)

        # 优雅退出
        ex_t0 = time.monotonic()
        exit_ok, exit_detail = _graceful_exit(client, proc, timeout_s=5.0)
        report.add_check(
            "发送 exit 优雅退出 (<=5s, exit=0)", exit_ok, exit_detail, duration_ms=(time.monotonic() - ex_t0) * 1000
        )
    except Exception as exc:
        report.add_check("状态 A 执行异常", False, str(exc))
    finally:
        if proc is not None:
            proc.terminate_and_cleanup()
            report.diagnostics.append(asdict(proc.diagnostics()))
        rm_ok, rm_detail = verify_temp_dir_removable(data_dir)
        report.add_check("状态 A 退出后临时数据目录可干净删除（无句柄锁）", rm_ok, rm_detail)

    report.duration_ms = round((time.monotonic() - t0) * 1000, 2)
    return report


def stage_3_legacy_upgrade_start(
    exe_path: Path,
    work_root: Path,
    *,
    timeout_s: float = 30.0,
    launcher: Callable[..., ManagedProcess] = launch_island_process,
    pipe_factory: Callable[[str], PipeClient] = PipeClient,
) -> StageReport:
    """阶段 3：三态启动实机测试 —— 状态 B：旧配置升级兼容启动。"""
    t0 = time.monotonic()
    report = StageReport(stage_id="stage_3", title="阶段 3：三态启动 —— 状态 B：旧配置升级兼容启动")
    data_dir = work_root / "data_legacy"
    log_dir = work_root / "logs"
    pipe_name = f"LyricIsland.Settings.test.qa.legacy.{uuid.uuid4().hex[:10]}"
    report.metadata["pipe_name"] = pipe_name
    report.metadata["data_dir"] = str(data_dir)

    legacy_settings: dict[str, Any] = {
        "SettingsTheme": "Dark",
        "Language": "zh-CN",
        "QuickReminderHotkey": "Ctrl+Shift+F11",
        "CompactWidth": 340,
        "FontSize": 17.5,
        "AutoStart": False,
        "OnlineSongInfo": False,
        "LegacyDeprecatedFlag": True,
        "LegacySchemaVersion": 2,
    }

    proc: ManagedProcess | None = None
    try:
        data_dir.mkdir(parents=True, exist_ok=True)
        settings_file = data_dir / "settings.json"
        settings_file.write_text(json.dumps(legacy_settings, ensure_ascii=False, indent=2), encoding="utf-8")

        proc = launcher(exe_path, stage="stage_3_legacy", data_dir=data_dir, pipe_name=pipe_name, log_dir=log_dir)
        client = pipe_factory(pipe_name)

        state = _wait_for_state(client, proc, timeout_s=timeout_s)
        report.add_check(
            "旧配置启动存活与 state 响应", proc.poll() is None and state.get("success") is True, f"pid={proc.pid}"
        )

        loaded_settings = state.get("settings") or {}
        preserved_checks = [
            ("SettingsTheme", "Dark"),
            ("Language", "zh-CN"),
            ("QuickReminderHotkey", "Ctrl+Shift+F11"),
            ("CompactWidth", 340),
            ("FontSize", 17.5),
        ]
        mismatches: list[str] = []
        for key, expected in preserved_checks:
            actual = loaded_settings.get(key)
            if isinstance(expected, (int, float)) and isinstance(actual, (int, float)):
                if abs(float(actual) - float(expected)) >= 1e-6:
                    mismatches.append(f"{key}: 期望={expected!r} 实际={actual!r}")
            elif actual != expected:
                mismatches.append(f"{key}: 期望={expected!r} 实际={actual!r}")
        report.add_check(
            "旧配置用户偏好字段完整保留",
            len(mismatches) == 0,
            "全部 5 项旧用户偏好字段保留一致" if not mismatches else "; ".join(mismatches),
        )

        # 热更新配置并验证内存回读 + 磁盘落盘一致
        upd_reply_1 = client.request("update", {"key": "SettingsTheme", "value": "Light"})
        upd_reply_2 = client.request("update", {"key": "CompactWidth", "value": 360})
        time.sleep(0.2)
        after_state = client.request("state")
        after_settings = (after_state or {}).get("settings") or {}
        mem_ok = (
            isinstance(upd_reply_1, dict)
            and upd_reply_1.get("success") is True
            and isinstance(upd_reply_2, dict)
            and upd_reply_2.get("success") is True
            and after_settings.get("SettingsTheme") == "Light"
            and isinstance(after_settings.get("CompactWidth"), (int, float))
            and abs(float(after_settings["CompactWidth"]) - 360.0) < 1e-6
        )
        report.add_check(
            "热更新 update 后 state 回读一致",
            mem_ok,
            f"SettingsTheme={after_settings.get('SettingsTheme')!r}, CompactWidth={after_settings.get('CompactWidth')!r}",
        )

        exit_ok, exit_detail = _graceful_exit(client, proc, timeout_s=5.0)
        report.add_check("状态 B 优雅退出 (<=5s, exit=0)", exit_ok, exit_detail)

        # 验证磁盘 settings.json 落盘与回读一致
        disk_raw = settings_file.read_text(encoding="utf-8")
        disk_json = json.loads(disk_raw)
        disk_ok = (
            disk_json.get("SettingsTheme") == "Light"
            and isinstance(disk_json.get("CompactWidth"), (int, float))
            and abs(float(disk_json["CompactWidth"]) - 360.0) < 1e-6
            and disk_json.get("QuickReminderHotkey") == "Ctrl+Shift+F11"
        )
        report.add_check(
            "热更新后磁盘 settings.json 落盘一致",
            disk_ok,
            f"disk SettingsTheme={disk_json.get('SettingsTheme')!r}, CompactWidth={disk_json.get('CompactWidth')!r}, "
            f"QuickReminderHotkey={disk_json.get('QuickReminderHotkey')!r}",
        )
    except Exception as exc:
        report.add_check("状态 B 执行异常", False, str(exc))
    finally:
        if proc is not None:
            proc.terminate_and_cleanup()
            report.diagnostics.append(asdict(proc.diagnostics()))
        rm_ok, rm_detail = verify_temp_dir_removable(data_dir)
        report.add_check("状态 B 退出后临时数据目录可干净删除（无句柄锁）", rm_ok, rm_detail)

    report.duration_ms = round((time.monotonic() - t0) * 1000, 2)
    return report


def stage_4_corrupt_settings_start(
    exe_path: Path,
    work_root: Path,
    *,
    timeout_s: float = 30.0,
    launcher: Callable[..., ManagedProcess] = launch_island_process,
    pipe_factory: Callable[[str], PipeClient] = PipeClient,
) -> StageReport:
    """阶段 4：三态启动实机测试 —— 状态 C：畸形/损坏 settings.json 容错启动。"""
    t0 = time.monotonic()
    report = StageReport(stage_id="stage_4", title="阶段 4：三态启动 —— 状态 C：畸形/损坏 settings.json 容错启动")
    data_dir = work_root / "data_corrupt"
    log_dir = work_root / "logs"
    pipe_name = f"LyricIsland.Settings.test.qa.corrupt.{uuid.uuid4().hex[:10]}"
    report.metadata["pipe_name"] = pipe_name
    report.metadata["data_dir"] = str(data_dir)

    proc: ManagedProcess | None = None
    try:
        data_dir.mkdir(parents=True, exist_ok=True)
        settings_file = data_dir / "settings.json"
        settings_file.write_bytes(CORRUPT_SETTINGS_BYTES)
        original_sha = sha256_file(settings_file)
        report.metadata["original_bytes_hex"] = CORRUPT_SETTINGS_BYTES.hex()
        report.metadata["original_sha256"] = original_sha

        proc = launcher(exe_path, stage="stage_4_corrupt", data_dir=data_dir, pipe_name=pipe_name, log_dir=log_dir)
        client = pipe_factory(pipe_name)

        state = _wait_for_state(client, proc, timeout_s=timeout_s)
        report.add_check(
            "损坏配置启动不崩溃且 state 可响应",
            proc.poll() is None and state.get("success") is True,
            f"pid={proc.pid}, lastError={state.get('lastError')!r}",
        )

        # 发送多项配置修改命令，验证进程保持存活且不覆盖损坏原文件
        mutation_commands: list[tuple[str, Any]] = [
            ("update", {"key": "SettingsTheme", "value": "Dark"}),
            ("clipboardTogglePause", None),
            ("weatherSetCity", {"city": "Shanghai", "name": "Shanghai"}),
        ]
        mut_details: list[str] = []
        mut_ok = True
        for cmd, payload in mutation_commands:
            try:
                reply = client.request(cmd, payload)
                mut_details.append(f"{cmd}=>{isinstance(reply, dict)}")
            except Exception as exc:
                mut_ok = False
                mut_details.append(f"{cmd}=>ERR({exc})")
        report.add_check(
            "损坏状态下发送配置修改命令进程不崩溃",
            mut_ok and proc.poll() is None,
            ", ".join(mut_details),
        )

        exit_ok, exit_detail = _graceful_exit(client, proc, timeout_s=5.0)
        report.add_check("状态 C 优雅退出 (<=5s, exit=0)", exit_ok, exit_detail)

        # 逐字节断言 settings.json 与原始 `{ broken json` 100% 一致
        actual_bytes = settings_file.read_bytes() if settings_file.is_file() else b""
        preserved_exact = actual_bytes == CORRUPT_SETTINGS_BYTES
        report.add_check(
            "损坏 settings.json 逐字节 100% 未被覆盖或清空",
            preserved_exact,
            f"原始={CORRUPT_SETTINGS_BYTES!r} ({len(CORRUPT_SETTINGS_BYTES)}B), "
            f"退出后={actual_bytes!r} ({len(actual_bytes)}B)",
        )
    except Exception as exc:
        report.add_check("状态 C 执行异常", False, str(exc))
    finally:
        if proc is not None:
            proc.terminate_and_cleanup()
            report.diagnostics.append(asdict(proc.diagnostics()))
        rm_ok, rm_detail = verify_temp_dir_removable(data_dir)
        report.add_check("状态 C 退出后临时数据目录可干净删除（无句柄锁）", rm_ok, rm_detail)

    report.duration_ms = round((time.monotonic() - t0) * 1000, 2)
    return report


def run_ipc_business_matrix(client: PipeClient, report: StageReport, *, data_dir: Path | None = None) -> None:
    """执行与 tests/dotisle_e2e.py 对齐的跨进程 Named Pipe 全链路业务回归矩阵。"""

    def wait_state(delay_s: float = 0.15) -> dict[str, Any]:
        if delay_s > 0:
            time.sleep(delay_s)
        res = client.request("state")
        return res if isinstance(res, dict) else {}

    # 1. 核心配置读写往返（IslandSizeMode 已移除 Mini 胶囊，model.cpp 统一收敛为 Classic）
    config_roundtrips: list[tuple[str, Any]] = [
        ("SettingsTheme", "Dark"),
        ("ControlCenterStartPage", "todos"),
        ("QuickReminderHotkey", "Ctrl+Shift+F12"),
        ("OffsetMilliseconds", -250),
        ("IslandSizeMode", "Classic"),
        ("CompactWidth", 320),
        ("FontSize", 16.5),
    ]
    cfg_failures: list[str] = []
    for key, expected in config_roundtrips:
        r = client.request("update", {"key": key, "value": expected})
        st = wait_state(0.05)
        got = (st.get("settings") or {}).get(key)
        sent = isinstance(r, dict) and r.get("success") is True
        if isinstance(expected, (int, float)) and isinstance(got, (int, float)):
            ok = sent and abs(float(got) - float(expected)) < 1e-6
        else:
            ok = sent and got == expected
        if not ok:
            cfg_failures.append(f"{key}: sent={sent} got={got!r} expect={expected!r}")
    report.add_check(
        "IPC 配置读写往返矩阵 (7 项)",
        len(cfg_failures) == 0,
        "全部 7 项配置读写一致" if not cfg_failures else "; ".join(cfg_failures),
    )

    # 2. 待办增改完删生命周期
    r_todo = client.request(
        "todoSave",
        {
            "id": "",
            "title": "qa-e2e 待办",
            "content": "自动回归验证",
            "date": "2030-01-01",
            "time": "09:00",
            "daily": False,
            "color": "#F3D79B",
        },
    )
    st = wait_state(0.1)
    todo_id = next((t.get("id") for t in (st.get("todos") or []) if t.get("title") == "qa-e2e 待办"), None)
    todo_ok = isinstance(r_todo, dict) and r_todo.get("success") is True and todo_id is not None
    if todo_id is not None:
        client.request("todoComplete", {"id": todo_id})
        st = wait_state(0.1)
        done = any(t.get("id") == todo_id and t.get("completed") for t in (st.get("todos") or []))
        client.request("todoDelete", {"id": todo_id})
        st = wait_state(0.1)
        gone = all(t.get("id") != todo_id for t in (st.get("todos") or []))
        todo_ok = todo_ok and done and gone
        detail = f"id={todo_id}, completed={done}, deleted={gone}"
    else:
        detail = f"todoSave={r_todo!r}, 未在 state.todos 中找到新建待办"
    report.add_check("IPC 待办全生命周期 (增/完/删)", todo_ok, detail)

    # 3. 计时器创建与控制（删除）
    r_timer = client.request(
        "timerCreate",
        {"mode": "pomodoro", "duration": 1500, "focus": 1500, "rest": 300, "rounds": 1},
    )
    timer_id = r_timer.get("id") if isinstance(r_timer, dict) else None
    st = wait_state(0.1)
    timers = st.get("timers") or []
    found_timer = next((t for t in timers if t.get("id") == timer_id), None)
    timer_ok = isinstance(r_timer, dict) and r_timer.get("success") is True and found_timer is not None
    if found_timer is not None:
        rev = found_timer.get("revision", 0)
        client.request("timerAction", {"id": timer_id, "action": "delete", "revision": rev})
        st = wait_state(0.1)
        gone = all(t.get("id") != timer_id for t in (st.get("timers") or []))
        timer_ok = timer_ok and gone
        detail = f"id={timer_id}, deleted={gone}"
    else:
        detail = f"timerCreate={r_timer!r}"
    report.add_check("IPC 计时器创建与控制生命周期", timer_ok, detail)

    # 4. 快速提醒预览与提交
    r_prev = client.request("quickReminderPreview", {"text": "20分钟后喝水"})
    token = r_prev.get("previewToken") if isinstance(r_prev, dict) else None
    prev_ok = isinstance(r_prev, dict) and r_prev.get("success") is True and bool(token)
    commit_ok = False
    if prev_ok:
        r_commit = client.request(
            "quickReminderCommit",
            {"previewToken": token, "clientRequestId": f"qa-{token}"},
        )
        commit_ok = isinstance(r_commit, dict) and r_commit.get("success") is True
        detail = f"token={token}, commit={r_commit.get('success') if isinstance(r_commit, dict) else r_commit}"
    else:
        detail = f"preview={r_prev!r}"
    report.add_check("IPC 快速提醒预览与提交", prev_ok and commit_ok, detail)

    # 5. 应用规则增改删
    r_rule = client.request(
        "appRuleSave",
        {
            "id": "",
            "name": "qa-e2e 规则",
            "executablePath": r"C:\Windows\System32\notepad.exe",
            "message": "该休息了",
            "cooldownMinutes": 30,
            "thresholdMinutes": 60,
            "trigger": "foregroundDaily",
            "enabled": True,
        },
    )
    st = wait_state(0.1)
    found_rule = next((x for x in (st.get("appRules") or []) if x.get("name") == "qa-e2e 规则"), None)
    rule_ok = isinstance(r_rule, dict) and r_rule.get("success") is True and found_rule is not None
    if found_rule is not None:
        rule_id = found_rule.get("id")
        rule_rev = found_rule.get("revision", 0)
        r_dis = client.request("appRuleAction", {"id": rule_id, "action": "disable", "revision": rule_rev})
        st = wait_state(0.1)
        updated_rule = next((x for x in (st.get("appRules") or []) if x.get("id") == rule_id), None)
        rule_rev = updated_rule.get("revision", rule_rev) if updated_rule else rule_rev
        client.request("appRuleAction", {"id": rule_id, "action": "delete", "revision": rule_rev})
        st = wait_state(0.1)
        gone = all(x.get("id") != rule_id for x in (st.get("appRules") or []))
        rule_ok = rule_ok and isinstance(r_dis, dict) and r_dis.get("success") is True and gone
        detail = f"id={rule_id}, disabled={r_dis.get('success') if isinstance(r_dis, dict) else False}, deleted={gone}"
    else:
        detail = f"appRuleSave={r_rule!r}"
    report.add_check("IPC 应用规则增/禁用/删生命周期", rule_ok, detail)

    # 6. 桌面微件增改删
    r_wd = client.request("widgetAdd", {"kind": "clock", "size": "small"})
    st = wait_state(0.1)
    found_wd = next((w for w in (st.get("desktopWidgets") or []) if w.get("kind") == "clock"), None)
    wd_ok = isinstance(r_wd, dict) and r_wd.get("success") is True and found_wd is not None
    if found_wd is not None:
        wd_id = found_wd.get("id")
        client.request("widgetUpdate", {"id": wd_id, "size": "large"})
        st = wait_state(0.1)
        resized = any(w.get("id") == wd_id and w.get("size") == "large" for w in (st.get("desktopWidgets") or []))
        client.request("widgetRemove", {"id": wd_id})
        st = wait_state(0.1)
        gone = all(w.get("id") != wd_id for w in (st.get("desktopWidgets") or []))
        wd_ok = wd_ok and resized and gone
        detail = f"id={wd_id}, resized={resized}, removed={gone}"
    else:
        detail = f"widgetAdd={r_wd!r}"
    report.add_check("IPC 桌面微件增/改/删生命周期", wd_ok, detail)

    # 7. 音频/音效选择与应答型命令
    # 对齐 Cpp/island-core/src/sound.cpp: categories=("Notification","Todo","Device")，
    # 内置 cues=("Soft","Glass","Bell","Connect","Bubble","Bloom","Ripple","Breeze","Wood","Rise","Drop","Finish")
    r_sound = client.request("soundSelect", {"category": "Notification", "source": "Builtin", "kind": "Glass"})
    st = wait_state(0.1)
    st_settings = st.get("settings") or {}
    sound_selected = (
        st_settings.get("NotificationSound") == "Glass" and st_settings.get("NotificationSoundSource") == "Builtin"
    )
    r_sound_upd = client.request("update", {"key": "NotificationSound", "value": "Soft"})
    st = wait_state(0.1)
    sound_updated = (st.get("settings") or {}).get("NotificationSound") == "Soft"
    sound_ok = (
        isinstance(r_sound, dict)
        and r_sound.get("success") is True
        and sound_selected
        and isinstance(r_sound_upd, dict)
        and r_sound_upd.get("success") is True
        and sound_updated
    )
    report.add_check(
        "IPC 音效选择 (soundSelect + NotificationSound)",
        sound_ok,
        (
            f"soundSelect={r_sound!r}, selected={sound_selected}, "
            f"update={r_sound_upd.get('success') if isinstance(r_sound_upd, dict) else r_sound_upd}, "
            f"updated={sound_updated}"
        ),
    )

    # 8. AI 会话真实脏环境防陈年历史常驻与进程退出自动隐藏验证（真实进程 state 包含 aiSessions 且提供 data_dir 时执行）
    if data_dir is not None and isinstance(wait_state(0.0).get("aiSessions"), dict):
        watch_dir = data_dir / "ai-sessions"
        watch_dir.mkdir(parents=True, exist_ok=True)
        stale_file = watch_dir / "stale_no_ts.json"
        active_file = watch_dir / "live_agent.json"
        dummy_proc: subprocess.Popen[Any] | None = None
        try:
            # 8a. 写入 3 年未修改且无 timestamp/ts 字段的 watch 文件（连同启动前预置的 3 年旧 .claude/.codex/.gemini）-> 绝不上岛
            stale_file.write_text(
                json.dumps(
                    {
                        "id": "qa-stale-no-ts",
                        "source": "claude-code",
                        "title": "三年前历史会话",
                        "status": "running",
                    },
                    ensure_ascii=False,
                ),
                encoding="utf-8",
            )
            old_ts = time.time() - 3 * 365 * 24 * 3600
            os.utime(stale_file, (old_ts, old_ts))
            client.request("aiSessionRefresh")
            st_stale = wait_state(0.35)
            stale_sessions = ((st_stale.get("aiSessions") or {}).get("sessions")) or []
            stale_ids = {"qa-stale-no-ts", "qa-stale-claude", "qa-stale-codex", "qa-stale-gemini"}
            stale_blocked = all(s.get("id") not in stale_ids for s in stale_sessions) and (
                st_stale.get("activeComponent") != "aiSession"
            )

            # 8b. 启动真实子进程并写入带该活跃 PID 的会话 -> 正常上岛
            dummy_proc = subprocess.Popen(
                [sys.executable, "-c", "import time; time.sleep(30)"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            active_file.write_text(
                json.dumps(
                    {
                        "id": "qa-live-agent",
                        "source": "cursor",
                        "title": "实时活跃会话",
                        "status": "running",
                        "pid": dummy_proc.pid,
                    },
                    ensure_ascii=False,
                ),
                encoding="utf-8",
            )
            client.request("aiSessionRefresh")
            live_shown = False
            for _ in range(10):
                st_live = wait_state(0.25)
                live_sessions = ((st_live.get("aiSessions") or {}).get("sessions")) or []
                if any(s.get("id") == "qa-live-agent" for s in live_sessions):
                    live_shown = True
                    break

            # 8c. 关闭/终止对应进程（不删除状态文件）-> 下次轮询自动隐藏移除
            dummy_proc.terminate()
            try:
                dummy_proc.wait(timeout=5.0)
            except subprocess.TimeoutExpired:
                dummy_proc.kill()
                dummy_proc.wait(timeout=3.0)
            dummy_proc = None

            client.request("aiSessionRefresh")
            auto_hidden = False
            for _ in range(10):
                st_closed = wait_state(0.25)
                closed_sessions = ((st_closed.get("aiSessions") or {}).get("sessions")) or []
                if all(s.get("id") != "qa-live-agent" for s in closed_sessions):
                    auto_hidden = True
                    break

            report.add_check(
                "AI 会话真实脏环境防陈年历史常驻与进程退出自动隐藏 (E2E)",
                stale_blocked and live_shown and auto_hidden,
                f"stale_blocked={stale_blocked}, live_shown={live_shown}, auto_hidden={auto_hidden}",
            )
        finally:
            if dummy_proc is not None and dummy_proc.poll() is None:
                dummy_proc.kill()
                try:
                    dummy_proc.wait(timeout=3.0)
                except Exception:
                    pass
            stale_file.unlink(missing_ok=True)
            active_file.unlink(missing_ok=True)


def _seed_dirty_ai_cli_home(ai_home: Path) -> None:
    """预置 3 年未修改且缺失 timestamp/ts 字段的旧 .claude / .codex / .gemini 脏环境文件。"""
    old_ts = time.time() - 3 * 365 * 24 * 3600
    claude_file = ai_home / ".claude" / "projects" / "legacy" / "ancient.jsonl"
    codex_file = ai_home / ".codex" / "sessions" / "2023" / "01" / "01" / "rollout-ancient.jsonl"
    gemini_file = ai_home / ".gemini" / "tmp" / "legacy" / "chats" / "session-ancient.json"

    for f in (claude_file, codex_file, gemini_file):
        f.parent.mkdir(parents=True, exist_ok=True)

    claude_file.write_text(
        '{"type":"user","sessionId":"qa-stale-claude","message":{"content":"三年前旧会话"}}\n'
        '{"type":"assistant","sessionId":"qa-stale-claude","message":{"stop_reason":"tool_use"}}\n',
        encoding="utf-8",
    )
    codex_file.write_text(
        '{"type":"session_meta","payload":{"id":"qa-stale-codex","cwd":"/old"}}\n'
        '{"type":"event_msg","payload":{"type":"task_started","title":"三年前旧任务"}}\n',
        encoding="utf-8",
    )
    gemini_file.write_text(
        '{"sessionId":"qa-stale-gemini","messages":[{"type":"user","content":"三年前旧记录"}]}',
        encoding="utf-8",
    )
    for f in (claude_file, codex_file, gemini_file):
        os.utime(f, (old_ts, old_ts))


def stage_5_ipc_business_regression(
    exe_path: Path,
    work_root: Path,
    *,
    timeout_s: float = 30.0,
    launcher: Callable[..., ManagedProcess] = launch_island_process,
    pipe_factory: Callable[[str], PipeClient] = PipeClient,
) -> StageReport:
    """阶段 5：真实跨进程 Named Pipe 全链路业务回归。"""
    t0 = time.monotonic()
    report = StageReport(stage_id="stage_5", title="阶段 5：真实跨进程 Named Pipe 全链路业务回归")
    data_dir = work_root / "data_ipc"
    ai_home = data_dir / "ai_home"
    log_dir = work_root / "logs"
    pipe_name = f"LyricIsland.Settings.test.qa.ipc.{uuid.uuid4().hex[:10]}"
    report.metadata["pipe_name"] = pipe_name
    report.metadata["data_dir"] = str(data_dir)

    proc: ManagedProcess | None = None
    try:
        _seed_dirty_ai_cli_home(ai_home)
        proc = launcher(
            exe_path,
            stage="stage_5_ipc",
            data_dir=data_dir,
            pipe_name=pipe_name,
            log_dir=log_dir,
            extra_env={"DOTISLE_TEST_AI_HOME": str(ai_home)},
        )
        client = pipe_factory(pipe_name)

        _wait_for_state(client, proc, timeout_s=timeout_s)
        run_ipc_business_matrix(client, report, data_dir=data_dir)

        report.add_check("业务回归全程进程存活无崩溃", proc.poll() is None, f"pid={proc.pid}")
        exit_ok, exit_detail = _graceful_exit(client, proc, timeout_s=5.0)
        report.add_check("阶段 5 优雅退出 (<=5s, exit=0)", exit_ok, exit_detail)
    except Exception as exc:
        report.add_check("阶段 5 执行异常", False, str(exc))
    finally:
        if proc is not None:
            proc.terminate_and_cleanup()
            report.diagnostics.append(asdict(proc.diagnostics()))
        rm_ok, rm_detail = verify_temp_dir_removable(data_dir)
        report.add_check("阶段 5 退出后临时数据目录可干净删除（无句柄锁）", rm_ok, rm_detail)

    report.duration_ms = round((time.monotonic() - t0) * 1000, 2)
    return report


def build_report_payload(
    stages: Sequence[StageReport],
    *,
    exe_path: Path,
    build_dir: Path,
    total_duration_ms: float,
) -> dict[str, Any]:
    """构建结构化 JSON 报告载荷。"""
    all_checks = [c for s in stages for c in s.checks]
    passed_checks = sum(1 for c in all_checks if c.passed and not c.skipped)
    skipped_checks = sum(1 for c in all_checks if c.skipped)
    failed_checks = sum(1 for c in all_checks if not c.passed and not c.skipped)
    overall_passed = all(s.passed for s in stages) and failed_checks == 0

    return {
        "schema_version": 1,
        "generated_at_utc": datetime.now(timezone.utc).isoformat(),
        "passed": overall_passed,
        "summary": {
            "total_stages": len(stages),
            "passed_stages": sum(1 for s in stages if s.passed),
            "failed_stages": sum(1 for s in stages if not s.passed),
            "total_checks": len(all_checks),
            "passed_checks": passed_checks,
            "skipped_checks": skipped_checks,
            "failed_checks": failed_checks,
            "total_duration_ms": round(total_duration_ms, 2),
        },
        "environment": {
            "os": platform.platform(),
            "system": platform.system(),
            "machine": platform.machine(),
            "python_version": platform.python_version(),
            "exe_path": str(exe_path),
            "build_dir": str(build_dir),
        },
        "stages": [
            {
                "stage_id": s.stage_id,
                "title": s.title,
                "passed": s.passed,
                "duration_ms": s.duration_ms,
                "metadata": s.metadata,
                "checks": [asdict(c) for c in s.checks],
                "windows": s.windows,
                "diagnostics": s.diagnostics,
            }
            for s in stages
        ],
    }


def render_markdown_report(payload: dict[str, Any]) -> str:
    """将结构化报告渲染为长篇详细中文 Markdown 报告。"""
    env = payload["environment"]
    summary = payload["summary"]
    overall_badge = "✅ 通过 (PASS)" if payload["passed"] else "❌ 失败 (FAIL)"

    lines: list[str] = [
        "# 点屿 DotIsle 进程级实机 E2E 与三态启动验收报告",
        "",
        f"- **总体结论**：{overall_badge}",
        f"- **生成时间 (UTC)**：`{payload['generated_at_utc']}`",
        f"- **总耗时**：`{summary['total_duration_ms']:.2f} ms`",
        f"- **阶段统计**：通过 `{summary['passed_stages']}/{summary['total_stages']}`，失败 `{summary['failed_stages']}`",
        f"- **用例统计**：通过 `{summary['passed_checks']}`，跳过 `{summary['skipped_checks']}`，失败 `{summary['failed_checks']}`，总计 `{summary['total_checks']}`",
        "",
        "## 一、测试环境与产物信息",
        "",
        "| 项目 | 值 |",
        "| :--- | :--- |",
        f"| 操作系统 | `{env['os']}` |",
        f"| 体系架构 | `{env['machine']}` |",
        f"| Python 版本 | `{env['python_version']}` |",
        f"| 目标可执行文件 | `{env['exe_path']}` |",
        f"| 构建产物目录 | `{env['build_dir']}` |",
        "",
        "## 二、逐阶段门禁总览",
        "",
        "| 阶段 | 门禁名称 | 结果 | 通过/总计 | 耗时 (ms) |",
        "| :--- | :--- | :---: | :---: | ---: |",
    ]

    for stage in payload["stages"]:
        checks = stage["checks"]
        ok_cnt = sum(1 for c in checks if c["passed"] or c["skipped"])
        badge = "✅ PASS" if stage["passed"] else "❌ FAIL"
        lines.append(
            f"| `{stage['stage_id']}` | {stage['title']} | {badge} | {ok_cnt}/{len(checks)} | {stage['duration_ms']:.2f} |"
        )

    lines.extend(["", "## 三、逐用例详细结果", ""])
    for stage in payload["stages"]:
        badge = "✅ PASS" if stage["passed"] else "❌ FAIL"
        lines.extend(
            [
                f"### {stage['title']}（{badge} · {stage['duration_ms']:.2f} ms）",
                "",
                "| 用例名称 | 状态 | 耗时 (ms) | 详情说明 |",
                "| :--- | :---: | ---: | :--- |",
            ]
        )
        for check in stage["checks"]:
            if check["skipped"]:
                st_label = "⏭️ SKIP"
            elif check["passed"]:
                st_label = "✅ PASS"
            else:
                st_label = "❌ FAIL"
            safe_detail = str(check["detail"]).replace("|", "\\|").replace("\n", " ")
            lines.append(f"| {check['name']} | {st_label} | {check['duration_ms']:.2f} | {safe_detail} |")
        lines.append("")

        if stage["windows"]:
            lines.extend(
                [
                    "#### Win32 顶层窗口枚举摘要",
                    "",
                    "| HWND | 类名 | 标题 | 可见 | 尺寸 (WxH) | ExStyle | 响应 WM_NULL |",
                    "| :--- | :--- | :--- | :---: | :---: | :--- | :---: |",
                ]
            )
            for win in stage["windows"]:
                lines.append(
                    f"| `0x{win['hwnd']:X}` | `{win['class_name']}` | {win['title'] or '-'} | "
                    f"{'是' if win['visible'] else '否'} | {win['width']}x{win['height']} | "
                    f"`{win['ex_style_hex']}` | {'✅' if win['responsive'] else '❌'} |"
                )
            lines.append("")

        if not stage["passed"] and stage["diagnostics"]:
            lines.append("#### 失败诊断日志片段（stdout / stderr）")
            lines.append("")
            for diag in stage["diagnostics"]:
                lines.append(
                    f"- 进程 `pid={diag.get('pid')}`，管道 `{diag.get('pipe_name')}`，退出码 `{diag.get('returncode')}`"
                )
                if diag.get("stdout_tail"):
                    lines.extend(["", "```text", f"[stdout]\n{diag['stdout_tail']}", "```"])
                if diag.get("stderr_tail"):
                    lines.extend(["", "```text", f"[stderr]\n{diag['stderr_tail']}", "```"])
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def write_reports(
    payload: dict[str, Any],
    *,
    report_md: Path | None = None,
    report_json: Path | None = None,
) -> str:
    """写出 Markdown 与 JSON 报告文件，返回生成的 Markdown 文本。"""
    md_text = render_markdown_report(payload)
    if report_json is not None:
        report_json.parent.mkdir(parents=True, exist_ok=True)
        report_json.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    if report_md is not None:
        report_md.parent.mkdir(parents=True, exist_ok=True)
        report_md.write_text(md_text, encoding="utf-8")
    return md_text


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    """解析命令行参数。"""
    parser = argparse.ArgumentParser(description="DotIsle 真实编译产物进程级 E2E + 三态启动 + 打包产物完整性校验脚本")
    parser.add_argument("--exe", default=None, help="LyricIsland.exe 可执行文件路径")
    parser.add_argument("--build-dir", default=None, help="Release 编译/打包产物目录")
    parser.add_argument("--report-md", default=None, help="输出中文 Markdown 报告路径")
    parser.add_argument("--report-json", default=None, help="输出结构化 JSON 报告路径")
    parser.add_argument("--timeout", type=float, default=30.0, help="单阶段等待超时秒数（默认 30s）")
    parser.add_argument("--repo", default=None, help="可选：源码仓库根目录（用于 crystal.hlsl 校验）")
    parser.add_argument(
        "--require-center",
        action="store_true",
        help="强制要求目录包含完整 5 个正式二进制（含 Go 控制中心 LyricIsland.Center.exe）",
    )
    parser.add_argument(
        "--allow-legacy-cc",
        action="store_true",
        help="允许目录中存在已废弃的旧版控制中心或调试残留文件（兼容旧构建目录排查）",
    )
    return parser.parse_args(argv)


def run_qa_suite(
    args: argparse.Namespace,
    *,
    launcher: Callable[..., ManagedProcess] = launch_island_process,
    pipe_factory: Callable[[str], PipeClient] = PipeClient,
    window_enumerator: Callable[[int], tuple[list[WindowInfo], int, int]] = enumerate_process_windows,
    run_module_check: Callable[[Path, Path, float], subprocess.CompletedProcess[str]] | None = None,
) -> tuple[int, dict[str, Any]]:
    """执行完整 6 阶段门禁套件并返回 (exit_code, report_payload)。"""
    t0 = time.monotonic()
    exe_path, build_dir = resolve_paths(args.exe, args.build_dir)
    repo_root = resolve_repo_root(args.repo)
    stages: list[StageReport] = []

    work_dir = Path(tempfile.mkdtemp(prefix="dotisle-qa-e2e-"))
    try:
        stages.append(
            stage_1_artifact_integrity(
                exe_path,
                build_dir,
                repo_root=repo_root,
                allow_legacy_cc=bool(args.allow_legacy_cc),
                require_center=bool(getattr(args, "require_center", False)),
                timeout_s=args.timeout,
                run_module_check=run_module_check,
            )
        )
        stages.append(
            stage_2_fresh_cold_start(
                exe_path,
                work_dir,
                timeout_s=args.timeout,
                launcher=launcher,
                pipe_factory=pipe_factory,
                window_enumerator=window_enumerator,
            )
        )
        stages.append(
            stage_3_legacy_upgrade_start(
                exe_path,
                work_dir,
                timeout_s=args.timeout,
                launcher=launcher,
                pipe_factory=pipe_factory,
            )
        )
        stages.append(
            stage_4_corrupt_settings_start(
                exe_path,
                work_dir,
                timeout_s=args.timeout,
                launcher=launcher,
                pipe_factory=pipe_factory,
            )
        )
        stages.append(
            stage_5_ipc_business_regression(
                exe_path,
                work_dir,
                timeout_s=args.timeout,
                launcher=launcher,
                pipe_factory=pipe_factory,
            )
        )
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)

    total_ms = (time.monotonic() - t0) * 1000
    payload = build_report_payload(stages, exe_path=exe_path, build_dir=build_dir, total_duration_ms=total_ms)
    write_reports(
        payload,
        report_md=Path(args.report_md) if args.report_md else None,
        report_json=Path(args.report_json) if args.report_json else None,
    )
    return (0 if payload["passed"] else 1), payload


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        exit_code, payload = run_qa_suite(args)
    except ValueError as exc:
        print(f"参数错误: {exc}", file=sys.stderr)
        return 2

    summary = payload["summary"]
    status = "PASS" if payload["passed"] else "FAIL"
    print(
        f"[DotIsle QA E2E] {status} | 阶段 {summary['passed_stages']}/{summary['total_stages']} | "
        f"用例 通过={summary['passed_checks']} 跳过={summary['skipped_checks']} 失败={summary['failed_checks']} | "
        f"耗时={summary['total_duration_ms']:.1f}ms"
    )
    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
