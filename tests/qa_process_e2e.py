#!/usr/bin/env python3
"""DotIsle 5.6.4 实机 .exe 进程级 E2E 校验脚本。

严格对齐 v5.6.4 源码契约：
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
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Protocol


def configure_utf8_io() -> None:
    """确保 Windows 默认非 UTF-8 控制台下输出中文不触发 UnicodeEncodeError。"""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


configure_utf8_io()

TEST_PIPE_PREFIX = "LyricIsland.Settings.test.cpp."
EXPECTED_APP_VERSION = "5.6.4"
CORRUPTED_SETTINGS_BYTES = b'{"SettingsTheme": "Dark", "CompactWidth": 320, CORRUPTED_TAIL_DO_NOT_OVERWRITE\n'


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest().upper()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def make_test_pipe_name(tag: str) -> str:
    safe_tag = "".join(ch if ch.isalnum() or ch in "._-" else "_" for ch in tag)
    suffix = f"{safe_tag}.{os.getpid()}.{uuid.uuid4().hex[:8]}"
    return f"{TEST_PIPE_PREFIX}{suffix}"


def validate_test_pipe_name(pipe_name: str) -> None:
    if not pipe_name.startswith(TEST_PIPE_PREFIX):
        raise ValueError(
            f"测试管道名必须以 {TEST_PIPE_PREFIX!r} 开头以激活 DOTISLE_TEST_STORE 隔离存储，实际值: {pipe_name!r}"
        )


def build_isolated_env(
    data_dir: Path,
    pipe_name: str,
    base_env: dict[str, str] | None = None,
) -> dict[str, str]:
    validate_test_pipe_name(pipe_name)
    env = dict(os.environ if base_env is None else base_env)
    env["DOTISLE_POC_MEDIA"] = "0"
    env["DOTISLE_TEST_STORE"] = "1"
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    return env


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


def strict_rmtree(path: Path, timeout_s: float = 4.0) -> None:
    """带有限等待的严格目录清理：绝不使用 ignore_errors 掩盖句柄泄漏。"""
    if not path.exists():
        return
    deadline = time.monotonic() + timeout_s
    last_exc: OSError | None = None
    while True:
        try:
            shutil.rmtree(path)
            return
        except OSError as exc:
            last_exc = exc
            if time.monotonic() >= deadline:
                raise RuntimeError(f"清理测试目录失败（疑似句柄泄漏或进程未释放文件）: {path} -> {last_exc}") from last_exc
            time.sleep(0.15)


class PipeTransport(Protocol):
    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]: ...


class WindowsNamedPipeClient:
    """换行分隔 JSON v1 命名管道客户端（对齐 Cpp/island-core/src/settings.cpp）。"""

    def __init__(self, pipe_name: str, connect_timeout_s: float = 12.0) -> None:
        self.pipe_name = pipe_name
        self.pipe_path = "\\\\.\\pipe\\" + pipe_name
        self.connect_timeout_s = connect_timeout_s

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        payload = (
            json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False).encode("utf-8")
            + b"\n"
        )
        return self.send_raw_line(payload, timeout_s=timeout_s)

    def request_fragmented(
        self,
        command: str,
        value: Any = None,
        chunk_size: int = 13,
        timeout_s: float = 8.0,
    ) -> dict[str, Any]:
        payload = (
            json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False).encode("utf-8")
            + b"\n"
        )
        return self.send_raw_line(payload, timeout_s=timeout_s, chunk_size=chunk_size)

    def send_raw_line(
        self,
        payload: bytes,
        timeout_s: float = 8.0,
        chunk_size: int | None = None,
    ) -> dict[str, Any]:
        deadline = time.monotonic() + self.connect_timeout_s
        last_err: OSError | None = None
        while time.monotonic() < deadline:
            try:
                with Path(self.pipe_path).open("r+b", buffering=0) as handle:
                    if chunk_size is not None and chunk_size > 0:
                        handle.writelines(
                            payload[idx : idx + chunk_size] for idx in range(0, len(payload), chunk_size)
                        )
                    else:
                        handle.write(payload)
                    return self._read_line(handle, timeout_s)
            except OSError as exc:
                last_err = exc
                time.sleep(0.12)
        raise ConnectionError(f"无法连接命名管道 {self.pipe_path}: {last_err}")

    @staticmethod
    def _read_line(handle: Any, timeout_s: float) -> dict[str, Any]:
        box: dict[str, bytes | None] = {"line": None}
        err_box: dict[str, Exception | None] = {"exc": None}

        def reader() -> None:
            buf = bytearray()
            try:
                while b"\n" not in buf:
                    chunk = handle.read(65536)
                    if not chunk:
                        break
                    buf.extend(chunk)
                    if len(buf) > 2 * 1024 * 1024:
                        break
                box["line"] = bytes(buf)
            except OSError as exc:
                err_box["exc"] = exc

        worker = threading.Thread(target=reader, daemon=True)
        worker.start()
        worker.join(timeout_s)
        if worker.is_alive():
            raise TimeoutError(f"等待命名管道响应超时（>{timeout_s:.1f}s）")
        if err_box["exc"] is not None:
            raise ConnectionError(f"读取命名管道响应失败: {err_box['exc']}") from err_box["exc"]
        raw = box["line"]
        if not raw or b"\n" not in raw:
            raise ConnectionError("命名管道对端在返回完整 JSON 行前关闭连接")
        first_line = raw.split(b"\n", 1)[0].decode("utf-8", errors="replace")
        parsed = json.loads(first_line)
        if not isinstance(parsed, dict):
            raise TypeError(f"管道返回非 JSON 对象: {parsed!r}")
        return parsed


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
    ) -> None:
        self.exe = exe
        self.data_dir = data_dir
        self.pipe_name = pipe_name
        self.startup_timeout_s = startup_timeout_s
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
                    try:
                        pipe.close()
                    except OSError:
                        return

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
                    try:
                        pipe.close()
                    except OSError:
                        pass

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
    result.record("upgrade: 规范化 IslandOpacity<=100", float(cfg.get("IslandOpacity", -1)) == 100.0, f"got={cfg.get('IslandOpacity')!r}")
    result.record("upgrade: 规范化 TopFraction<=0.95", abs(float(cfg.get("TopFraction", -1)) - 0.95) < 1e-6, f"got={cfg.get('TopFraction')!r}")
    result.record("upgrade: 规范化 CenterX<=0.95", abs(float(cfg.get("CenterX", -1)) - 0.95) < 1e-6, f"got={cfg.get('CenterX')!r}")
    if "IslandTopGap" in cfg:
        result.record("upgrade: 规范化 IslandTopGap<=24", float(cfg.get("IslandTopGap", -1)) == 24.0, f"got={cfg.get('IslandTopGap')!r}")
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

    # 空文件 (0 字节) settings.json 也必须进入只读保护态且保留原 0 字节文件
    empty_dir = work_root / "empty-settings-data"
    empty_dir.mkdir(parents=True, exist_ok=True)
    empty_path = empty_dir / "settings.json"
    empty_path.write_bytes(b"")
    pipe_empty = make_test_pipe_name("empty")
    proc_empty = ManagedIslandProcess(exe, empty_dir, pipe_empty)
    try:
        proc_empty.start()
        verify_corrupted_contract(proc_empty.client, empty_path, b"", res)
        ok_stop_e, stop_detail_e = proc_empty.graceful_stop()
        res.record("empty-settings: 优雅退出 (exit=0)", ok_stop_e, stop_detail_e)
        res.record(
            "empty-settings: 退出后 0 字节文件保持未覆写",
            empty_path.read_bytes() == b"",
            f"len={len(empty_path.read_bytes())}",
        )
    except (OSError, TimeoutError, ValueError, TypeError, RuntimeError, subprocess.SubprocessError) as exc:
        proc_empty._force_reap_after_failure()
        res.passed = False
        res.error = str(exc)
    return res


def run_process_e2e_suite(
    exe: Path,
    scenarios: list[str] | None = None,
    keep_temp: bool = False,
    expected_version: str = EXPECTED_APP_VERSION,
) -> dict[str, Any]:
    selected = scenarios or ["clean_install", "upgrade", "corrupted"]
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
    parser = argparse.ArgumentParser(description="DotIsle 5.6.4 实机 .exe 进程级三态 E2E 校验")
    parser.add_argument("--exe", type=Path, required=True, help="LyricIsland.exe 路径")
    parser.add_argument(
        "--expected-version",
        default=EXPECTED_APP_VERSION,
        help=f"期望应用版本号（默认 {EXPECTED_APP_VERSION}）",
    )
    parser.add_argument(
        "--scenarios",
        nargs="+",
        choices=["clean_install", "upgrade", "corrupted"],
        default=["clean_install", "upgrade", "corrupted"],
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
