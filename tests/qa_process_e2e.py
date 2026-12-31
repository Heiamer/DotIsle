#!/usr/bin/env python3
"""DotIsle 6.0.0 实机 .exe 进程级 E2E 校验脚本。

严格对齐 v6.0.0 源码契约：
- 可执行文件：LyricIsland.exe（同目录需具备 dotisle_core.dll 与 Assets/）
- 隔离启动参数：`LyricIsland.exe --demo --data-dir <dir>`
- 隔离环境变量：
  - `DOTISLE_POC_MEDIA=0`（无头演示模式，不弹出免责声明窗口）
  - `DOTISLE_TEST_STORE=1`（启用 settings.json 持久化读写，见 model.cpp:190）
  - `LYRICISLAND_TEST_PIPE=LyricIsland.Settings.test.cpp.<id>`（隔离命名管道与单实例互斥锁，见 settings.cpp:250）
  - `LYRICISLAND_NATIVE_DATA=<dir>`（对齐 Go/C++ 数据目录解析优先级）
- 三态实机校验：
  1. clean_install：全新空目录启动 -> ping/state/update -> settings.json 落盘 -> 优雅 exit -> 二次重启回读校验；
  2. upgrade：预置旧版配置（含越界字段）-> 启动并校验用户偏好保留 + 越界字段规范化 -> update 写入 -> 优雅 exit；
  3. corrupted：预置损坏字节流 settings.json -> 启动不崩溃 -> state 返回失败提示 -> update 被显式拒绝 ->
     退出前后原损坏文件逐字节 SHA-256 保持一致（绝不静默覆盖）。
- 零偷懒原则：
  - 缺少必要产物、非 Windows 环境实机运行或断言失败时显式 FAIL，绝不 soft-pass；
  - 绝不使用盲目强制查杀或 ignore_errors 掩盖退出崩溃与句柄泄漏。
"""

from __future__ import annotations

import argparse
import contextlib
import ctypes
import http.client
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse
import zipfile
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

from e2e_harness import (  # noqa: F401
    TEST_PIPE_PREFIX,
    PipeTransport,
    WindowsNamedPipeClient,
    build_isolated_env,
    configure_utf8_io,
    make_test_pipe_name,
    sha256_bytes,
    sha256_file,
    strict_rmtree,
    validate_test_pipe_name,
)
from e2e_harness.mock_update import MockUpdateFeed

REPO_ROOT = TESTS_DIR.parent
TOOLS_DIR = REPO_ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from verification_contract import resolve_source_version

configure_utf8_io()

EXPECTED_APP_VERSION = resolve_source_version(REPO_ROOT)
DEFAULT_SCENARIOS: tuple[str, ...] = (
    "clean_install",
    "upgrade",
    "corrupted",
    "ipc_and_shell_regression",
    "http_hook_security",
    "notification_lifecycle",
    "offline_diagnostics",
    "quick_reminder_and_update_reminder",
    "single_instance_handoff",
)
CORRUPTED_SETTINGS_BYTES = b'{"SettingsTheme": "Dark", "CompactWidth": 320, CORRUPTED_TAIL_DO_NOT_OVERWRITE\n'
AGENT_HOOK_SCRIPT = REPO_ROOT / "sdk" / "agent-hook" / "dotisle-agent-hook.py"

# 1c4681c8 之后新增的 36 个公开 Named Pipe IPC 命令（覆盖合法调用与负向参数/畸形 JSON 校验）
EXPANDED_IPC_COMMANDS: tuple[str, ...] = (
    "pluginCardsRefresh",
    "shelfAdd",
    "shelfRemove",
    "shelfClear",
    "shelfOpen",
    "shelfReveal",
    "shelfDragOut",
    "clipboardCapture",
    "clipboardCopy",
    "clipboardPin",
    "clipboardRemove",
    "clipboardClear",
    "inboxRefresh",
    "inboxMarkRead",
    "inboxMarkAllRead",
    "inboxRemove",
    "inboxClear",
    "inboxAction",
    "imConfigure",
    "imRefresh",
    "imFocus",
    "imDismiss",
    "aiSessionConfigure",
    "aiSessionRefresh",
    "aiSessionRespond",
    "aiSessionFocus",
    "calendarConfigure",
    "calendarRefresh",
    "calendarSourceAdd",
    "calendarSourceRemove",
    "calendarOpenMeeting",
    "mailNotify",
    "reloadSettings",
    "exportConfigBackup",
    "importConfigBackup",
    "factoryResetConfig",
    "updateSkip",
    "updateUnskip",
    "perfDiagnostics",
    "widgetPeekToggle",
)


def build_legacy_upgrade_settings() -> dict[str, Any]:
    """构造旧版本升级测试夹具（含合法用户偏好 + 嵌套对象 + 越界边界字段）。"""
    return {
        "SettingsTheme": "Dark",
        "CompactWidth": 340,
        "FontSize": 18.0,
        "OffsetMilliseconds": -200,
        "TaskbarPosition": 150,
        "TaskbarWidth": 100,
        "CapsuleCornerRadius": 0,
        "IslandTopGap": 99,
        "TaskbarStyle": "InvalidLegacyStyle",
        "TaskbarDockAlign": "InvalidLegacyAlign",
        "HiddenDisplay": "InvalidLegacyHidden",
        "MusicCardMode": "InvalidLegacyMusicMode",
        "DesktopWidgetGlass": {"widgetTheme": "invalidLegacyTheme"},
        "IslandOpacity": 250,
        "TopFraction": 1.5,
        "CenterX": 1.5,
        "Motion": {
            "Radius": 40,
            "Gap": 48,
            "Spring": {"Stiffness": 400, "Damping": 26, "Mass": 0.1},
        },
        "MultiMonitor": {"enabled": True, "routingMode": "PrimaryOnly"},
    }


@dataclass
class CaseCheck:
    name: str
    passed: bool
    detail: str = ""


@dataclass
class ScenarioResult:
    scenario: str
    passed: bool
    checks: list[CaseCheck] = field(default_factory=list)
    error: str = ""

    def record(self, name: str, condition: bool, detail: str = "") -> None:
        self.checks.append(CaseCheck(name=name, passed=bool(condition), detail=detail))
        if not condition:
            self.passed = False

    def to_dict(self) -> dict[str, Any]:
        return {
            "scenario": self.scenario,
            "passed": self.passed,
            "error": self.error,
            "checks": [
                {"name": c.name, "passed": c.passed, "detail": c.detail}
                for c in self.checks
            ],
        }


class ManagedIslandProcess:
    """受控 LyricIsland.exe 进程包装器：先验证 IPC 优雅退出，失败时如实记 FAIL。"""

    def __init__(
        self,
        exe: Path,
        data_dir: Path,
        pipe_name: str,
        startup_timeout_s: float = 15.0,
        max_captured_bytes: int = 64 * 1024,
        extra_env: dict[str, str] | None = None,
    ) -> None:
        self.exe = exe
        self.data_dir = data_dir
        self.pipe_name = pipe_name
        self.startup_timeout_s = startup_timeout_s
        self.extra_env = dict(extra_env or {})
        self.proc: subprocess.Popen[bytes] | None = None
        self.client = WindowsNamedPipeClient(pipe_name, connect_timeout_s=startup_timeout_s)
        self._max_captured_bytes = max(4096, int(max_captured_bytes))
        self._io_lock = threading.Lock()
        self._stdout_chunks: deque[bytes] = deque()
        self._stderr_chunks: deque[bytes] = deque()
        self._stdout_bytes = 0
        self._stderr_bytes = 0
        self._drain_threads: list[threading.Thread] = []

    def _start_pipe_drains(self, proc: subprocess.Popen[bytes]) -> None:
        """启动后台有界排水线程持续消费 stdout/stderr，避免 OS 管道缓冲区写满导致子进程死锁。"""
        self._drain_threads = []
        for stream, is_stderr in ((proc.stdout, False), (proc.stderr, True)):
            if stream is None:
                continue

            def _drain(pipe: Any = stream, stderr_flag: bool = is_stderr) -> None:
                try:
                    while True:
                        chunk = pipe.read(4096)
                        if not chunk:
                            break
                        with self._io_lock:
                            if stderr_flag:
                                self._stderr_chunks.append(chunk)
                                self._stderr_bytes += len(chunk)
                                while self._stderr_bytes > self._max_captured_bytes and len(self._stderr_chunks) > 1:
                                    dropped = self._stderr_chunks.popleft()
                                    self._stderr_bytes -= len(dropped)
                            else:
                                self._stdout_chunks.append(chunk)
                                self._stdout_bytes += len(chunk)
                                while self._stdout_bytes > self._max_captured_bytes and len(self._stdout_chunks) > 1:
                                    dropped = self._stdout_chunks.popleft()
                                    self._stdout_bytes -= len(dropped)
                except (OSError, ValueError):
                    return
                finally:
                    with contextlib.suppress(OSError):
                        pipe.close()

            worker = threading.Thread(
                target=_drain,
                name=f"island-drain-{'stderr' if is_stderr else 'stdout'}",
                daemon=True,
            )
            worker.start()
            self._drain_threads.append(worker)

    def _finish_io(self, timeout_s: float = 2.0) -> None:
        """等待排水线程收尾并关闭子进程管道句柄。"""
        deadline = time.monotonic() + timeout_s
        for worker in self._drain_threads:
            remaining = max(0.05, deadline - time.monotonic())
            worker.join(timeout=remaining)
        self._drain_threads = []
        if self.proc is not None:
            for pipe in (self.proc.stdout, self.proc.stderr):
                if pipe is not None and not pipe.closed:
                    with contextlib.suppress(OSError, ValueError, RuntimeError):
                        pipe.close()

    def stdout_tail(self) -> str:
        with self._io_lock:
            raw = b"".join(self._stdout_chunks)
        return raw.decode("utf-8", errors="replace").strip()

    def stderr_tail(self) -> str:
        with self._io_lock:
            raw = b"".join(self._stderr_chunks)
        return raw.decode("utf-8", errors="replace").strip()

    def start(self) -> dict[str, Any]:
        self.data_dir.mkdir(parents=True, exist_ok=True)
        env = build_isolated_env(self.data_dir, self.pipe_name)
        if self.extra_env:
            env.update(self.extra_env)
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        self.proc = subprocess.Popen(
            [str(self.exe), "--demo", "--data-dir", str(self.data_dir)],
            cwd=str(self.exe.parent),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            creationflags=creationflags,
        )
        self._start_pipe_drains(self.proc)
        deadline = time.monotonic() + self.startup_timeout_s
        last_err: Exception | None = None
        while time.monotonic() < deadline:
            exit_code = self.proc.poll()
            if exit_code is not None:
                self._finish_io(timeout_s=3.0)
                stderr_text = self.stderr_tail()
                raise RuntimeError(f"LyricIsland.exe 启动阶段异常退出 (exit={exit_code}): {stderr_text}")
            try:
                reply = self.client.request("ping", timeout_s=3.0)
                if reply.get("success") is True:
                    return reply
                last_err = RuntimeError(f"ping 返回失败: {reply}")
            except (OSError, TimeoutError, ValueError, TypeError, RuntimeError) as exc:
                last_err = exc
                time.sleep(0.2)
        self._force_reap_after_failure()
        raise TimeoutError(f"等待 LyricIsland.exe 命名管道就绪超时: {last_err}")

    def graceful_stop(self, timeout_s: float = 10.0) -> tuple[bool, str]:
        if self.proc is None:
            return True, "进程未启动"
        if self.proc.poll() is not None:
            code = self.proc.returncode
            self._finish_io(timeout_s=2.0)
            return code == 0, f"进程在发送 exit 前已退出 (exit={code})"
        try:
            reply = self.client.request("exit", timeout_s=5.0)
            if reply.get("success") is not True:
                self._force_reap_after_failure()
                return False, f"exit 指令返回失败: {reply}"
        except (OSError, TimeoutError, ValueError, TypeError, RuntimeError) as exc:
            self._force_reap_after_failure()
            return False, f"发送 exit 指令失败: {exc}"

        try:
            exit_code = self.proc.wait(timeout=timeout_s)
        except subprocess.TimeoutExpired:
            self._force_reap_after_failure()
            return False, f"发送 exit 后 {timeout_s:.1f}s 内未优雅退出"

        self._finish_io(timeout_s=2.0)
        if exit_code != 0:
            return False, f"进程优雅退出但返回非零退出码: {exit_code}"
        return True, "exit_code=0"

    def _force_reap_after_failure(self) -> None:
        """仅在优雅退出已判定失败后回收孤儿进程，避免污染后续用例，绝不掩盖失败结论。"""
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=4)
        self._finish_io(timeout_s=2.0)


def inspect_named_pipe_dacl_sddl(pipe_name: str, timeout_s: float = 3.0) -> str:
    """在真实 Windows 上读取目标命名管道的内核对象 DACL SDDL 字符串。"""
    if os.name != "nt":
        raise RuntimeError("inspect_named_pipe_dacl_sddl 仅支持在 Windows 上执行")

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    advapi32 = ctypes.WinDLL("advapi32", use_last_error=True)

    read_control = 0x00020000
    open_existing = 3
    invalid_handle = ctypes.c_void_p(-1).value
    se_kernel_object = 6
    dacl_security_information = 0x00000004
    sddl_revision_1 = 1

    kernel32.CreateFileW.argtypes = [
        ctypes.c_wchar_p,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_void_p,
    ]
    kernel32.CreateFileW.restype = ctypes.c_void_p
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    kernel32.CloseHandle.restype = ctypes.c_int
    kernel32.LocalFree.argtypes = [ctypes.c_void_p]
    kernel32.LocalFree.restype = ctypes.c_void_p

    advapi32.GetSecurityInfo.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_void_p),
    ]
    advapi32.GetSecurityInfo.restype = ctypes.c_uint32

    advapi32.ConvertSecurityDescriptorToStringSecurityDescriptorW.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_void_p),
        ctypes.c_void_p,
    ]
    advapi32.ConvertSecurityDescriptorToStringSecurityDescriptorW.restype = ctypes.c_int

    pipe_path = rf"\\.\pipe\{pipe_name}"
    deadline = time.monotonic() + timeout_s
    handle = invalid_handle
    last_err = 0
    while time.monotonic() < deadline:
        handle = kernel32.CreateFileW(pipe_path, read_control, 0, None, open_existing, 0, None)
        if handle != invalid_handle and handle is not None:
            break
        last_err = ctypes.get_last_error()
        time.sleep(0.05)

    if handle == invalid_handle or handle is None:
        raise OSError(f"无法打开命名管道读取 DACL: {pipe_path} (err={last_err})")

    sd_ptr = ctypes.c_void_p()
    sddl_ptr = ctypes.c_void_p()
    try:
        rc = advapi32.GetSecurityInfo(
            handle,
            se_kernel_object,
            dacl_security_information,
            None,
            None,
            None,
            None,
            ctypes.byref(sd_ptr),
        )
        if rc != 0 or not sd_ptr.value:
            raise OSError(f"GetSecurityInfo 失败: rc={rc}")
        ok = advapi32.ConvertSecurityDescriptorToStringSecurityDescriptorW(
            sd_ptr,
            sddl_revision_1,
            dacl_security_information,
            ctypes.byref(sddl_ptr),
            None,
        )
        if not ok or not sddl_ptr.value:
            raise OSError(f"ConvertSecurityDescriptorToStringSecurityDescriptorW 失败: err={ctypes.get_last_error()}")
        return ctypes.wstring_at(sddl_ptr.value)
    finally:
        if sddl_ptr.value:
            kernel32.LocalFree(sddl_ptr)
        if sd_ptr.value:
            kernel32.LocalFree(sd_ptr)
        kernel32.CloseHandle(handle)


def verify_p2_security_hardening_contract(
    client: PipeTransport,
    data_dir: Path,
    result: ScenarioResult,
) -> None:
    """P2 后端安全加固进程级契约校验（防 DPAPI 路径穿越删库 + 防本地 ICS UNC 路径）。"""
    canary_path = data_dir / "mail-account.dpapi"
    canary_bytes = b"DOTISLE_E2E_CANARY_MAIL_DPAPI_DO_NOT_DELETE"
    data_dir.mkdir(parents=True, exist_ok=True)
    canary_path.write_bytes(canary_bytes)
    canary_sha = sha256_bytes(canary_bytes)
    try:
        for attack_id in ("../mail-account", r"..\mail-account"):
            rep = client.request("aiQuotaSourceRemove", {"id": attack_id})
            result.record(
                f"p2-sec: aiQuotaSourceRemove 拒绝穿越 ID ({attack_id})",
                rep.get("success") is False,
                f"reply={rep!r}",
            )
            intact = canary_path.is_file() and sha256_bytes(canary_path.read_bytes()) == canary_sha
            result.record(
                f"p2-sec: 穿越攻击 ({attack_id}) 后金丝雀 mail-account.dpapi 完好",
                intact,
                f"exists={canary_path.is_file()}",
            )

        unc_rep = client.request(
            "calendarSourceAdd",
            {
                "id": "e2e-sec-unc",
                "name": "UNC Attack",
                "kind": "file",
                "url": r"\\127.0.0.1\nonexistent-share\evil.ics",
            },
        )
        result.record(
            "p2-sec: calendarSourceAdd 拒绝本地 ICS UNC 路径",
            unc_rep.get("success") is False,
            f"reply={unc_rep!r}",
        )
    finally:
        if canary_path.exists():
            canary_path.unlink()


def verify_corrupted_contract(
    client: PipeTransport,
    settings_path: Path,
    original_bytes: bytes,
    result: ScenarioResult,
) -> None:
    """核心损坏配置契约校验（可被实机与单测复用）。"""
    original_sha = sha256_bytes(original_bytes)
    state = client.request("state")
    result.record("corrupted: state 应答成功", state.get("success") is True, str(state)[:180])
    error_text = str(state.get("error") or state.get("lastError") or "")
    result.record(
        "corrupted: state 报告损坏保留提示",
        ("settings.json" in error_text) or ("原文件已保留" in error_text),
        f"error={error_text!r}",
    )

    upd = client.request("update", {"key": "SettingsTheme", "value": "Light"})
    result.record(
        "corrupted: 非法管道 update 被显式拒绝",
        upd.get("success") is False,
        f"reply={upd!r}",
    )

    after_bytes = settings_path.read_bytes()
    result.record(
        "corrupted: 原损坏 settings.json 逐字节未改动",
        after_bytes == original_bytes and sha256_bytes(after_bytes) == original_sha,
        f"before={original_sha[:16]} after={sha256_bytes(after_bytes)[:16]}",
    )


def verify_upgrade_contract(
    client: PipeTransport,
    settings_path: Path,
    result: ScenarioResult,
) -> None:
    """核心升级契约校验（可被实机与单测复用）。"""
    state = client.request("state")
    result.record("upgrade: state 应答成功", state.get("success") is True, str(state)[:180])
    cfg = state.get("settings") or {}
    result.record("upgrade: 保留 SettingsTheme=Dark", cfg.get("SettingsTheme") == "Dark", f"got={cfg.get('SettingsTheme')!r}")
    result.record("upgrade: 保留 CompactWidth=340", float(cfg.get("CompactWidth", -1)) == 340.0, f"got={cfg.get('CompactWidth')!r}")
    result.record("upgrade: 规范化 TaskbarPosition<=100", float(cfg.get("TaskbarPosition", -1)) == 100.0, f"got={cfg.get('TaskbarPosition')!r}")
    result.record("upgrade: 规范化 TaskbarWidth>=220", float(cfg.get("TaskbarWidth", -1)) == 220.0, f"got={cfg.get('TaskbarWidth')!r}")
    result.record("upgrade: 规范化 CapsuleCornerRadius=21", float(cfg.get("CapsuleCornerRadius", -1)) == 21.0, f"got={cfg.get('CapsuleCornerRadius')!r}")
    result.record("upgrade: 修正无效 TaskbarStyle", cfg.get("TaskbarStyle") == "Transparent", f"got={cfg.get('TaskbarStyle')!r}")
    result.record("upgrade: 修正无效 TaskbarDockAlign", cfg.get("TaskbarDockAlign") == "Auto", f"got={cfg.get('TaskbarDockAlign')!r}")
    result.record("upgrade: 修正无效 HiddenDisplay", cfg.get("HiddenDisplay") == "Strip", f"got={cfg.get('HiddenDisplay')!r}")
    if "MusicCardMode" in cfg:
        result.record("upgrade: 修正无效 MusicCardMode", cfg.get("MusicCardMode") == "Split", f"got={cfg.get('MusicCardMode')!r}")
    widget_glass = cfg.get("DesktopWidgetGlass")
    if isinstance(widget_glass, dict) and "widgetTheme" in widget_glass:
        result.record(
            "upgrade: 修正无效 DesktopWidgetGlass.widgetTheme",
            widget_glass.get("widgetTheme") == "default",
            f"got={widget_glass.get('widgetTheme')!r}",
        )
    result.record("upgrade: 规范化 IslandOpacity<=100", float(cfg.get("IslandOpacity", -1)) == 100.0, f"got={cfg.get('IslandOpacity')!r}")
    result.record("upgrade: 规范化 TopFraction<=0.95", abs(float(cfg.get("TopFraction", -1)) - 0.95) < 1e-6, f"got={cfg.get('TopFraction')!r}")
    result.record("upgrade: 规范化 CenterX<=0.95", abs(float(cfg.get("CenterX", -1)) - 0.95) < 1e-6, f"got={cfg.get('CenterX')!r}")
    if "IslandTopGap" in cfg:
        result.record("upgrade: 规范化 IslandTopGap<=32", float(cfg.get("IslandTopGap", -1)) == 32.0, f"got={cfg.get('IslandTopGap')!r}")
    motion = cfg.get("Motion")
    if isinstance(motion, dict):
        result.record("upgrade: 保留嵌套 Motion.Radius=40", float(motion.get("Radius", -1)) == 40.0, f"got={motion.get('Radius')!r}")
        result.record("upgrade: 规范化嵌套 Motion.Gap<=24", float(motion.get("Gap", -1)) == 24.0, f"got={motion.get('Gap')!r}")
        spring = motion.get("Spring")
        if isinstance(spring, dict):
            result.record("upgrade: 规范化嵌套 Motion.Spring.Mass>=0.3", float(spring.get("Mass", -1)) == 0.3, f"got={spring.get('Mass')!r}")

    upd = client.request("update", {"key": "CompactWidth", "value": 360})
    result.record("upgrade: 升级后 update 写入成功", upd.get("success") is True, f"reply={upd!r}")
    disk = json.loads(settings_path.read_text(encoding="utf-8"))
    result.record("upgrade: settings.json 落盘一致", float(disk.get("CompactWidth", -1)) == 360.0, f"disk={disk.get('CompactWidth')!r}")


def run_clean_install_scenario(
    exe: Path,
    work_root: Path,
    expected_version: str = EXPECTED_APP_VERSION,
) -> ScenarioResult:
    res = ScenarioResult(scenario="clean_install", passed=True)
    data_dir = work_root / "clean-data"
    pipe1 = make_test_pipe_name("clean1")
    proc1 = ManagedIslandProcess(exe, data_dir, pipe1)
    try:
        proc1.start()
        state = proc1.client.request("state")
        res.record("clean: state 应答成功", state.get("success") is True, str(state)[:180])
        res.record(
            f"clean: version 为 {expected_version}",
            state.get("version") == expected_version,
            f"got={state.get('version')!r}",
        )
        res.record(
            "clean: processId 与子进程 PID 一致",
            proc1.proc is not None and int(state.get("processId", -1)) == proc1.proc.pid,
            f"state_pid={state.get('processId')} proc_pid={proc1.proc.pid if proc1.proc else None}",
        )

        for key, value in [
            ("SettingsTheme", "Dark"),
            ("CompactWidth", 320),
            ("OffsetMilliseconds", -150),
            ("MotionGap", 12),
            ("SpringMass", 1.3),
        ]:
            reply = proc1.client.request("update", {"key": key, "value": value})
            res.record(f"clean: update {key}={value!r}", reply.get("success") is True, str(reply)[:160])

        # IPC 契约：historyOpen 结构化对象 & 缺失来源报错 & updateSkip/updateUnskip 闭环
        hist_ok = proc1.client.request("historyOpen", {"id": "e2e-evt-1", "sourceId": "DotIsle.Test"})
        res.record(
            "clean: historyOpen 结构化对象成功触发测试守卫",
            hist_ok.get("success") is True and hist_ok.get("skippedForTest") is True,
            f"reply={hist_ok!r}",
        )
        hist_missing = proc1.client.request("historyOpen", {})
        res.record(
            "clean: historyOpen 缺失来源返回明确失败",
            hist_missing.get("success") is False,
            f"reply={hist_missing!r}",
        )
        skip_reply = proc1.client.request("updateSkip", {"version": "5.9.9"})
        skip_phase = ((skip_reply.get("softwareUpdate") or {}).get("phase")) if isinstance(skip_reply, dict) else None
        res.record(
            "clean: updateSkip 进入 skipped 状态",
            skip_reply.get("success") is True and skip_phase == "skipped",
            f"reply={skip_reply!r}",
        )
        unskip_reply = proc1.client.request("updateUnskip", None)
        unskip_phase = ((unskip_reply.get("softwareUpdate") or {}).get("phase")) if isinstance(unskip_reply, dict) else None
        res.record(
            "clean: updateUnskip 恢复已跳过更新",
            unskip_reply.get("success") is True and unskip_reply.get("unskipped") is True and unskip_phase != "skipped",
            f"reply={unskip_reply!r}",
        )

        # Named Pipe 分片请求 + 超限请求 (>64 KiB) 返回结构化错误而非静默断连
        frag_reply = proc1.client.request_fragmented("ping", None, chunk_size=7)
        res.record("clean: Named Pipe 分片请求 ping 成功", frag_reply.get("success") is True, f"reply={frag_reply!r}")

        oversized_payload = (
            b'{"version":1,"command":"ping","pad":"' + (b"x" * 70000) + b'"}\n'
        )
        over_reply = proc1.client.send_raw_line(oversized_payload, timeout_s=8.0)
        res.record(
            "clean: 超限请求 (>64 KiB) 返回结构化 REQUEST_TOO_LARGE 错误",
            over_reply.get("success") is False and over_reply.get("errorCode") == "REQUEST_TOO_LARGE",
            f"reply={over_reply!r}",
        )
        after_over_ping = proc1.client.request("ping")
        res.record("clean: 超限错误后管道服务保持健康", after_over_ping.get("success") is True, f"reply={after_over_ping!r}")

        settings_path = data_dir / "settings.json"
        res.record("clean: settings.json 已落盘", settings_path.is_file(), str(settings_path))
        if settings_path.is_file():
            disk = json.loads(settings_path.read_text(encoding="utf-8"))
            res.record("clean: 落盘 SettingsTheme=Dark", disk.get("SettingsTheme") == "Dark", f"disk={disk.get('SettingsTheme')!r}")
            res.record("clean: 落盘 CompactWidth=320", float(disk.get("CompactWidth", -1)) == 320.0, f"disk={disk.get('CompactWidth')!r}")
            res.record("clean: 落盘 OffsetMilliseconds=-150", float(disk.get("OffsetMilliseconds", 0)) == -150.0, f"disk={disk.get('OffsetMilliseconds')!r}")
            disk_motion = disk.get("Motion") or {}
            res.record("clean: 落盘 Motion.Gap=12", float(disk_motion.get("Gap", -1)) == 12.0, f"disk={disk_motion.get('Gap')!r}")
            disk_spring = disk_motion.get("Spring") or {}
            res.record("clean: 落盘 Motion.Spring.Mass=1.3", abs(float(disk_spring.get("Mass", -1)) - 1.3) < 1e-6, f"disk={disk_spring.get('Mass')!r}")

        if os.name == "nt":
            dacl_sddl = inspect_named_pipe_dacl_sddl(pipe1)
            dacl_safe = (
                dacl_sddl.startswith("D:")
                and dacl_sddl.count("(A;;") == 2
                and ";;;SY)" in dacl_sddl
                and ";;;WD)" not in dacl_sddl
                and ";;;AU)" not in dacl_sddl
                and ";;;AN)" not in dacl_sddl
                and ";;;BU)" not in dacl_sddl
                and ";;;IU)" not in dacl_sddl
                and ";;;NU)" not in dacl_sddl
                and ";;;S-1-1-0)" not in dacl_sddl
                and ";;;S-1-5-11)" not in dacl_sddl
            )
            res.record("p2-sec: 控制命名管道内核 DACL 显式隔离 (仅含 SY+当前用户 2 条 ACE 且无 WD/AU/AN)", dacl_safe, dacl_sddl)
            ping_after_dacl = proc1.client.request("ping")
            res.record("p2-sec: 控制命名管道同用户正常收发互通", ping_after_dacl.get("success") is True, str(ping_after_dacl)[:120])

        verify_p2_security_hardening_contract(proc1.client, data_dir, res)

        ok_stop, stop_detail = proc1.graceful_stop()
        res.record("clean: 首次运行优雅退出 (exit=0)", ok_stop, stop_detail)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc1._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
        return res

    # 二次重启验证持久化回读 + >64 KiB 大包响应完整写入（不截断）
    large_blob = "L" * 72000
    if (data_dir / "settings.json").is_file():
        seeded = json.loads((data_dir / "settings.json").read_text(encoding="utf-8"))
        seeded["E2eLargePayload"] = large_blob
        (data_dir / "settings.json").write_text(
            json.dumps(seeded, ensure_ascii=False),
            encoding="utf-8",
        )
    pipe2 = make_test_pipe_name("clean2")
    proc2 = ManagedIslandProcess(exe, data_dir, pipe2)
    try:
        proc2.start()
        state2 = proc2.client.request("state", timeout_s=10.0)
        cfg2 = state2.get("settings") or {}
        res.record("clean-restart: 回读 SettingsTheme=Dark", cfg2.get("SettingsTheme") == "Dark", f"got={cfg2.get('SettingsTheme')!r}")
        res.record("clean-restart: 回读 CompactWidth=320", float(cfg2.get("CompactWidth", -1)) == 320.0, f"got={cfg2.get('CompactWidth')!r}")
        res.record("clean-restart: 回读 OffsetMilliseconds=-150", float(cfg2.get("OffsetMilliseconds", 0)) == -150.0, f"got={cfg2.get('OffsetMilliseconds')!r}")
        res.record(
            "clean-restart: >64 KiB 大包 state 响应完整不截断",
            cfg2.get("E2eLargePayload") == large_blob,
            f"got_len={len(str(cfg2.get('E2eLargePayload', '')))}",
        )
        ok_stop2, stop_detail2 = proc2.graceful_stop()
        res.record("clean-restart: 二次运行优雅退出 (exit=0)", ok_stop2, stop_detail2)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc2._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
    return res


def run_upgrade_scenario(exe: Path, work_root: Path) -> ScenarioResult:
    res = ScenarioResult(scenario="upgrade", passed=True)
    data_dir = work_root / "upgrade-data"
    data_dir.mkdir(parents=True, exist_ok=True)
    settings_path = data_dir / "settings.json"
    # 写入带 UTF-8 BOM 的旧版嵌套配置，实机验证 BOM 剥离与嵌套合并
    settings_path.write_bytes(
        b"\xef\xbb\xbf" + json.dumps(build_legacy_upgrade_settings(), ensure_ascii=False, indent=2).encode("utf-8")
    )

    pipe = make_test_pipe_name("upgrade")
    proc = ManagedIslandProcess(exe, data_dir, pipe)
    try:
        proc.start()
        verify_upgrade_contract(proc.client, settings_path, res)
        ok_stop, stop_detail = proc.graceful_stop()
        res.record("upgrade: 优雅退出 (exit=0)", ok_stop, stop_detail)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
    return res


def run_corrupted_scenario(exe: Path, work_root: Path) -> ScenarioResult:
    res = ScenarioResult(scenario="corrupted", passed=True)
    data_dir = work_root / "corrupted-data"
    data_dir.mkdir(parents=True, exist_ok=True)
    settings_path = data_dir / "settings.json"
    settings_path.write_bytes(CORRUPTED_SETTINGS_BYTES)
    original_sha = sha256_bytes(CORRUPTED_SETTINGS_BYTES)

    pipe = make_test_pipe_name("corrupted")
    proc = ManagedIslandProcess(exe, data_dir, pipe)
    try:
        proc.start()
        verify_corrupted_contract(proc.client, settings_path, CORRUPTED_SETTINGS_BYTES, res)
        ok_stop, stop_detail = proc.graceful_stop()
        res.record("corrupted: 优雅退出 (exit=0)", ok_stop, stop_detail)
        post_exit_bytes = settings_path.read_bytes()
        res.record(
            "corrupted: 优雅退出 flush 后损坏文件仍逐字节保留",
            post_exit_bytes == CORRUPTED_SETTINGS_BYTES and sha256_bytes(post_exit_bytes) == original_sha,
            f"sha256={sha256_bytes(post_exit_bytes)[:16]}",
        )
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
        return res

    # 扩展 State C 损坏配置子场景：空文件、非法 UTF-8、GBK 中文、裸 null、JSON 数组根节点
    extra_corrupt_cases = [
        ("empty-settings", b""),
        ("invalid-utf8", b'{"SettingsTheme":"\xff\xfe"}'),
        ("gbk-chinese", b'{"Display":"\xd6\xf7\xc6\xc1"}'),
        ("bare-null", b"null"),
        ("array-root", b"[]"),
    ]
    for label, payload in extra_corrupt_cases:
        sub_dir = work_root / f"{label}-data"
        sub_dir.mkdir(parents=True, exist_ok=True)
        sub_path = sub_dir / "settings.json"
        sub_path.write_bytes(payload)
        sub_sha = sha256_bytes(payload)
        pipe_sub = make_test_pipe_name(label.replace("-", "_"))
        proc_sub = ManagedIslandProcess(exe, sub_dir, pipe_sub)
        try:
            proc_sub.start()
            verify_corrupted_contract(proc_sub.client, sub_path, payload, res)
            ok_stop_s, stop_detail_s = proc_sub.graceful_stop()
            res.record(f"{label}: 优雅退出 (exit=0)", ok_stop_s, stop_detail_s)
            post_bytes = sub_path.read_bytes()
            res.record(
                f"{label}: 退出后原文件逐字节保留",
                post_bytes == payload and sha256_bytes(post_bytes) == sub_sha,
                f"len={len(post_bytes)} sha256={sha256_bytes(post_bytes)[:16]}",
            )
        except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
            proc_sub._force_reap_after_failure()
            res.passed = False
            res.error = str(exc)
            return res
    return res


def verify_expanded_ipc_commands_contract(
    client: PipeTransport,
    data_dir: Path,
    res: ScenarioResult,
) -> None:
    """覆盖 1c4681c8 之后新增的全部公开 IPC 命令（含合法调用、非法参数、畸形 JSON 与 Win32 Shell 回归）。"""
    # 1. 插件卡片刷新
    r_cards = client.request("pluginCardsRefresh")
    res.record(
        "ipc: pluginCardsRefresh 返回成功且包含 pluginCards",
        r_cards.get("success") is True and isinstance(r_cards.get("pluginCards"), dict),
        str(r_cards)[:160],
    )

    # 1b. IslandModuleOrder 规范默认值 null、合法 5 模块数组及非法标量拦截
    valid_order = ["music", "devices", "verification", "focus", "quota"]
    r_ord_arr = client.request("update", {"key": "IslandModuleOrder", "value": valid_order})
    res.record("ipc: IslandModuleOrder 合法 5 模块数组成功", r_ord_arr.get("success") is True, str(r_ord_arr)[:140])
    r_ord_bad = client.request("update", {"key": "IslandModuleOrder", "value": "invalid-scalar"})
    res.record("ipc: IslandModuleOrder 拒绝非法标量", r_ord_bad.get("success") is False, str(r_ord_bad)[:140])
    r_ord_null = client.request("update", {"key": "IslandModuleOrder", "value": None})
    res.record("ipc: IslandModuleOrder 重置为规范默认值 null 成功", r_ord_null.get("success") is True, str(r_ord_null)[:140])

    # 2. 文件暂存架（含 Win32 Shell 开关门禁、添加/移除/清空与无效 ID 拒绝）
    r_shelf_en = client.request("update", {"key": "FileShelfEnabled", "value": True})
    res.record("shell-shelf: 启用 FileShelfEnabled", r_shelf_en.get("success") is True, str(r_shelf_en)[:120])

    sample_file = data_dir / "e2e-shelf-sample.txt"
    sample_file.write_text("DotIsle file shelf E2E payload\n", encoding="utf-8")

    r_shelf_add = client.request("shelfAdd", {"path": str(sample_file)})
    shelf_id = str(r_shelf_add.get("id") or "")
    res.record(
        "ipc: shelfAdd 合法本地文件入架并返回 id 与 fileShelf 快照",
        r_shelf_add.get("success") is True and bool(shelf_id) and isinstance(r_shelf_add.get("fileShelf"), dict),
        str(r_shelf_add)[:180],
    )

    r_shelf_bad = client.request("shelfAdd", {"path": str(data_dir / "missing-file-404.txt")})
    res.record("ipc: shelfAdd 拒绝不存在的本地路径", r_shelf_bad.get("success") is False, str(r_shelf_bad)[:140])

    r_shelf_open_bad = client.request("shelfOpen", {"id": "nonexistent-shelf-id"})
    res.record("ipc: shelfOpen 拒绝无效条目 ID", r_shelf_open_bad.get("success") is False, str(r_shelf_open_bad)[:140])

    r_shelf_reveal_bad = client.request("shelfReveal", {"id": "nonexistent-shelf-id"})
    res.record(
        "ipc: shelfReveal 拒绝无效条目 ID",
        r_shelf_reveal_bad.get("success") is False,
        str(r_shelf_reveal_bad)[:140],
    )

    r_shelf_drag_bad = client.request("shelfDragOut", {"id": "nonexistent-shelf-id"})
    res.record(
        "shell-shelf: shelfDragOut 拒绝无效条目 ID（不触发 OLE 拖拽循环）",
        r_shelf_drag_bad.get("success") is False,
        str(r_shelf_drag_bad)[:140],
    )

    r_shelf_rm = client.request("shelfRemove", {"id": shelf_id})
    res.record("ipc: shelfRemove 移除已入架文件", r_shelf_rm.get("success") is True, str(r_shelf_rm)[:140])

    r_shelf_rm_bad = client.request("shelfRemove", {"id": "nonexistent-shelf-id"})
    res.record("ipc: shelfRemove 拒绝不存在 ID", r_shelf_rm_bad.get("success") is False, str(r_shelf_rm_bad)[:140])

    r_shelf_add2 = client.request("shelfAdd", {"path": str(sample_file)})
    r_shelf_clear = client.request("shelfClear")
    shelf_items_after = (r_shelf_clear.get("fileShelf") or {}).get("items", [])
    res.record(
        "ipc: shelfClear 清空暂存架",
        r_shelf_add2.get("success") is True and r_shelf_clear.get("success") is True and len(shelf_items_after) == 0,
        f"after={len(shelf_items_after)}",
    )

    client.request("update", {"key": "FileShelfEnabled", "value": False})
    r_shelf_disabled = client.request("shelfAdd", {"path": str(sample_file)})
    res.record(
        "shell-shelf: FileShelfEnabled=False 时 shelfAdd 被拒绝",
        r_shelf_disabled.get("success") is False,
        str(r_shelf_disabled)[:140],
    )
    client.request("update", {"key": "FileShelfEnabled", "value": True})

    # 3. 剪贴板历史（捕获、隐私排除、置顶、回写、删除、清空与坏类型拒绝）
    r_clip_en = client.request("update", {"key": "ClipboardHistoryEnabled", "value": True})
    res.record("ipc: 启用 ClipboardHistoryEnabled", r_clip_en.get("success") is True, str(r_clip_en)[:120])

    r_clip_cap = client.request("clipboardCapture", {"text": "DotIsle E2E Clipboard Text"})
    clip_id = str(r_clip_cap.get("id") or "")
    res.record(
        "ipc: clipboardCapture 合法文本记录成功",
        r_clip_cap.get("success") is True and r_clip_cap.get("captured") is True and bool(clip_id),
        str(r_clip_cap)[:180],
    )

    r_clip_sens = client.request("clipboardCapture", {"text": "TopSecretToken123", "sensitive": True})
    res.record(
        "ipc: clipboardCapture 隐私标记条目被排除不入历史",
        r_clip_sens.get("success") is True
        and r_clip_sens.get("excludedForPrivacy") is True
        and r_clip_sens.get("captured") is False,
        str(r_clip_sens)[:180],
    )

    r_clip_bad = client.request("clipboardCapture", {"text": "x", "sensitive": "not-a-bool"})
    res.record("ipc: clipboardCapture 拒绝非法 sensitive 类型", r_clip_bad.get("success") is False, str(r_clip_bad)[:140])

    r_clip_pin = client.request("clipboardPin", {"id": clip_id, "pinned": True})
    res.record("ipc: clipboardPin 合法置顶成功", r_clip_pin.get("success") is True, str(r_clip_pin)[:140])

    r_clip_pin_bad = client.request("clipboardPin", {"id": clip_id, "pinned": "yes"})
    res.record("ipc: clipboardPin 拒绝非法 pinned 类型", r_clip_pin_bad.get("success") is False, str(r_clip_pin_bad)[:140])

    r_clip_copy_bad = client.request("clipboardCopy", {"id": "nonexistent-clip-id"})
    res.record("ipc: clipboardCopy 拒绝无效 ID", r_clip_copy_bad.get("success") is False, str(r_clip_copy_bad)[:140])

    r_clip_copy = client.request("clipboardCopy", {"id": clip_id})
    res.record("ipc: clipboardCopy 合法条目回写系统剪贴板", r_clip_copy.get("success") is True, str(r_clip_copy)[:140])

    r_clip_rm = client.request("clipboardRemove", {"id": clip_id})
    res.record("ipc: clipboardRemove 删除条目成功", r_clip_rm.get("success") is True, str(r_clip_rm)[:140])

    r_clip_rm_bad = client.request("clipboardRemove", {"id": "nonexistent-clip-id"})
    res.record("ipc: clipboardRemove 拒绝不存在 ID", r_clip_rm_bad.get("success") is False, str(r_clip_rm_bad)[:140])

    r_clip_clr_bad = client.request("clipboardClear", {"includePinned": "all"})
    res.record(
        "ipc: clipboardClear 拒绝非法 includePinned 类型",
        r_clip_clr_bad.get("success") is False,
        str(r_clip_clr_bad)[:140],
    )

    r_clip_clr = client.request("clipboardClear", {"includePinned": True})
    res.record("ipc: clipboardClear 合法清空成功", r_clip_clr.get("success") is True, str(r_clip_clr)[:140])

    # 4. 通知收件箱（refresh / markAllRead / markRead / remove / action / clear）
    r_inbox_ref = client.request("inboxRefresh")
    res.record(
        "ipc: inboxRefresh 返回成功与 notificationInbox 快照",
        r_inbox_ref.get("success") is True and isinstance(r_inbox_ref.get("notificationInbox"), dict),
        str(r_inbox_ref)[:160],
    )

    r_inbox_all = client.request("inboxMarkAllRead")
    res.record("ipc: inboxMarkAllRead 返回成功", r_inbox_all.get("success") is True, str(r_inbox_all)[:140])

    r_inbox_rd_bad_type = client.request("inboxMarkRead", {"id": "x", "read": "yes"})
    res.record(
        "ipc: inboxMarkRead 拒绝非法 read 类型",
        r_inbox_rd_bad_type.get("success") is False,
        str(r_inbox_rd_bad_type)[:140],
    )

    r_inbox_rd_missing = client.request("inboxMarkRead", {"id": "nonexistent-inbox-id", "read": True})
    res.record(
        "ipc: inboxMarkRead 拒绝不存在通知 ID",
        r_inbox_rd_missing.get("success") is False,
        str(r_inbox_rd_missing)[:140],
    )

    r_inbox_rm_missing = client.request("inboxRemove", {"id": "nonexistent-inbox-id"})
    res.record(
        "ipc: inboxRemove 拒绝不存在通知 ID",
        r_inbox_rm_missing.get("success") is False,
        str(r_inbox_rm_missing)[:140],
    )

    r_inbox_act_missing = client.request("inboxAction", {"id": "nonexistent-inbox-id", "action": "open"})
    res.record(
        "ipc: inboxAction 拒绝不存在通知 ID",
        r_inbox_act_missing.get("success") is False,
        str(r_inbox_act_missing)[:140],
    )

    r_inbox_clr = client.request("inboxClear")
    res.record("ipc: inboxClear 清空成功", r_inbox_clr.get("success") is True, str(r_inbox_clr)[:140])

    # 5. IM 聚合器（Win32 Shell 唤醒、配置同步、刷新、聚焦与消解回归）
    r_im_cfg = client.request(
        "imConfigure",
        {"enabled": True, "wechat": True, "feishu": True, "dingtalk": True, "dedupeWindowSeconds": 10},
    )
    res.record(
        "shell-im: imConfigure 合法配置返回 imMessages 快照",
        r_im_cfg.get("success") is True and isinstance(r_im_cfg.get("imMessages"), dict),
        str(r_im_cfg)[:160],
    )

    r_im_cfg_bad_bool = client.request("imConfigure", {"enabled": "yes"})
    res.record(
        "shell-im: imConfigure 拒绝非法布尔类型",
        r_im_cfg_bad_bool.get("success") is False,
        str(r_im_cfg_bad_bool)[:140],
    )

    r_im_cfg_bad_int = client.request("imConfigure", {"dedupeWindowSeconds": "bad"})
    res.record(
        "shell-im: imConfigure 拒绝非法数值类型",
        r_im_cfg_bad_int.get("success") is False,
        str(r_im_cfg_bad_int)[:140],
    )

    r_im_ref = client.request("imRefresh")
    res.record(
        "shell-im: imRefresh 返回成功与 imMessages 快照",
        r_im_ref.get("success") is True and isinstance(r_im_ref.get("imMessages"), dict),
        str(r_im_ref)[:160],
    )

    r_im_focus_empty = client.request("imFocus", {})
    res.record("shell-im: imFocus 缺少会话与平台标识时拒绝", r_im_focus_empty.get("success") is False, str(r_im_focus_empty)[:140])

    r_im_focus_missing = client.request("imFocus", {"id": "nonexistent-conv-id"})
    res.record(
        "shell-im: imFocus 未知会话 ID 返回失败",
        r_im_focus_missing.get("success") is False and r_im_focus_missing.get("focused") is False,
        str(r_im_focus_missing)[:140],
    )

    r_im_focus_plat = client.request("imFocus", {"platform": "wechat"})
    res.record(
        "shell-im: imFocus 按平台唤醒在隔离测试管道下安全返回 skippedForTest",
        r_im_focus_plat.get("success") is True and r_im_focus_plat.get("skippedForTest") is True,
        str(r_im_focus_plat)[:160],
    )

    r_im_dis_bad = client.request("imDismiss", {"all": "yes"})
    res.record("shell-im: imDismiss 拒绝非法 all 类型", r_im_dis_bad.get("success") is False, str(r_im_dis_bad)[:140])

    r_im_dis = client.request("imDismiss", {"all": True})
    res.record("shell-im: imDismiss 全量消解成功", r_im_dis.get("success") is True, str(r_im_dis)[:140])

    # 6. AI 会话监控命令（configure / clamp / refresh / respond / focus）
    r_ai_cfg = client.request(
        "aiSessionConfigure",
        {"enabled": True, "claude": True, "allowApproval": True, "activeWindowSec": 5, "approvalTimeoutSec": 99999},
    )
    ai_snap = r_ai_cfg.get("aiSessions") or {}
    ai_settings = ai_snap.get("settings") if isinstance(ai_snap.get("settings"), dict) else ai_snap
    res.record(
        "ipc: aiSessionConfigure 生效且越界窗口值被钳位到合法区间",
        r_ai_cfg.get("success") is True
        and ai_settings.get("enabled") is True
        and float(ai_settings.get("activeWindowSec", 0)) == 30.0
        and float(ai_settings.get("approvalTimeoutSec", 0)) == 3600.0,
        str(ai_settings)[:180],
    )

    r_ai_ref = client.request("aiSessionRefresh")
    res.record(
        "ipc: aiSessionRefresh 返回成功与 aiSessions 快照",
        r_ai_ref.get("success") is True and isinstance(r_ai_ref.get("aiSessions"), dict),
        str(r_ai_ref)[:160],
    )

    r_ai_resp_bad = client.request("aiSessionRespond", {"sessionId": "nonexistent-session", "action": "approve"})
    res.record(
        "ipc: aiSessionRespond 拒绝未知会话 ID",
        r_ai_resp_bad.get("success") is False,
        str(r_ai_resp_bad)[:140],
    )

    r_ai_focus_bad = client.request("aiSessionFocus", {"sessionId": "nonexistent-session"})
    res.record(
        "ipc: aiSessionFocus 拒绝未知会话 ID",
        r_ai_focus_bad.get("success") is False and r_ai_focus_bad.get("focused") is False,
        str(r_ai_focus_bad)[:140],
    )

    # 7. 日历同步（configure / refresh / sourceAdd / sourceRemove / openMeeting）
    r_cal_cfg = client.request("calendarConfigure", {"enabled": True, "refreshMinutes": 15, "leadMinutes": 10})
    res.record(
        "ipc: calendarConfigure 合法配置生效",
        r_cal_cfg.get("success") is True and isinstance(r_cal_cfg.get("calendarSync"), dict),
        str(r_cal_cfg)[:160],
    )

    r_cal_bad_ref = client.request("calendarConfigure", {"refreshMinutes": 0})
    res.record(
        "ipc: calendarConfigure 拒绝越界 refreshMinutes=0",
        r_cal_bad_ref.get("success") is False,
        str(r_cal_bad_ref)[:140],
    )

    r_cal_bad_lead = client.request("calendarConfigure", {"leadMinutes": 999})
    res.record(
        "ipc: calendarConfigure 拒绝越界 leadMinutes=999",
        r_cal_bad_lead.get("success") is False,
        str(r_cal_bad_lead)[:140],
    )

    r_cal_ref = client.request("calendarRefresh")
    res.record("ipc: calendarRefresh 返回成功", r_cal_ref.get("success") is True, str(r_cal_ref)[:140])

    ics_file = data_dir / "e2e-local-calendar.ics"
    ics_file.write_text("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//DotIsle//E2E//EN\r\nEND:VCALENDAR\r\n", encoding="utf-8")

    r_cal_add = client.request(
        "calendarSourceAdd",
        {"id": "e2e_cal_1", "name": "E2E Local Calendar", "kind": "file", "url": str(ics_file)},
    )
    res.record("ipc: calendarSourceAdd 添加合法本地 .ics 日历源", r_cal_add.get("success") is True, str(r_cal_add)[:160])

    r_cal_add_bad_id = client.request(
        "calendarSourceAdd",
        {"id": "../bad-id", "name": "Bad", "kind": "ics", "url": "https://example.org/cal.ics"},
    )
    res.record(
        "ipc: calendarSourceAdd 拒绝路径遍历 ID",
        r_cal_add_bad_id.get("success") is False,
        str(r_cal_add_bad_id)[:140],
    )

    r_cal_add_ssrf = client.request(
        "calendarSourceAdd",
        {"id": "e2e_ssrf", "name": "SSRF", "kind": "ics", "url": "http://127.0.0.1/cal.ics"},
    )
    res.record(
        "ipc: calendarSourceAdd 拒绝回环 SSRF 地址",
        r_cal_add_ssrf.get("success") is False,
        str(r_cal_add_ssrf)[:140],
    )

    r_cal_add_kind = client.request(
        "calendarSourceAdd",
        {"id": "e2e_kind", "name": "BadKind", "kind": "ftp", "url": "https://example.org/cal.ics"},
    )
    res.record(
        "ipc: calendarSourceAdd 拒绝非法 kind=ftp",
        r_cal_add_kind.get("success") is False,
        str(r_cal_add_kind)[:140],
    )

    r_cal_rm = client.request("calendarSourceRemove", {"id": "e2e_cal_1"})
    res.record("ipc: calendarSourceRemove 移除本地日历源", r_cal_rm.get("success") is True, str(r_cal_rm)[:140])

    r_cal_rm_empty = client.request("calendarSourceRemove", {"id": ""})
    res.record(
        "ipc: calendarSourceRemove 拒绝空 ID",
        r_cal_rm_empty.get("success") is False,
        str(r_cal_rm_empty)[:140],
    )

    r_cal_meet_ssrf = client.request("calendarOpenMeeting", {"url": "http://127.0.0.1/meet"})
    res.record(
        "ipc: calendarOpenMeeting 拒绝非公网 HTTPS 会议链接",
        r_cal_meet_ssrf.get("success") is False and "会议链接" in str(r_cal_meet_ssrf.get("message", "")),
        str(r_cal_meet_ssrf)[:140],
    )

    # 8. 邮件提醒、配置热重载、备份导出/导入、出厂重置保护、更新跳过/恢复与性能诊断
    r_mail = client.request(
        "mailNotify",
        {"from": "DotIsle QA", "subject": "E2E Regression Mail", "account": "qa@dotisle.local"},
    )
    res.record("ipc: mailNotify 合法邮件提醒命令成功", r_mail.get("success") is True, str(r_mail)[:140])

    r_reload = client.request("reloadSettings")
    res.record(
        "ipc: reloadSettings 热重载成功",
        r_reload.get("success") is True and r_reload.get("reloaded") is True,
        str(r_reload)[:140],
    )

    backup_path = data_dir / "e2e-config-backup.json"
    r_exp_file = client.request("exportConfigBackup", {"path": str(backup_path), "includeClipboard": False})
    res.record(
        "ipc: exportConfigBackup 导出配置文件并生成校验和",
        r_exp_file.get("success") is True and bool(r_exp_file.get("checksum")) and backup_path.is_file(),
        str(r_exp_file)[:160],
    )

    r_exp_inline = client.request("exportConfigBackup", {"includeClipboard": False})
    res.record(
        "ipc: exportConfigBackup 内联导出返回 backup 对象",
        r_exp_inline.get("success") is True and isinstance(r_exp_inline.get("backup"), dict),
        str(r_exp_inline)[:160],
    )

    r_imp_empty = client.request("importConfigBackup", {})
    res.record(
        "ipc: importConfigBackup 缺参返回 MISSING_INPUT",
        r_imp_empty.get("success") is False and r_imp_empty.get("errorCode") == "MISSING_INPUT",
        str(r_imp_empty)[:140],
    )

    r_imp_bad = client.request("importConfigBackup", {"json": "{corrupted backup payload"})
    res.record("ipc: importConfigBackup 拒绝畸形备份 JSON", r_imp_bad.get("success") is False, str(r_imp_bad)[:140])

    r_imp_ok = client.request("importConfigBackup", {"path": str(backup_path)})
    res.record(
        "ipc: importConfigBackup 合法备份往返导入并热重载成功",
        r_imp_ok.get("success") is True and r_imp_ok.get("reloaded") is True,
        str(r_imp_ok)[:160],
    )

    r_reset_unconfirmed = client.request("factoryResetConfig", {"confirmed": False})
    res.record(
        "ipc: factoryResetConfig 未确认 (confirmed=False) 时显式拒绝",
        r_reset_unconfirmed.get("success") is False,
        str(r_reset_unconfirmed)[:140],
    )

    r_skip = client.request("updateSkip", {"version": "9.9.9"})
    res.record(
        "ipc: updateSkip 跳过指定版本成功",
        r_skip.get("success") is True and r_skip.get("skipped") is True,
        str(r_skip)[:140],
    )

    r_unskip = client.request("updateUnskip")
    res.record(
        "ipc: updateUnskip 恢复版本更新成功",
        r_unskip.get("success") is True and r_unskip.get("unskipped") is True,
        str(r_unskip)[:140],
    )

    r_perf = client.request("perfDiagnostics")
    res.record(
        "ipc: perfDiagnostics 在测试管道返回缓存诊断指标",
        r_perf.get("success") is True and "snapshotFullHits" in r_perf,
        str(r_perf)[:160],
    )

    r_peek = client.request("widgetPeekToggle")
    res.record(
        "ipc: widgetPeekToggle 顶层速览触发成功",
        r_peek.get("success") is True,
        str(r_peek)[:140],
    )

    # 9. 畸形 JSON / 非对象 JSON / 未知命令负向校验与服务存活验证
    send_raw = getattr(client, "send_raw_line", None)
    if callable(send_raw):
        r_malformed = send_raw(b"{not valid json\n", timeout_s=8.0)
        res.record(
            "ipc-neg: 畸形 JSON 返回结构化失败响应且不崩溃",
            r_malformed.get("success") is False,
            str(r_malformed)[:140],
        )

        r_array = send_raw(b"[1, 2, 3]\n", timeout_s=8.0)
        res.record(
            "ipc-neg: 非对象 JSON 数组返回结构化失败响应",
            r_array.get("success") is False,
            str(r_array)[:140],
        )

        r_bad_ver = send_raw(b'{"version": 99, "command": "ping"}\n', timeout_s=8.0)
        res.record(
            "ipc-neg: 非 v1 协议版本返回结构化失败响应",
            r_bad_ver.get("success") is False,
            str(r_bad_ver)[:140],
        )

    r_unknown = client.request("unknownCommandV999", {"probe": True})
    res.record(
        "ipc-neg: 未知命令安全返回结构化响应且不崩溃",
        isinstance(r_unknown, dict) and "success" in r_unknown,
        str(r_unknown)[:140],
    )

    r_alive = client.request("ping")
    res.record(
        "ipc-neg: 连续负向/畸形请求后管道服务仍健康响应 ping",
        r_alive.get("success") is True,
        str(r_alive)[:120],
    )


def verify_agent_hook_pipe_roundtrip(
    client: PipeTransport,
    pipe_name: str,
    res: ScenarioResult,
) -> None:
    """通过真实 Windows 命名管道对 sdk/agent-hook/dotisle-agent-hook.py 进行端到端往返验证。"""
    if not AGENT_HOOK_SCRIPT.is_file():
        res.record("agent-hook: 桥接脚本存在", False, str(AGENT_HOOK_SCRIPT))
        return

    # 确保 AI 会话与 Hook 管道服务器处于开启状态（测试管道下自动绑定 \\.\pipe\<pipe_name>.AgentHook）
    r_cfg = client.request(
        "aiSessionConfigure",
        {"enabled": True, "claude": True, "allowApproval": True, "approvalTimeoutSec": 30},
    )
    res.record("agent-hook: 启用 AI 会话与隔离 Hook 管道服务", r_cfg.get("success") is True, str(r_cfg)[:140])

    hook_pipe = "\\\\.\\pipe\\" + pipe_name + ".AgentHook"
    if os.name == "nt":
        from e2e_harness import kernel as _k32

        if _k32 is not None:
            wait_deadline = time.monotonic() + 5.0
            while time.monotonic() < wait_deadline:
                if _k32.WaitNamedPipeW(hook_pipe, 100):
                    break
                time.sleep(0.05)

    hook_env = dict(os.environ)
    hook_env["DOTISLE_AGENT_HOOK_PIPE"] = hook_pipe
    py_exe = sys.executable

    # 1. 阻塞审批事件（PermissionRequest）真实命名管道端到端往返
    hook_input = json.dumps(
        {
            "hook_event_name": "PermissionRequest",
            "session_id": "e2e-hook-session-1",
            "tool_name": "Bash",
            "tool_input": {"command": "echo dotisle-hook-e2e"},
        },
        ensure_ascii=False,
    )
    hook_proc = subprocess.Popen(
        [py_exe, str(AGENT_HOOK_SCRIPT), "--source", "claude"],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=hook_env,
        text=True,
        encoding="utf-8",
    )
    try:
        assert hook_proc.stdin is not None
        hook_proc.stdin.write(hook_input)
        hook_proc.stdin.close()

        matched_session: dict[str, Any] | None = None
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            st = client.request("aiSessionRefresh", timeout_s=5.0)
            sessions = ((st.get("aiSessions") or {}).get("sessions")) or []
            for item in sessions:
                if item.get("hookWaiting") is True and item.get("pendingToken"):
                    matched_session = item
                    break
            if matched_session is not None:
                break
            if hook_proc.poll() is not None:
                break
            time.sleep(0.1)

        res.record(
            "agent-hook: PermissionRequest 通过真实命名管道进入等待审批态并携带 pendingToken",
            matched_session is not None,
            f"matched={matched_session!r}",
        )

        if matched_session is not None:
            r_allow = client.request(
                "aiSessionRespond",
                {
                    "sessionId": str(matched_session["id"]),
                    "action": "approve",
                    "pendingToken": str(matched_session["pendingToken"]),
                },
            )
            res.record(
                "agent-hook: aiSessionRespond(approve) 批准挂起审批请求",
                r_allow.get("success") is True,
                str(r_allow)[:160],
            )

        try:
            stdout_text, stderr_text = hook_proc.communicate(timeout=8.0)
        except subprocess.TimeoutExpired:
            hook_proc.kill()
            stdout_text, stderr_text = hook_proc.communicate(timeout=3.0)
            res.record("agent-hook: 桥接进程在审批完成后按时退出", False, f"timeout stderr={stderr_text[:160]}")
            return
    finally:
        if hook_proc.poll() is None:
            hook_proc.terminate()
            try:
                hook_proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                hook_proc.kill()
                hook_proc.wait(timeout=3.0)

    decision_ok = False
    try:
        parsed_decision = json.loads(stdout_text) if stdout_text.strip() else {}
        decision_ok = isinstance(parsed_decision, dict) and (
            "hookSpecificOutput" in parsed_decision or "decision" in parsed_decision
        )
    except ValueError:
        parsed_decision = {}
    res.record(
        "agent-hook: 桥接进程 exit=0 并输出标准审批决策 JSON",
        hook_proc.returncode == 0 and decision_ok,
        f"rc={hook_proc.returncode} stdout={stdout_text[:180]!r} stderr={stderr_text[:120]!r}",
    )

    # 2. 异步生命周期事件（SessionEnd）通过真实命名管道发送后立即非阻塞退出
    async_res = subprocess.run(
        [py_exe, str(AGENT_HOOK_SCRIPT), "--source", "claude", "--event", "SessionEnd"],
        input=json.dumps({"hook_event_name": "SessionEnd", "session_id": "e2e-hook-session-1"}),
        capture_output=True,
        text=True,
        encoding="utf-8",
        env=hook_env,
        timeout=8.0,
        check=False,
    )
    res.record(
        "agent-hook: 异步 SessionEnd 通过真实管道非阻塞发送并 exit=0",
        async_res.returncode == 0 and async_res.stdout == "",
        f"rc={async_res.returncode} stdout={async_res.stdout!r}",
    )

    # 3. 负向用例：畸形 JSON 与不存在的管道均静默 exit=0（绝不阻塞终端）
    bad_json_res = subprocess.run(
        [py_exe, str(AGENT_HOOK_SCRIPT), "--source", "claude"],
        input="{malformed-hook-json",
        capture_output=True,
        text=True,
        encoding="utf-8",
        env=hook_env,
        timeout=8.0,
        check=False,
    )
    res.record(
        "agent-hook: 畸形 JSON 输入静默 exit=0 且无 stdout 污染",
        bad_json_res.returncode == 0 and bad_json_res.stdout == "",
        f"rc={bad_json_res.returncode}",
    )

    missing_env = dict(hook_env)
    missing_env["DOTISLE_AGENT_HOOK_PIPE"] = r"\\.\pipe\DotIsle.Nonexistent.AgentHook.404"
    missing_res = subprocess.run(
        [py_exe, str(AGENT_HOOK_SCRIPT), "--source", "claude"],
        input=hook_input,
        capture_output=True,
        text=True,
        encoding="utf-8",
        env=missing_env,
        timeout=8.0,
        check=False,
    )
    res.record(
        "agent-hook: 管道不存在时静默放行 exit=0 不阻塞终端",
        missing_res.returncode == 0 and missing_res.stdout == "",
        f"rc={missing_res.returncode}",
    )


def run_ipc_and_shell_regression_scenario(
    exe: Path,
    work_root: Path,
    expected_version: str = EXPECTED_APP_VERSION,
) -> ScenarioResult:
    """运行扩展 IPC 全量命令回归、Agent Hook 真管道往返与 Win32 Shell 回归场景。"""
    res = ScenarioResult(scenario="ipc_and_shell_regression", passed=True)
    data_dir = work_root / "ipc-shell-data"
    data_dir.mkdir(parents=True, exist_ok=True)
    pipe = make_test_pipe_name("ipc_shell")
    proc = ManagedIslandProcess(exe, data_dir, pipe)
    try:
        proc.start()
        state = proc.client.request("state", timeout_s=10.0)
        res.record(
            "ipc-shell: 进程启动就绪且版本匹配",
            state.get("success") is True and state.get("version") == expected_version,
            f"version={state.get('version')!r}",
        )
        verify_expanded_ipc_commands_contract(proc.client, data_dir, res)
        if os.name == "nt":
            verify_agent_hook_pipe_roundtrip(proc.client, pipe, res)
        ok_stop, stop_detail = proc.graceful_stop()
        res.record("ipc-shell: 优雅退出 (exit=0)", ok_stop, stop_detail)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
    return res


def _send_loopback_http(
    port: int,
    method: str,
    path: str,
    *,
    headers: dict[str, str] | None = None,
    body: bytes = b"",
    timeout_s: float = 5.0,
) -> tuple[int, bytes]:
    """向本机 127.0.0.1 环回端口发送原始 HTTP 请求并返回 (status, body)。"""
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout_s)
    try:
        req_headers = dict(headers or {})
        if body and "Content-Length" not in req_headers:
            req_headers["Content-Length"] = str(len(body))
        conn.putrequest(method, path, skip_host=("Host" in req_headers))
        for key, value in req_headers.items():
            conn.putheader(key, value)
        conn.endheaders(body)
        resp = conn.getresponse()
        return resp.status, resp.read()
    finally:
        conn.close()


def run_http_hook_security_scenario(
    exe: Path,
    work_root: Path,
    expected_version: str = EXPECTED_APP_VERSION,
) -> ScenarioResult:
    """PR #350: 真进程 AI 会话环回 HTTP Hook 鉴权、Host/Origin/Content-Type/体积限制与无状态污染 E2E。"""
    res = ScenarioResult(scenario="http_hook_security", passed=True)
    data_dir = work_root / "http-hook-security-data"
    data_dir.mkdir(parents=True, exist_ok=True)
    # 测试管道默认关闭 AiSessionMonitor 以保持其他场景隔离，此处显式开启以验证启动期 HTTP Hook 绑定与令牌落盘。
    (data_dir / "settings.json").write_text(
        json.dumps({"AiSessionMonitor": {"enabled": True}}, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    pipe = make_test_pipe_name("http_hook_sec")
    proc = ManagedIslandProcess(
        exe,
        data_dir,
        pipe,
        extra_env={"DOTISLE_TEST_HTTP_HOOK_PORT": "0"},
    )
    try:
        proc.start()
        state = proc.client.request("state", timeout_s=10.0)
        res.record(
            "http-hook: 进程启动就绪且版本匹配",
            state.get("success") is True and state.get("version") == expected_version,
            f"version={state.get('version')!r}",
        )
        ai_state = state.get("aiSessions") if isinstance(state.get("aiSessions"), dict) else {}
        hook_port = int(ai_state.get("httpHookPort") or 0)
        res.record(
            "http-hook: 环回 HTTP Hook 端口已绑定",
            1 <= hook_port <= 65535,
            f"httpHookPort={hook_port}",
        )

        token_file = data_dir / "ai-sessions" / "hook.token"
        curl_file = data_dir / "ai-sessions" / "hook-auth.curl"
        token_text = token_file.read_text(encoding="utf-8").strip() if token_file.is_file() else ""
        curl_text = curl_file.read_text(encoding="utf-8") if curl_file.is_file() else ""
        res.record(
            "http-hook: hook.token 已落盘且为 64 位十六进制令牌",
            len(token_text) == 64 and all(ch in "0123456789abcdefABCDEF" for ch in token_text),
            f"exists={token_file.is_file()}, len={len(token_text)}",
        )
        res.record(
            "http-hook: hook-auth.curl 已落盘并包含 Bearer 授权头",
            curl_file.is_file() and f"Bearer {token_text}" in curl_text,
            f"exists={curl_file.is_file()}",
        )

        if 1 <= hook_port <= 65535 and token_text:
            valid_session_id = "e2e-http-hook-valid-1"
            valid_payload = json.dumps(
                {
                    "agent": "claude",
                    "session_id": valid_session_id,
                    "event": "PreToolUse",
                    "tool": "Bash",
                    "cwd": str(data_dir),
                },
                ensure_ascii=False,
            ).encode("utf-8")
            status_ok, body_ok = _send_loopback_http(
                hook_port,
                "POST",
                "/hook",
                headers={
                    "Host": f"127.0.0.1:{hook_port}",
                    "Authorization": f"Bearer {token_text}",
                    "Content-Type": "application/json",
                },
                body=valid_payload,
            )
            res.record(
                "http-hook: 合法 Bearer Token + Host + JSON 请求返回 200",
                status_ok == 200,
                f"status={status_ok}, body={body_ok[:120]!r}",
            )

            seen_valid = False
            deadline = time.monotonic() + 5.0
            while time.monotonic() < deadline:
                snap = proc.client.request("state", timeout_s=5.0)
                sessions = (snap.get("aiSessions") or {}).get("sessions") or []
                if any(isinstance(s, dict) and valid_session_id in str(s.get("id", "")) for s in sessions):
                    seen_valid = True
                    break
                time.sleep(0.15)
            res.record("http-hook: 合法请求已更新 aiSessions 状态快照", seen_valid)

            negative_cases: list[tuple[str, dict[str, str], bytes, set[int]]] = [
                (
                    "缺少 Authorization",
                    {"Host": f"127.0.0.1:{hook_port}", "Content-Type": "application/json"},
                    json.dumps({"agent": "claude", "session_id": "evil-no-auth", "event": "PreToolUse"}).encode("utf-8"),
                    {401, 403},
                ),
                (
                    "错误 Bearer Token",
                    {
                        "Host": f"127.0.0.1:{hook_port}",
                        "Authorization": "Bearer " + ("0" * 64),
                        "Content-Type": "application/json",
                    },
                    json.dumps({"agent": "claude", "session_id": "evil-bad-tok", "event": "PreToolUse"}).encode("utf-8"),
                    {401, 403},
                ),
                (
                    "非法 Host 头",
                    {
                        "Host": "evil.example",
                        "Authorization": f"Bearer {token_text}",
                        "Content-Type": "application/json",
                    },
                    json.dumps({"agent": "claude", "session_id": "evil-host", "event": "PreToolUse"}).encode("utf-8"),
                    {403},
                ),
                (
                    "跨源 Origin 头",
                    {
                        "Host": f"127.0.0.1:{hook_port}",
                        "Origin": "https://evil.example",
                        "Authorization": f"Bearer {token_text}",
                        "Content-Type": "application/json",
                    },
                    json.dumps({"agent": "claude", "session_id": "evil-origin", "event": "PreToolUse"}).encode("utf-8"),
                    {403},
                ),
                (
                    "非法 Content-Type",
                    {
                        "Host": f"127.0.0.1:{hook_port}",
                        "Authorization": f"Bearer {token_text}",
                        "Content-Type": "text/plain",
                    },
                    json.dumps({"agent": "claude", "session_id": "evil-ctype", "event": "PreToolUse"}).encode("utf-8"),
                    {415},
                ),
                (
                    "超限请求体 (>512KiB)",
                    {
                        "Host": f"127.0.0.1:{hook_port}",
                        "Authorization": f"Bearer {token_text}",
                        "Content-Type": "application/json",
                    },
                    b'{"agent":"claude","session_id":"evil-oversize","pad":"' + (b"x" * (520 * 1024)) + b'"}',
                    {413},
                ),
            ]
            for label, hdrs, payload, expected_codes in negative_cases:
                try:
                    code, resp_bytes = _send_loopback_http(
                        hook_port,
                        "POST",
                        "/hook",
                        headers=hdrs,
                        body=payload,
                    )
                    res.record(
                        f"http-hook: 拒绝{label}",
                        code in expected_codes,
                        f"status={code}, expected={sorted(expected_codes)}, body={resp_bytes[:80]!r}",
                    )
                except (OSError, http.client.HTTPException) as exc:
                    # Oversized body may cause early connection close after 413 on some TCP stacks.
                    res.record(f"http-hook: 拒绝{label}", label.startswith("超限"), f"conn_closed={exc}")

            snap_after = proc.client.request("state", timeout_s=5.0)
            sessions_after = (snap_after.get("aiSessions") or {}).get("sessions") or []
            polluted = [
                s.get("id")
                for s in sessions_after
                if isinstance(s, dict) and "evil-" in str(s.get("id", ""))
            ]
            res.record(
                "http-hook: 负向请求未污染 aiSessions 会话状态",
                len(polluted) == 0,
                f"polluted={polluted}",
            )

        ok_stop, stop_detail = proc.graceful_stop()
        res.record("http-hook: 优雅退出 (exit=0)", ok_stop, stop_detail)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
    return res


def run_notification_lifecycle_scenario(
    exe: Path,
    work_root: Path,
    expected_version: str = EXPECTED_APP_VERSION,
) -> ScenarioResult:
    """PR #351: 真进程通知收件箱刷新、openSettings 安全校验、muteApp 静音持久化与重启生效 E2E。"""
    res = ScenarioResult(scenario="notification_lifecycle", passed=True)
    data_dir = work_root / "notification-lifecycle-data"
    data_dir.mkdir(parents=True, exist_ok=True)
    seeded_app_id = "DotIsle.E2E.NoisyApp"
    history_payload = [
        {
            "id": "h-e2e-notif-1",
            "kind": "notice",
            "t": int(time.time()),
            "appId": seeded_app_id,
            "appName": "NoisyApp",
            "title": "E2E 通知生命周期验证",
            "body": "验证码 842190，用于验证 muteApp 持久化",
            "date": "2026-05-01",
            "clock": "12:00",
        }
    ]
    (data_dir / "history.json").write_text(
        json.dumps(history_payload, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )

    pipe1 = make_test_pipe_name("notif_life_1")
    proc1 = ManagedIslandProcess(exe, data_dir, pipe1)
    proc2: ManagedIslandProcess | None = None
    try:
        proc1.start()
        state1 = proc1.client.request("state", timeout_s=10.0)
        res.record(
            "notif-lifecycle: 首次启动就绪且版本匹配",
            state1.get("success") is True and state1.get("version") == expected_version,
            f"version={state1.get('version')!r}",
        )

        ref_reply = proc1.client.request("inboxRefresh", timeout_s=8.0)
        inbox_obj = ref_reply.get("notificationInbox") if isinstance(ref_reply.get("notificationInbox"), dict) else {}
        items = inbox_obj.get("items") if isinstance(inbox_obj.get("items"), list) else []
        seeded_item = next(
            (item for item in items if isinstance(item, dict) and item.get("appId") == seeded_app_id),
            None,
        )
        res.record(
            "notif-lifecycle: inboxRefresh 返回 notificationState 与预置通知条目",
            ref_reply.get("success") is True
            and isinstance(ref_reply.get("notificationState"), dict)
            and seeded_item is not None,
            f"items_count={len(items)}",
        )

        open_reply = proc1.client.request("inboxAction", {"id": "", "action": "openSettings"}, timeout_s=8.0)
        res.record(
            "notif-lifecycle: inboxAction(openSettings) 通过受控 ms-settings 策略校验",
            open_reply.get("success") is True,
            str(open_reply)[:160],
        )

        if seeded_item is not None:
            item_id = str(seeded_item.get("id", ""))
            mute_reply = proc1.client.request("inboxAction", {"id": item_id, "action": "muteApp"}, timeout_s=8.0)
            post_inbox = mute_reply.get("notificationInbox") if isinstance(mute_reply.get("notificationInbox"), dict) else {}
            post_items = post_inbox.get("items") if isinstance(post_inbox.get("items"), list) else []
            removed = all(
                not (isinstance(it, dict) and str(it.get("id", "")) == item_id)
                for it in post_items
            )
            res.record(
                "notif-lifecycle: inboxAction(muteApp) 成功移除条目",
                mute_reply.get("success") is True and removed,
                f"item_id={item_id}, remaining={len(post_items)}",
            )

            settings_file = data_dir / "settings.json"
            disk_cfg = json.loads(settings_file.read_text(encoding="utf-8-sig")) if settings_file.is_file() else {}
            blocked_disk = disk_cfg.get("NotificationBlockedApps") or []
            res.record(
                "notif-lifecycle: settings.json 已落盘 NotificationBlockedApps 与 BlacklistEnabled",
                disk_cfg.get("NotificationBlacklistEnabled") is True and seeded_app_id in blocked_disk,
                f"enabled={disk_cfg.get('NotificationBlacklistEnabled')!r}, blocked={blocked_disk!r}",
            )

        ok_stop1, stop1_detail = proc1.graceful_stop()
        res.record("notif-lifecycle: 首次实例优雅退出 (exit=0)", ok_stop1, stop1_detail)

        pipe2 = make_test_pipe_name("notif_life_2")
        proc2 = ManagedIslandProcess(exe, data_dir, pipe2)
        proc2.start()
        state2 = proc2.client.request("state", timeout_s=10.0)
        cfg2 = state2.get("settings") if isinstance(state2.get("settings"), dict) else {}
        blocked_after = cfg2.get("NotificationBlockedApps") or []
        res.record(
            "notif-lifecycle: 重启后静音名单与开关持久化生效",
            cfg2.get("NotificationBlacklistEnabled") is True and seeded_app_id in blocked_after,
            f"enabled={cfg2.get('NotificationBlacklistEnabled')!r}, blocked={blocked_after!r}",
        )
        ok_stop2, stop2_detail = proc2.graceful_stop()
        res.record("notif-lifecycle: 重启实例优雅退出 (exit=0)", ok_stop2, stop2_detail)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc1._force_reap_after_failure()
        if proc2 is not None:
            proc2._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
    return res


def run_offline_diagnostics_scenario(
    exe: Path,
    work_root: Path,
    expected_version: str = EXPECTED_APP_VERSION,
) -> ScenarioResult:
    """PR #352: 主进程离线时启动真实控制中心可执行文件，验证离线诊断查询与 zip/json 导出落盘。"""
    res = ScenarioResult(scenario="offline_diagnostics", passed=True)
    data_dir = work_root / "offline-diag-data"
    crash_dir = data_dir / "CrashDumps"
    crash_dir.mkdir(parents=True, exist_ok=True)
    (crash_dir / "e2e-sample-crash.dmp").write_bytes(b"MDMP-DOTISLE-E2E-OFFLINE-DIAG")
    (data_dir / "consent.json").write_text(
        json.dumps(
            {
                "appVersion": expected_version,
                "revision": "2026-11-17.1",
                "sha256": "e2e-fixture",
                "accepted": True,
                "acceptedAtUnix": 1700000000,
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )

    center_exe = exe.parent / "LyricIsland.Center.exe"
    if not center_exe.is_file():
        res.record("offline-diag: 控制中心可执行文件存在", False, f"缺少 {center_exe}")
        return res

    # 将控制中心复制到不含 LyricIsland.exe 的隔离目录并清除 DOTISLE_MODULE_DIR，
    # 防止 worker() 自动拉起主进程破坏离线态。
    isolated_bin_dir = work_root / "offline-center-bin"
    isolated_bin_dir.mkdir(parents=True, exist_ok=True)
    isolated_center_exe = isolated_bin_dir / "LyricIsland.Center.exe"
    shutil.copy2(center_exe, isolated_center_exe)

    pipe_unused = make_test_pipe_name("offline_diag_unused")
    env = build_isolated_env(data_dir, pipe_unused)
    env.pop("DOTISLE_MODULE_DIR", None)
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    center_proc: subprocess.Popen[bytes] | None = None
    try:
        center_proc = subprocess.Popen(
            [str(isolated_center_exe), "--warm", "--data-dir", str(data_dir)],
            cwd=str(isolated_bin_dir),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            creationflags=creationflags,
        )
        discovery_file = data_dir / "api-endpoint.json"
        endpoint_info: dict[str, Any] | None = None
        last_discovery_err = ""
        deadline = time.monotonic() + 15.0
        while time.monotonic() < deadline:
            if center_proc.poll() is not None:
                _, stderr_b = center_proc.communicate(timeout=3)
                raise RuntimeError(
                    f"LyricIsland.Center.exe 提前退出 (exit={center_proc.returncode}): "
                    f"{stderr_b.decode('utf-8', errors='replace')[:300]}"
                )
            if discovery_file.is_file():
                try:
                    parsed = json.loads(discovery_file.read_text(encoding="utf-8"))
                    if isinstance(parsed, dict) and parsed.get("baseUrl") and parsed.get("token"):
                        endpoint_info = parsed
                        break
                except (OSError, json.JSONDecodeError) as exc:
                    last_discovery_err = str(exc)
            time.sleep(0.15)

        res.record(
            "offline-diag: 离线控制中心写入 api-endpoint.json",
            endpoint_info is not None,
            str(discovery_file) if endpoint_info is not None else f"{discovery_file} ({last_discovery_err})",
        )
        if endpoint_info is not None:
            parsed_url = urllib.parse.urlparse(str(endpoint_info["baseUrl"]))
            port = parsed_url.port or 0
            host_header = parsed_url.netloc
            auth_headers = {
                "Host": host_header,
                "Authorization": f"Bearer {endpoint_info['token']}",
            }

            st_diag, body_diag = _send_loopback_http(port, "GET", "/api/v1/diagnostics", headers=auth_headers)
            diag_json = json.loads(body_diag.decode("utf-8")) if st_diag == 200 else {}
            res.record(
                "offline-diag: GET /api/v1/diagnostics 返回 200 与诊断摘要",
                st_diag == 200 and diag_json.get("success") is True and isinstance(diag_json.get("diagnostics"), dict),
                f"status={st_diag}",
            )

            st_zip, body_zip = _send_loopback_http(
                port,
                "POST",
                "/api/v1/diagnostics/export?format=zip",
                headers=auth_headers,
            )
            zip_json = json.loads(body_zip.decode("utf-8")) if st_zip == 200 else {}
            zip_out = Path(str(zip_json.get("path", ""))) if zip_json.get("path") else None
            zip_valid = False
            if zip_out is not None and zip_out.is_file() and zip_out.stat().st_size > 0:
                with zipfile.ZipFile(zip_out, "r") as zf:
                    zip_valid = zf.testzip() is None and len(zf.namelist()) > 0
            res.record(
                "offline-diag: POST /api/v1/diagnostics/export?format=zip 落盘且可正常解压",
                st_zip == 200
                and zip_json.get("success") is True
                and zip_json.get("offline") is True
                and int(zip_json.get("crashDumpCount") or 0) >= 1
                and zip_out is not None
                and zip_out.parent == (data_dir / "Diagnostics")
                and zip_valid,
                f"status={st_zip}, resp={zip_json}",
            )

            st_json, body_json = _send_loopback_http(
                port,
                "POST",
                "/api/v1/diagnostics/export?format=json",
                headers=auth_headers,
            )
            exp_json = json.loads(body_json.decode("utf-8")) if st_json == 200 else {}
            json_out = Path(str(exp_json.get("path", ""))) if exp_json.get("path") else None
            json_bundle = json.loads(json_out.read_text(encoding="utf-8")) if (json_out and json_out.is_file()) else {}
            res.record(
                "offline-diag: POST /api/v1/diagnostics/export?format=json 落盘且包含 offline/crashDumps",
                st_json == 200
                and exp_json.get("success") is True
                and exp_json.get("offline") is True
                and int(exp_json.get("crashDumpCount") or 0) >= 1
                and json_out is not None
                and json_out.parent == (data_dir / "Diagnostics")
                and json_bundle.get("offline") is True,
                f"status={st_json}, resp={exp_json}",
            )

            st_bad, _ = _send_loopback_http(
                port,
                "POST",
                "/api/v1/diagnostics/export?format=xml",
                headers=auth_headers,
            )
            res.record(
                "offline-diag: 非法导出格式返回 HTTP 400",
                st_bad == 400,
                f"status={st_bad}",
            )
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError, zipfile.BadZipFile) as exc:
        res.passed = False
        res.error = str(exc)
    finally:
        if center_proc is not None and center_proc.poll() is None:
            center_proc.terminate()
            try:
                center_proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                res.record("offline-diag: 控制中心在 8s 内响应终止退出", False, "terminate 超时")
        if center_proc is not None:
            for stream in (center_proc.stdout, center_proc.stderr):
                if stream is not None and not stream.closed:
                    with contextlib.suppress(OSError):
                        stream.close()
    return res


def run_quick_reminder_and_update_reminder_scenario(
    exe: Path,
    work_root: Path,
    expected_version: str = EXPECTED_APP_VERSION,
) -> ScenarioResult:
    """PR #353: 真进程快速提醒解析/幂等提交/持久化 + 隔离 Mock 更新源定时提醒字段校验。"""
    res = ScenarioResult(scenario="quick_reminder_and_update_reminder", passed=True)
    data_dir = work_root / "quick-reminder-update-data"
    data_dir.mkdir(parents=True, exist_ok=True)
    empty_zip_bytes = b"PK\x05\x06" + (b"\x00" * 18)

    pipe1 = make_test_pipe_name("qr_upd_1")
    proc1: ManagedIslandProcess | None = None
    proc2: ManagedIslandProcess | None = None
    with MockUpdateFeed(version="9.9.9", package_bytes=empty_zip_bytes) as feed:
        proc1 = ManagedIslandProcess(
            exe,
            data_dir,
            pipe1,
            extra_env={"DOTISLE_TEST_UPDATE_ENDPOINT": feed.endpoint},
        )
        try:
            proc1.start()
            state1 = proc1.client.request("state", timeout_s=10.0)
            res.record(
                "qr-update: 进程启动就绪且版本匹配",
                state1.get("success") is True and state1.get("version") == expected_version,
                f"version={state1.get('version')!r}",
            )

            bad_preview = proc1.client.request("quickReminderPreview", {"text": ""}, timeout_s=8.0)
            res.record(
                "qr-update: quickReminderPreview 拒绝空输入",
                bad_preview.get("success") is False,
                str(bad_preview)[:140],
            )

            preview = proc1.client.request("quickReminderPreview", {"text": "明天 23:55 E2E自动化提醒"}, timeout_s=8.0)
            preview_token = str(preview.get("previewToken") or "")
            res.record(
                "qr-update: quickReminderPreview 解析合法自然语言提醒",
                preview.get("success") is True
                and bool(preview_token)
                and preview.get("time") == "23:55"
                and "E2E自动化提醒" in str(preview.get("title") or ""),
                str(preview)[:180],
            )

            req_id = "e2e-qr-commit-idempotent-1"
            commit1 = proc1.client.request(
                "quickReminderCommit",
                {"previewToken": preview_token, "clientRequestId": req_id},
                timeout_s=8.0,
            )
            todo_id1 = str(commit1.get("id") or "")
            res.record(
                "qr-update: quickReminderCommit 提交创建提醒成功",
                commit1.get("success") is True and bool(todo_id1),
                f"id={todo_id1!r}",
            )

            commit2 = proc1.client.request(
                "quickReminderCommit",
                {"previewToken": preview_token, "clientRequestId": req_id},
                timeout_s=8.0,
            )
            todo_id2 = str(commit2.get("id") or "")
            todos_after = commit2.get("todos") if isinstance(commit2.get("todos"), list) else []
            matching_count = sum(1 for t in todos_after if isinstance(t, dict) and str(t.get("id", "")) == todo_id1)
            res.record(
                "qr-update: quickReminderCommit 重复 clientRequestId 幂等返回且不重复写入",
                commit2.get("success") is True and todo_id2 == todo_id1 and matching_count == 1,
                f"id1={todo_id1!r}, id2={todo_id2!r}, matches={matching_count}",
            )

            upd_reply = proc1.client.request("updateCheck", timeout_s=8.0)
            res.record(
                "qr-update: updateCheck 触发隔离 Mock 更新源检查",
                upd_reply.get("success") is True,
                str(upd_reply)[:160],
            )

            upd_ready = False
            last_upd_snap: dict[str, Any] = {}
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                snap = proc1.client.request("state", timeout_s=5.0)
                last_upd_snap = {
                    "updateAvailable": snap.get("updateAvailable"),
                    "updateReminderActive": snap.get("updateReminderActive"),
                    "updateCheckIntervalMs": snap.get("updateCheckIntervalMs"),
                }
                interval_ms = snap.get("updateCheckIntervalMs")
                if (
                    snap.get("updateAvailable") is True
                    and snap.get("updateReminderActive") is True
                    and isinstance(interval_ms, (int, float))
                    and interval_ms > 0
                ):
                    upd_ready = True
                    break
                time.sleep(0.2)
            res.record(
                "qr-update: state 快照暴露 updateAvailable / updateReminderActive / updateCheckIntervalMs",
                upd_ready,
                str(last_upd_snap),
            )

            ok_stop1, stop1_detail = proc1.graceful_stop()
            res.record("qr-update: 首次实例优雅退出 (exit=0)", ok_stop1, stop1_detail)

            pipe2 = make_test_pipe_name("qr_upd_2")
            proc2 = ManagedIslandProcess(exe, data_dir, pipe2)
            proc2.start()
            state2 = proc2.client.request("state", timeout_s=10.0)
            todos_reloaded = state2.get("todos") if isinstance(state2.get("todos"), list) else []
            persisted = any(
                isinstance(t, dict) and str(t.get("id", "")) == todo_id1
                for t in todos_reloaded
            )
            res.record(
                "qr-update: 重启后快速提醒待办持久化保留",
                persisted,
                f"todo_id={todo_id1!r}, reloaded_count={len(todos_reloaded)}",
            )
            ok_stop2, stop2_detail = proc2.graceful_stop()
            res.record("qr-update: 重启实例优雅退出 (exit=0)", ok_stop2, stop2_detail)
        except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
            proc1._force_reap_after_failure()
            if proc2 is not None:
                proc2._force_reap_after_failure()
            res.passed = False
            res.error = str(exc)
    return res


def run_single_instance_handoff_scenario(
    exe: Path,
    work_root: Path,
    expected_version: str = EXPECTED_APP_VERSION,
) -> ScenarioResult:
    """PR #353: 真进程双实例启动切换：次实例移交后干净退出无孤儿进程，主实例持续响应管道请求。"""
    res = ScenarioResult(scenario="single_instance_handoff", passed=True)
    data_dir = work_root / "single-instance-data"
    data_dir.mkdir(parents=True, exist_ok=True)
    pipe = make_test_pipe_name("single_inst")
    primary = ManagedIslandProcess(exe, data_dir, pipe)
    secondary: subprocess.Popen[bytes] | None = None
    try:
        primary.start()
        state_before = primary.client.request("state", timeout_s=10.0)
        res.record(
            "single-instance: 主实例启动就绪且版本匹配",
            state_before.get("success") is True and state_before.get("version") == expected_version,
            f"version={state_before.get('version')!r}",
        )

        env = build_isolated_env(data_dir, pipe)
        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        secondary = subprocess.Popen(
            [str(exe), "--demo", "--data-dir", str(data_dir)],
            cwd=str(exe.parent),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            creationflags=creationflags,
        )
        try:
            sec_out, sec_err = secondary.communicate(timeout=10.0)
            sec_exit = secondary.returncode
            res.record(
                "single-instance: 次实例完成激活移交并干净退出 (exit=0)",
                sec_exit == 0,
                f"exit={sec_exit}, stderr={sec_err.decode('utf-8', errors='replace')[:120]!r}",
            )
            _ = sec_out
        except subprocess.TimeoutExpired:
            secondary.terminate()
            with contextlib.suppress(subprocess.TimeoutExpired):
                secondary.wait(timeout=4)
            res.record("single-instance: 次实例完成激活移交并干净退出 (exit=0)", False, "次实例 10s 内未退出")

        ping_after = primary.client.request("ping", timeout_s=5.0)
        state_after = primary.client.request("state", timeout_s=5.0)
        res.record(
            "single-instance: 主实例在次实例退出后继续正常响应 ping 与 state",
            ping_after.get("success") is True and state_after.get("success") is True,
            f"ping={ping_after.get('success')}, state={state_after.get('success')}",
        )

        ok_stop, stop_detail = primary.graceful_stop()
        res.record("single-instance: 主实例优雅退出 (exit=0)", ok_stop, stop_detail)
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        primary._force_reap_after_failure()
        if secondary is not None and secondary.poll() is None:
            secondary.terminate()
            with contextlib.suppress(subprocess.TimeoutExpired):
                secondary.wait(timeout=4)
        res.passed = False
        res.error = str(exc)
    return res


def run_process_e2e_suite(
    exe: Path,
    scenarios: list[str] | None = None,
    keep_temp: bool = False,
    expected_version: str = EXPECTED_APP_VERSION,
) -> dict[str, Any]:
    selected = scenarios or list(DEFAULT_SCENARIOS)
    report: dict[str, Any] = {
        "ok": False,
        "exe": str(exe),
        "expected_version": expected_version,
        "platform": sys.platform,
        "scenarios": [],
        "errors": [],
    }

    if os.name != "nt":
        report["errors"].append(f"实机进程级 E2E 仅支持 Windows（当前平台: {sys.platform}），拒绝静默跳过")
        return report

    if not exe.is_file():
        report["errors"].append(f"缺少可执行文件 LyricIsland.exe: {exe}")
        return report

    core_dll = exe.parent / "dotisle_core.dll"
    if not core_dll.is_file():
        report["errors"].append(f"缺少同目录核心模块 dotisle_core.dll: {core_dll}")
        return report

    work_root = Path(tempfile.mkdtemp(prefix="dotisle-proc-e2e-"))
    runners = {
        "clean_install": lambda target_exe, root: run_clean_install_scenario(
            target_exe,
            root,
            expected_version=expected_version,
        ),
        "upgrade": run_upgrade_scenario,
        "corrupted": run_corrupted_scenario,
        "ipc_and_shell_regression": lambda target_exe, root: run_ipc_and_shell_regression_scenario(
            target_exe,
            root,
            expected_version=expected_version,
        ),
        "http_hook_security": lambda target_exe, root: run_http_hook_security_scenario(
            target_exe,
            root,
            expected_version=expected_version,
        ),
        "notification_lifecycle": lambda target_exe, root: run_notification_lifecycle_scenario(
            target_exe,
            root,
            expected_version=expected_version,
        ),
        "offline_diagnostics": lambda target_exe, root: run_offline_diagnostics_scenario(
            target_exe,
            root,
            expected_version=expected_version,
        ),
        "quick_reminder_and_update_reminder": lambda target_exe, root: run_quick_reminder_and_update_reminder_scenario(
            target_exe,
            root,
            expected_version=expected_version,
        ),
        "single_instance_handoff": lambda target_exe, root: run_single_instance_handoff_scenario(
            target_exe,
            root,
            expected_version=expected_version,
        ),
    }

    try:
        results: list[ScenarioResult] = []
        for name in selected:
            if name not in runners:
                raise ValueError(f"未知测试场景: {name}")
            results.append(runners[name](exe, work_root))
        report["scenarios"] = [r.to_dict() for r in results]
        cleanup_ok = True
        if not keep_temp:
            try:
                strict_rmtree(work_root)
            except (OSError, RuntimeError) as exc:
                cleanup_ok = False
                report["errors"].append(str(exc))
        report["ok"] = all(r.passed for r in results) and cleanup_ok and not report["errors"]
    except (OSError, ValueError, RuntimeError) as exc:
        report["errors"].append(str(exc))
        report["ok"] = False
    return report


def print_suite_summary(report: dict[str, Any]) -> None:
    version = report.get("expected_version", EXPECTED_APP_VERSION)
    print(f"=== DotIsle {version} 实机进程级 E2E 报告 ===")
    print(f"目标产物: {report.get('exe')}")
    for err in report.get("errors", []):
        print(f"[FAIL] 全局错误: {err}")
    total_checks = 0
    passed_checks = 0
    for sc in report.get("scenarios", []):
        sc_status = "PASS" if sc.get("passed") else "FAIL"
        print(f"[{sc_status}] 场景: {sc.get('scenario')}")
        if sc.get("error"):
            print(f"       错误: {sc['error']}")
        for chk in sc.get("checks", []):
            total_checks += 1
            if chk["passed"]:
                passed_checks += 1
            mark = "PASS" if chk["passed"] else "FAIL"
            detail = f" ({chk['detail']})" if chk.get("detail") else ""
            print(f"       - [{mark}] {chk['name']}{detail}")
    failed_checks = total_checks - passed_checks
    print(f"汇总: 通过 {passed_checks} 项，失败 {failed_checks} 项")
    print(f"最终结论: {'PASS' if report.get('ok') else 'FAIL'}")


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 6.0.0 实机 .exe 进程级三态 E2E 校验")
    parser.add_argument("--exe", type=Path, required=True, help="LyricIsland.exe 路径")
    parser.add_argument(
        "--expected-version",
        default=EXPECTED_APP_VERSION,
        help=f"期望应用版本号（默认 {EXPECTED_APP_VERSION}）",
    )
    parser.add_argument(
        "--scenarios",
        nargs="+",
        choices=list(DEFAULT_SCENARIOS),
        default=list(DEFAULT_SCENARIOS),
        help="要运行的 E2E 场景列表",
    )
    parser.add_argument("--report", type=Path, help="输出 JSON 报告路径")
    parser.add_argument("--keep-temp", action="store_true", help="保留临时数据目录用于排障")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_arg_parser().parse_args(argv)
    report = run_process_e2e_suite(
        args.exe.resolve(),
        scenarios=args.scenarios,
        keep_temp=args.keep_temp,
        expected_version=args.expected_version,
    )
    print_suite_summary(report)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
