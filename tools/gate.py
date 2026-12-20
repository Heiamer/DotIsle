#!/usr/bin/env python3
"""DotIsle 严格实机测试门禁统一入口（Python 3.11+ 标准库实现）。

规范来源：仓库根目录 `GATE.md`。

铁律：
1. 通过与否仅由进程退出码决定（0 = PASS，非 0 = FAIL）；
2. 失败即拦截（fail closed）：超时、崩溃、依赖缺失、产物缺失、跳过或部分执行均判 FAIL；
3. 连续 `--stability-runs N` 轮独立 E2E 任意 1 轮失败立即终止并判 FAIL，禁止“重跑到绿”；
4. 全程使用独立临时目录、独立 `LYRICISLAND_NATIVE_DATA` 与独立 `LYRICISLAND_TEST_PIPE`，
   结束时强制回收子进程并清理临时运行目录，仅保留 `--evidence-dir` 证据归档。
"""

from __future__ import annotations

import argparse
import ctypes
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
from typing import Any, Callable, Protocol, Sequence

REPO_ROOT = Path(__file__).resolve().parents[1]

DEFAULT_SOAK_SECONDS = 60.0
DEFAULT_SOAK_INTERVAL = 5.0
DEFAULT_STABILITY_RUNS = 3
DEFAULT_CMD_TIMEOUT_SEC = 1200.0
DEFAULT_PIPE_TIMEOUT_SEC = 8.0
DEFAULT_SHUTDOWN_TIMEOUT_SEC = 6.0

CONSENT_REVISION = "2026-11-17.1"

REQUIRED_CORE_BINARIES: tuple[str, ...] = (
    "LyricIsland.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
)

CENTER_BINARY_NAME = "LyricIsland.Center.exe"

OFFICIAL_RELEASE_BINARIES: tuple[str, ...] = (
    "LyricIsland.exe",
    CENTER_BINARY_NAME,
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
)

# 真实运行期异常/崩溃/panic 日志匹配模式（不误伤无头 CI 的 GSMTC 回退提示）
RUNTIME_ERROR_LOG_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("panic", re.compile(r"\bpanic\s*:", re.IGNORECASE)),
    ("fatal", re.compile(r"\bfatal(?:\s+error)?\s*:", re.IGNORECASE)),
    ("unhandled-exception", re.compile(r"unhandled\s+exception", re.IGNORECASE)),
    ("access-violation", re.compile(r"access\s+violation", re.IGNORECASE)),
    ("segfault", re.compile(r"segmentation\s+fault", re.IGNORECASE)),
    ("asan", re.compile(r"addresssanitizer|==\d+==\s*error", re.IGNORECASE)),
    ("runtime-error", re.compile(r"runtime\s+error\s*:", re.IGNORECASE)),
    ("assertion-failed", re.compile(r"assertion\s+failed", re.IGNORECASE)),
    ("terminate-called", re.compile(r"terminate\s+called", re.IGNORECASE)),
    ("stack-overflow", re.compile(r"stack\s+overflow", re.IGNORECASE)),
    ("settings-service-failed", re.compile(r"settings\s+service\s+or\s+final\s+save\s+failed", re.IGNORECASE)),
    ("request-failed", re.compile(r"\brequest\s+failed\s*:", re.IGNORECASE)),
    ("python-traceback", re.compile(r"traceback\s+\(most\s+recent\s+call\s+last\)", re.IGNORECASE)),
    ("error-prefix", re.compile(r"^\s*(?:\[error\]|error\s*:)", re.IGNORECASE)),
)


class ManagedProcess(Protocol):
    pid: int

    def poll(self) -> int | None: ...

    def terminate(self) -> None: ...

    def kill(self) -> None: ...

    def wait(self, timeout: float | None = None) -> int: ...


@dataclass
class CommandResult:
    exit_code: int
    stdout: str = ""
    stderr: str = ""
    timed_out: bool = False


CommandRunner = Callable[[list[str], dict[str, str], Path, float], CommandResult]
ProcessLauncher = Callable[[list[str], dict[str, str], Path, Path, Path], ManagedProcess]
PipeRequester = Callable[[str, str, Any, float], dict[str, Any]]


@dataclass
class CheckRecord:
    name: str
    command: str
    duration_sec: float
    exit_code: int
    status: str  # "PASS" | "FAIL"
    evidence_path: str
    error_summary: str = ""


@dataclass
class GateReport:
    mode: str
    passed: bool
    started_at_utc: str
    finished_at_utc: str
    total_duration_sec: float
    evidence_dir: str
    environment: dict[str, str] = field(default_factory=dict)
    checks: list[CheckRecord] = field(default_factory=list)


@dataclass
class GateOptions:
    mode: str = "full"  # "full" | "e2e-only" | "ci-e2e"
    repo_root: Path = REPO_ROOT
    runtime_dir: Path | None = None
    evidence_dir: Path | None = None
    soak_seconds: float = DEFAULT_SOAK_SECONDS
    soak_interval: float = DEFAULT_SOAK_INTERVAL
    stability_runs: int = DEFAULT_STABILITY_RUNS
    require_center: bool = False
    expect_center_gui: bool = False
    check_repo_zero_residue: bool = False
    no_cache: bool = False
    skip_windows_only: bool = False
    step_summary: Path | None = None
    cmd_timeout_sec: float = DEFAULT_CMD_TIMEOUT_SEC
    pipe_timeout_sec: float = DEFAULT_PIPE_TIMEOUT_SEC
    shutdown_timeout_sec: float = DEFAULT_SHUTDOWN_TIMEOUT_SEC


def _utc_now_iso() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _format_cmd(cmd: Sequence[str]) -> str:
    parts: list[str] = []
    for part in cmd:
        if any(ch.isspace() for ch in part) or '"' in part:
            escaped = part.replace('"', '\\"')
            parts.append(f'"{escaped}"')
        else:
            parts.append(part)
    return " ".join(parts)


def _sanitize_filename(name: str) -> str:
    return re.sub(r"[^A-Za-z0-9._-]+", "_", name).strip("_") or "check"


def _tail_summary(stdout: str, stderr: str, max_lines: int = 12, max_chars: int = 800) -> str:
    combined = "\n".join(part for part in (stderr.strip(), stdout.strip()) if part.strip())
    if not combined:
        return ""
    lines = [line.rstrip() for line in combined.splitlines() if line.strip()]
    tail = "\n".join(lines[-max_lines:])
    if len(tail) > max_chars:
        tail = "..." + tail[-(max_chars - 3) :]
    return tail


def write_consent_record(data_dir: Path) -> Path:
    """在隔离数据目录预写合法 consent.json，规避无头环境首次免责声明弹窗。"""
    data_dir.mkdir(parents=True, exist_ok=True)
    consent_path = data_dir / "consent.json"
    payload = {
        "accepted": True,
        "acceptedAtUnix": 1,
        "revision": CONSENT_REVISION,
    }
    consent_path.write_text(json.dumps(payload, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    return consent_path


def _kill_process_tree(proc: ManagedProcess, *, wait_timeout_s: float = 5.0) -> int | None:
    """在 Windows 上通过 taskkill /T /F 彻底回收进程树并等待退出。"""
    if sys.platform == "win32" and isinstance(proc, subprocess.Popen):
        try:
            subprocess.run(
                ["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10.0,
                check=False,
            )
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


def build_isolated_env(data_dir: Path, pipe_name: str, base_env: dict[str, str] | None = None) -> dict[str, str]:
    env = dict(os.environ if base_env is None else base_env)
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["DOTISLE_CENTER_IDLE_EXIT"] = "1"
    env["PYTHONUTF8"] = "1"
    env["PYTHONIOENCODING"] = "utf-8"
    return env


def default_command_runner(cmd: list[str], env: dict[str, str], cwd: Path, timeout_sec: float) -> CommandResult:
    try:
        completed = subprocess.run(
            cmd,
            cwd=str(cwd),
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_sec,
            check=False,
        )
        return CommandResult(
            exit_code=int(completed.returncode),
            stdout=completed.stdout or "",
            stderr=completed.stderr or "",
            timed_out=False,
        )
    except subprocess.TimeoutExpired as exc:
        out = (
            exc.stdout if isinstance(exc.stdout, str) else (exc.stdout.decode("utf-8", "replace") if exc.stdout else "")
        )
        err = (
            exc.stderr if isinstance(exc.stderr, str) else (exc.stderr.decode("utf-8", "replace") if exc.stderr else "")
        )
        return CommandResult(
            exit_code=124,
            stdout=out,
            stderr=f"{err}\n[GATE TIMEOUT] 命令执行超过 {timeout_sec:.1f}s 被强制终止。".strip(),
            timed_out=True,
        )
    except FileNotFoundError as exc:
        return CommandResult(
            exit_code=127,
            stdout="",
            stderr=f"[GATE MISSING TOOL] 可执行文件不存在：{exc}",
            timed_out=False,
        )
    except OSError as exc:
        return CommandResult(
            exit_code=126,
            stdout="",
            stderr=f"[GATE EXEC ERROR] 启动命令失败：{exc}",
            timed_out=False,
        )


def default_process_launcher(
    cmd: list[str],
    env: dict[str, str],
    cwd: Path,
    stdout_path: Path,
    stderr_path: Path,
) -> ManagedProcess:
    stdout_path.parent.mkdir(parents=True, exist_ok=True)
    stderr_path.parent.mkdir(parents=True, exist_ok=True)
    stdout_fh = stdout_path.open("wb")
    stderr_fh = stderr_path.open("wb")
    kwargs: dict[str, Any] = {
        "env": env,
        "cwd": str(cwd),
        "stdout": stdout_fh,
        "stderr": stderr_fh,
    }
    if sys.platform == "win32":
        kwargs["creationflags"] = getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000)
    try:
        proc = subprocess.Popen(cmd, **kwargs)
    except Exception:
        stdout_fh.close()
        stderr_fh.close()
        raise
    # 子进程已继承文件句柄，父进程侧可安全关闭
    stdout_fh.close()
    stderr_fh.close()
    return proc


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
    while True:
        if kernel.WaitNamedPipeW(pipe_path, 150):
            try:
                stream = open(pipe_path, "r+b", buffering=0)
                break
            except OSError:
                pass
        if time.monotonic() >= deadline:
            raise TimeoutError(f"无法连接 Named Pipe：{pipe_path}（命令 {command}）")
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


def scan_runtime_error_logs(text: str) -> list[str]:
    """扫描运行期日志中的真实错误/崩溃/panic 行。"""
    findings: list[str] = []
    for line_no, raw_line in enumerate(text.splitlines(), start=1):
        line = raw_line.strip()
        if not line:
            continue
        for label, pattern in RUNTIME_ERROR_LOG_PATTERNS:
            if pattern.search(line):
                findings.append(f"L{line_no} [{label}]: {line[:160]}")
                break
    return findings


def _write_check_log(logs_dir: Path, name: str, command: str, result: CommandResult) -> Path:
    logs_dir.mkdir(parents=True, exist_ok=True)
    log_path = logs_dir / f"{_sanitize_filename(name)}.log"
    content = (
        f"=== CHECK: {name} ===\n"
        f"COMMAND: {command}\n"
        f"EXIT_CODE: {result.exit_code}\n"
        f"TIMED_OUT: {result.timed_out}\n"
        f"\n--- STDOUT ---\n{result.stdout}\n"
        f"\n--- STDERR ---\n{result.stderr}\n"
    )
    log_path.write_text(content, encoding="utf-8")
    return log_path


def _run_logged_command(
    *,
    name: str,
    cmd: list[str],
    env: dict[str, str],
    cwd: Path,
    logs_dir: Path,
    evidence_dir: Path,
    timeout_sec: float,
    runner: CommandRunner,
) -> CheckRecord:
    cmd_str = _format_cmd(cmd)
    t0 = time.monotonic()
    res = runner(cmd, env, cwd, timeout_sec)
    duration = round(time.monotonic() - t0, 3)
    log_path = _write_check_log(logs_dir, name, cmd_str, res)
    rel_evidence = log_path.relative_to(evidence_dir).as_posix()
    passed = (res.exit_code == 0) and (not res.timed_out)
    err_summary = "" if passed else (_tail_summary(res.stdout, res.stderr) or f"命令退出码非零（exit={res.exit_code}）")
    return CheckRecord(
        name=name,
        command=cmd_str,
        duration_sec=duration,
        exit_code=res.exit_code,
        status="PASS" if passed else "FAIL",
        evidence_path=rel_evidence,
        error_summary=err_summary,
    )


def _check_runtime_artifacts(
    *,
    runtime_dir: Path | None,
    require_center: bool,
    logs_dir: Path,
    evidence_dir: Path,
) -> CheckRecord:
    name = "runtime-artifacts-check"
    t0 = time.monotonic()
    cmd_desc = f"verify-runtime-dir {runtime_dir}"
    errors: list[str] = []
    present: list[str] = []

    if runtime_dir is None:
        errors.append("未指定 --runtime-dir，无法定位真实运行产物目录")
    elif not runtime_dir.is_dir():
        errors.append(f"运行产物目录不存在：{runtime_dir}")
    else:
        required = OFFICIAL_RELEASE_BINARIES if require_center else REQUIRED_CORE_BINARIES
        for bin_name in required:
            p = runtime_dir / bin_name
            if not p.is_file() or p.stat().st_size == 0:
                errors.append(f"缺失或空文件：{bin_name}")
            else:
                present.append(bin_name)
        assets_dir = runtime_dir / "Assets"
        if not assets_dir.is_dir():
            errors.append("缺失必需目录：Assets/")
        else:
            present.append("Assets/")

    duration = round(time.monotonic() - t0, 3)
    ok = len(errors) == 0
    res = CommandResult(
        exit_code=0 if ok else 1,
        stdout="已核验运行产物：" + ", ".join(present) if present else "",
        stderr="\n".join(errors),
    )
    log_path = _write_check_log(logs_dir, name, cmd_desc, res)
    return CheckRecord(
        name=name,
        command=cmd_desc,
        duration_sec=duration,
        exit_code=0 if ok else 1,
        status="PASS" if ok else "FAIL",
        evidence_path=log_path.relative_to(evidence_dir).as_posix(),
        error_summary="" if ok else "; ".join(errors),
    )


def run_soak_stability_check(
    *,
    island_exe: Path,
    soak_seconds: float,
    soak_interval: float,
    pipe_timeout_sec: float,
    shutdown_timeout_sec: float,
    logs_dir: Path,
    evidence_dir: Path,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    sleep_fn: Callable[[float], None] = time.sleep,
    clock_fn: Callable[[], float] = time.monotonic,
) -> CheckRecord:
    """启动真实 LyricIsland.exe 持续观测 N 秒，定期通过 Named Pipe 探活并校验零崩溃/零错误日志。"""
    name = "soak-stability"
    cmd = [str(island_exe), "--startup"]
    cmd_str = f"{_format_cmd(cmd)} (soak={soak_seconds:.1f}s, interval={soak_interval:.1f}s)"
    t0 = clock_fn()

    logs_dir.mkdir(parents=True, exist_ok=True)
    stdout_log = logs_dir / "soak-stability.stdout.log"
    stderr_log = logs_dir / "soak-stability.stderr.log"
    summary_log = logs_dir / "soak-stability.log"

    tmp_run_dir = Path(tempfile.mkdtemp(prefix="dotisle-gate-soak-"))
    pipe_name = f"LyricIsland.Settings.test.gate.soak.{os.getpid()}.{uuid.uuid4().hex[:8]}"
    pipe_path = f"\\\\.\\pipe\\{pipe_name}"
    env = build_isolated_env(tmp_run_dir, pipe_name)
    write_consent_record(tmp_run_dir)

    proc: ManagedProcess | None = None
    probe_events: list[str] = []
    errors: list[str] = []
    exit_code = 0

    try:
        if not island_exe.is_file():
            errors.append(f"LyricIsland.exe 不存在：{island_exe}")
            exit_code = 1
        else:
            proc = launcher(cmd, env, island_exe.parent, stdout_log, stderr_log)
            probe_events.append(f"[{_utc_now_iso()}] launched pid={proc.pid} pipe={pipe_path} data={tmp_run_dir}")

            # 1. 等待初始 Named Pipe 健康就绪
            ready_deadline = clock_fn() + max(pipe_timeout_sec, 1.0)
            ready_ok = False
            last_probe_err = ""
            while True:
                early_rc = proc.poll()
                if early_rc is not None:
                    errors.append(f"Soak 启动阶段进程异常提前退出（exit={early_rc}）")
                    exit_code = early_rc if early_rc != 0 else 1
                    break
                try:
                    resp = pipe_requester(pipe_path, "state", None, min(2.0, pipe_timeout_sec))
                    if isinstance(resp, dict) and resp.get("success") is True:
                        ready_ok = True
                        probe_events.append(f"[{_utc_now_iso()}] initial state probe PASS")
                        break
                    last_probe_err = f"非预期 state 应答：{resp}"
                except Exception as exc:
                    last_probe_err = str(exc)
                if clock_fn() >= ready_deadline:
                    errors.append(f"Soak 启动等待 Named Pipe 就绪超时：{last_probe_err}")
                    exit_code = 1
                    break
                sleep_fn(0.2)

            # 2. 持续稳态观测 soak_seconds 秒，每隔 soak_interval 秒探测 Named Pipe state
            if ready_ok and not errors:
                soak_start = clock_fn()
                soak_end = soak_start + max(0.0, soak_seconds)
                interval = max(0.5, soak_interval)
                next_probe_at = soak_start + interval
                probe_count = 1

                while True:
                    now = clock_fn()
                    early_rc = proc.poll()
                    if early_rc is not None:
                        elapsed = now - soak_start
                        errors.append(f"Soak 观测第 {elapsed:.1f}s 时进程异常退出（exit={early_rc}）")
                        exit_code = early_rc if early_rc != 0 else 1
                        break

                    if now >= next_probe_at or now >= soak_end:
                        probe_count += 1
                        try:
                            resp = pipe_requester(pipe_path, "state", None, pipe_timeout_sec)
                            if not isinstance(resp, dict) or resp.get("success") is not True:
                                errors.append(f"Soak 第 {probe_count} 次 Named Pipe 探活返回异常：{resp}")
                                exit_code = 1
                                break
                            probe_events.append(
                                f"[{_utc_now_iso()}] probe #{probe_count} (+{now - soak_start:.1f}s) PASS"
                            )
                        except Exception as exc:
                            errors.append(f"Soak 第 {probe_count} 次 Named Pipe 探活失败：{exc}")
                            exit_code = 1
                            break
                        next_probe_at = now + interval

                    if now >= soak_end:
                        break

                    sleep_step = min(0.25, max(0.01, soak_end - now))
                    sleep_fn(sleep_step)

            # 3. 优雅终止（Windows 同步回收进程树）并校验零僵尸残留
            if proc is not None and proc.poll() is None:
                try:
                    if sys.platform == "win32" and isinstance(proc, subprocess.Popen):
                        term_rc = _kill_process_tree(proc, wait_timeout_s=shutdown_timeout_sec)
                        probe_events.append(f"[{_utc_now_iso()}] process tree stop completed (exit={term_rc})")
                    else:
                        proc.terminate()
                        term_rc = proc.wait(timeout=shutdown_timeout_sec)
                        probe_events.append(f"[{_utc_now_iso()}] graceful stop completed (exit={term_rc})")
                except subprocess.TimeoutExpired:
                    kill_rc = _kill_process_tree(proc, wait_timeout_s=3.0)
                    errors.append(
                        f"Soak 结束时超过 {shutdown_timeout_sec:.1f}s 未优雅退出，已强制 kill（exit={kill_rc}）"
                    )
                    exit_code = 1
                except OSError as exc:
                    errors.append(f"Soak 终止进程异常：{exc}")
                    exit_code = 1

            # 4. 扫描 stdout / stderr 异常与 panic 日志
            stderr_text = stderr_log.read_text(encoding="utf-8", errors="replace") if stderr_log.is_file() else ""
            stdout_text = stdout_log.read_text(encoding="utf-8", errors="replace") if stdout_log.is_file() else ""
            stderr_hits = scan_runtime_error_logs(stderr_text)
            stdout_hits = scan_runtime_error_logs(stdout_text)
            if stderr_hits:
                errors.append("stderr 检测到运行期异常日志：" + "; ".join(stderr_hits[:5]))
                exit_code = 1
            if stdout_hits:
                errors.append("stdout 检测到运行期异常日志：" + "; ".join(stdout_hits[:5]))
                exit_code = 1
    except Exception as exc:
        errors.append(f"Soak 执行发生未捕获异常：{exc}")
        exit_code = 1
    finally:
        if proc is not None and proc.poll() is None:
            _kill_process_tree(proc, wait_timeout_s=5.0)
        shutil.rmtree(tmp_run_dir, ignore_errors=True)

    duration = round(clock_fn() - t0, 3)
    passed = len(errors) == 0 and exit_code == 0
    if not passed and exit_code == 0:
        exit_code = 1

    log_body = (
        f"=== CHECK: {name} ===\n"
        f"COMMAND: {cmd_str}\n"
        f"PIPE: {pipe_path}\n"
        f"EXIT_CODE: {exit_code}\n"
        f"STATUS: {'PASS' if passed else 'FAIL'}\n"
        f"\n--- PROBE TIMELINE ---\n"
        + "\n".join(probe_events)
        + "\n\n--- ERRORS ---\n"
        + ("\n".join(errors) if errors else "(none)")
        + f"\n\n--- STDOUT LOG: {stdout_log.name} ---\n"
        + f"--- STDERR LOG: {stderr_log.name} ---\n"
    )
    summary_log.write_text(log_body, encoding="utf-8")

    return CheckRecord(
        name=name,
        command=cmd_str,
        duration_sec=duration,
        exit_code=exit_code,
        status="PASS" if passed else "FAIL",
        evidence_path=summary_log.relative_to(evidence_dir).as_posix(),
        error_summary="" if passed else "; ".join(errors),
    )


def _run_e2e_stability_and_soak(
    *,
    options: GateOptions,
    runtime_dir: Path,
    logs_dir: Path,
    evidence_dir: Path,
    runner: CommandRunner,
    launcher: ProcessLauncher,
    pipe_requester: PipeRequester,
    sleep_fn: Callable[[float], None],
    clock_fn: Callable[[], float],
) -> list[CheckRecord]:
    records: list[CheckRecord] = []

    artifact_rec = _check_runtime_artifacts(
        runtime_dir=runtime_dir,
        require_center=options.require_center,
        logs_dir=logs_dir,
        evidence_dir=evidence_dir,
    )
    records.append(artifact_rec)
    if artifact_rec.status != "PASS":
        return records

    island_exe = runtime_dir / "LyricIsland.exe"
    center_exe = runtime_dir / CENTER_BINARY_NAME
    e2e_script = options.repo_root / "tests" / "qa_full_e2e_gate.py"

    # 若为 e2e-only 或 full 模式，先运行一次进程级 qa_process_e2e.py
    if options.mode in ("full", "e2e-only"):
        process_e2e_script = options.repo_root / "tests" / "qa_process_e2e.py"
        proc_md = evidence_dir / "logs" / "qa-process-e2e-report.md"
        proc_json = evidence_dir / "logs" / "qa-process-e2e-report.json"
        tmp_proc_dir = Path(tempfile.mkdtemp(prefix="dotisle-gate-proc-e2e-"))
        try:
            proc_env = build_isolated_env(
                tmp_proc_dir,
                f"LyricIsland.Settings.test.gate.proce2e.{os.getpid()}.{uuid.uuid4().hex[:8]}",
            )
            proc_cmd = [
                sys.executable,
                str(process_e2e_script),
                "--exe",
                str(island_exe),
                "--build-dir",
                str(runtime_dir),
                "--repo",
                str(options.repo_root),
                "--report-md",
                str(proc_md),
                "--report-json",
                str(proc_json),
            ]
            proc_rec = _run_logged_command(
                name="process-e2e",
                cmd=proc_cmd,
                env=proc_env,
                cwd=options.repo_root,
                logs_dir=logs_dir,
                evidence_dir=evidence_dir,
                timeout_sec=options.cmd_timeout_sec,
                runner=runner,
            )
            records.append(proc_rec)
            if proc_rec.status != "PASS":
                return records
        finally:
            shutil.rmtree(tmp_proc_dir, ignore_errors=True)

    # 连续 stability_runs 轮独立关键路径全链路 E2E（任意 1 轮失败立即终止并判 FAIL）
    total_runs = max(1, int(options.stability_runs))
    for run_idx in range(1, total_runs + 1):
        round_name = f"stability-e2e-run-{run_idx}-of-{total_runs}"
        tmp_round_dir = Path(tempfile.mkdtemp(prefix=f"dotisle-gate-e2e-r{run_idx}-"))
        pipe_name = f"LyricIsland.Settings.test.gate.e2e.r{run_idx}.{os.getpid()}.{uuid.uuid4().hex[:8]}"
        round_summary_md = logs_dir / f"{round_name}-summary.md"
        try:
            round_env = build_isolated_env(tmp_round_dir, pipe_name)
            # 避免 qa_full_e2e_gate 重复写入 GITHUB_STEP_SUMMARY（由 gate.py 统一输出汇总）
            round_env["GITHUB_STEP_SUMMARY"] = ""
            cmd = [
                sys.executable,
                str(e2e_script),
                "--island-exe",
                str(island_exe),
                "--artifact-dir",
                str(runtime_dir),
                "--pipe",
                pipe_name,
                "--repo-root",
                str(options.repo_root),
                "--summary-out",
                str(round_summary_md),
            ]
            if center_exe.is_file() or options.require_center:
                cmd.extend(["--center-exe", str(center_exe)])
            if options.require_center:
                cmd.append("--require-center")
            if options.expect_center_gui:
                cmd.append("--expect-center-gui")
            if options.check_repo_zero_residue:
                cmd.append("--check-repo-zero-residue")

            rec = _run_logged_command(
                name=round_name,
                cmd=cmd,
                env=round_env,
                cwd=options.repo_root,
                logs_dir=logs_dir,
                evidence_dir=evidence_dir,
                timeout_sec=options.cmd_timeout_sec,
                runner=runner,
            )
            records.append(rec)
            if rec.status != "PASS":
                # 铁律：任意 1 轮失败立即终止并判 FAIL，禁止重跑到绿
                return records
        finally:
            shutil.rmtree(tmp_round_dir, ignore_errors=True)

    # Soak 稳态观测阶段
    if options.soak_seconds > 0:
        soak_rec = run_soak_stability_check(
            island_exe=island_exe,
            soak_seconds=options.soak_seconds,
            soak_interval=options.soak_interval,
            pipe_timeout_sec=options.pipe_timeout_sec,
            shutdown_timeout_sec=options.shutdown_timeout_sec,
            logs_dir=logs_dir,
            evidence_dir=evidence_dir,
            launcher=launcher,
            pipe_requester=pipe_requester,
            sleep_fn=sleep_fn,
            clock_fn=clock_fn,
        )
        records.append(soak_rec)

    return records


def _run_cross_platform_regressions(
    *,
    options: GateOptions,
    logs_dir: Path,
    evidence_dir: Path,
    runner: CommandRunner,
) -> list[CheckRecord]:
    records: list[CheckRecord] = []
    base_env = dict(os.environ)
    base_env["PYTHONUTF8"] = "1"
    base_env["PYTHONIOENCODING"] = "utf-8"

    sdk_env = dict(base_env)
    existing_py_path = sdk_env.get("PYTHONPATH", "")
    sdk_dir = str(options.repo_root / "sdk" / "python")
    sdk_env["PYTHONPATH"] = f"{sdk_dir}{os.pathsep}{existing_py_path}" if existing_py_path else sdk_dir

    regression_steps: list[tuple[str, list[str], dict[str, str]]] = [
        (
            "python-unittest",
            [sys.executable, "-m", "unittest", "discover", "-s", "tests", "-p", "test_*.py", "-v"],
            base_env,
        ),
        (
            "python-sdk-unittest",
            [sys.executable, "-m", "unittest", "discover", "-s", "sdk/python/tests", "-p", "test_*.py", "-v"],
            sdk_env,
        ),
        (
            "locale-parity",
            [sys.executable, "tools/check_locales.py"],
            base_env,
        ),
        (
            "ruff-check",
            ["ruff", "check", "build", "e2e", "examples/plugins", "sdk/python", "tests", "tools"],
            base_env,
        ),
        (
            "ruff-format-check",
            ["ruff", "format", "--check", "build", "e2e", "examples/plugins", "sdk/python", "tests", "tools"],
            base_env,
        ),
    ]

    for name, cmd, env in regression_steps:
        records.append(
            _run_logged_command(
                name=name,
                cmd=cmd,
                env=env,
                cwd=options.repo_root,
                logs_dir=logs_dir,
                evidence_dir=evidence_dir,
                timeout_sec=options.cmd_timeout_sec,
                runner=runner,
            )
        )

    # C++ clang-format 检查
    cpp_files_res = runner(
        ["git", "ls-files", "Cpp/island-core/src", "Cpp/island-core/include", "Cpp/island-core/tests"],
        base_env,
        options.repo_root,
        60.0,
    )
    cpp_files = [
        line.strip()
        for line in cpp_files_res.stdout.splitlines()
        if re.search(r"\.(?:c|cc|cpp|cxx|h|hh|hpp|hxx)$", line.strip(), re.IGNORECASE)
    ]
    if cpp_files_res.exit_code != 0 or not cpp_files:
        log_path = _write_check_log(logs_dir, "clang-format-check", "git ls-files Cpp/island-core", cpp_files_res)
        records.append(
            CheckRecord(
                name="clang-format-check",
                command="git ls-files Cpp/island-core",
                duration_sec=0.0,
                exit_code=cpp_files_res.exit_code or 1,
                status="FAIL",
                evidence_path=log_path.relative_to(evidence_dir).as_posix(),
                error_summary="无法枚举 C++ 源文件列表用于 clang-format 检查",
            )
        )
    else:
        records.append(
            _run_logged_command(
                name="clang-format-check",
                cmd=["clang-format", "--style=file", "--dry-run", "--Werror", *cpp_files],
                env=base_env,
                cwd=options.repo_root,
                logs_dir=logs_dir,
                evidence_dir=evidence_dir,
                timeout_sec=options.cmd_timeout_sec,
                runner=runner,
            )
        )

    return records


def _run_windows_clean_build_and_tests(
    *,
    options: GateOptions,
    build_root: Path,
    runtime_dir: Path,
    logs_dir: Path,
    evidence_dir: Path,
    runner: CommandRunner,
) -> list[CheckRecord]:
    records: list[CheckRecord] = []
    build_env = dict(os.environ)
    build_env["PYTHONUTF8"] = "1"
    build_env["PYTHONIOENCODING"] = "utf-8"

    cpp_src = options.repo_root / "Cpp" / "island-core"
    cpp_bld = build_root / "cpp-build"

    cmake_cfg_cmd = [
        "cmake",
        "-S",
        str(cpp_src),
        "-B",
        str(cpp_bld),
        "-G",
        "Ninja Multi-Config",
        "-DCMAKE_C_COMPILER=cl",
        "-DCMAKE_CXX_COMPILER=cl",
    ]
    if options.no_cache:
        build_env.pop("SCCACHE_DIR", None)
        cmake_cfg_cmd.extend(
            [
                "-DCMAKE_C_COMPILER_LAUNCHER=",
                "-DCMAKE_CXX_COMPILER_LAUNCHER=",
            ]
        )

    cfg_rec = _run_logged_command(
        name="cpp-cmake-configure",
        cmd=cmake_cfg_cmd,
        env=build_env,
        cwd=options.repo_root,
        logs_dir=logs_dir,
        evidence_dir=evidence_dir,
        timeout_sec=options.cmd_timeout_sec,
        runner=runner,
    )
    records.append(cfg_rec)
    if cfg_rec.status != "PASS":
        return records

    bld_rec = _run_logged_command(
        name="cpp-cmake-build-release",
        cmd=["cmake", "--build", str(cpp_bld), "--config", "Release"],
        env=build_env,
        cwd=options.repo_root,
        logs_dir=logs_dir,
        evidence_dir=evidence_dir,
        timeout_sec=options.cmd_timeout_sec,
        runner=runner,
    )
    records.append(bld_rec)
    if bld_rec.status != "PASS":
        return records

    ctest_rec = _run_logged_command(
        name="cpp-ctest-all",
        cmd=["ctest", "--test-dir", str(cpp_bld), "-C", "Release", "--output-on-failure", "--verbose"],
        env=build_env,
        cwd=options.repo_root,
        logs_dir=logs_dir,
        evidence_dir=evidence_dir,
        timeout_sec=options.cmd_timeout_sec,
        runner=runner,
    )
    records.append(ctest_rec)

    install_rec = _run_logged_command(
        name="cpp-cmake-install",
        cmd=["cmake", "--install", str(cpp_bld), "--config", "Release", "--prefix", str(runtime_dir)],
        env=build_env,
        cwd=options.repo_root,
        logs_dir=logs_dir,
        evidence_dir=evidence_dir,
        timeout_sec=options.cmd_timeout_sec,
        runner=runner,
    )
    records.append(install_rec)

    # Go 控制中心干净构建与全量测试
    go_dir = options.repo_root / "Go" / "settings-center"
    go_env = dict(build_env)
    if options.no_cache:
        go_env["GOCACHE"] = str(build_root / "go-build-cache")
        go_env["GOMODCACHE"] = str(build_root / "go-mod-cache")
    mod_file = build_root / "dotisle-center" / "center.mod"
    mod_file.parent.mkdir(parents=True, exist_ok=True)
    center_dst = runtime_dir / CENTER_BINARY_NAME

    patch_rec = _run_logged_command(
        name="go-mygo-patch",
        cmd=["go", "run", "./cmd/mygo-patch", "-go", "go", "-out", str(mod_file)],
        env=go_env,
        cwd=go_dir,
        logs_dir=logs_dir,
        evidence_dir=evidence_dir,
        timeout_sec=options.cmd_timeout_sec,
        runner=runner,
    )
    records.append(patch_rec)
    if patch_rec.status != "PASS":
        return records

    build_flags = [f"-modfile={mod_file}", "-tags=dotisle_mygo_fontfile"]
    records.append(
        _run_logged_command(
            name="go-vet",
            cmd=["go", "vet", *build_flags, "./..."],
            env=go_env,
            cwd=go_dir,
            logs_dir=logs_dir,
            evidence_dir=evidence_dir,
            timeout_sec=options.cmd_timeout_sec,
            runner=runner,
        )
    )
    records.append(
        _run_logged_command(
            name="go-build-center",
            cmd=[
                "go",
                "build",
                *build_flags,
                "-trimpath",
                "-ldflags",
                "-s -w -H=windowsgui",
                "-o",
                str(center_dst),
                ".",
            ],
            env=go_env,
            cwd=go_dir,
            logs_dir=logs_dir,
            evidence_dir=evidence_dir,
            timeout_sec=options.cmd_timeout_sec,
            runner=runner,
        )
    )
    records.append(
        _run_logged_command(
            name="go-test-all",
            cmd=["go", "test", *build_flags, "-count=1", "-timeout=120s", "./..."],
            env=go_env,
            cwd=go_dir,
            logs_dir=logs_dir,
            evidence_dir=evidence_dir,
            timeout_sec=options.cmd_timeout_sec,
            runner=runner,
        )
    )
    return records


def render_markdown_report(report: GateReport) -> str:
    verdict = "PASSED（门禁全部通过，退出码 0）" if report.passed else "FAILED（门禁阻断，退出码非 0）"
    passed_cnt = sum(1 for c in report.checks if c.status == "PASS")
    failed_cnt = sum(1 for c in report.checks if c.status != "PASS")
    lines: list[str] = [
        "## DotIsle 严格实机测试门禁报告",
        "",
        f"- **门禁结论**: {verdict}",
        f"- **运行模式**: `{report.mode}`",
        f"- **统计**: 通过 `{passed_cnt}` / 失败 `{failed_cnt}` / 总计 `{len(report.checks)}`",
        f"- **总耗时**: `{report.total_duration_sec:.2f}s`",
        f"- **时间窗口 (UTC)**: `{report.started_at_utc}` -> `{report.finished_at_utc}`",
        f"- **证据目录**: `{report.evidence_dir}`",
        "",
        "### 执行环境",
        "",
    ]
    for k, v in report.environment.items():
        lines.append(f"- **{k}**: `{v}`")

    lines.extend(
        [
            "",
            "### 逐项门禁结果",
            "",
            "| 检查项 | 状态 | 退出码 | 耗时 (s) | 证据路径 | 失败摘要 |",
            "| --- | --- | ---: | ---: | --- | --- |",
        ]
    )
    for rec in report.checks:
        summary = (rec.error_summary or "-").replace("|", "\\|").replace("\n", " ")
        if len(summary) > 160:
            summary = summary[:157] + "..."
        lines.append(
            f"| `{rec.name}` | **{rec.status}** | `{rec.exit_code}` | {rec.duration_sec:.2f} "
            f"| `{rec.evidence_path}` | {summary} |"
        )

    failed_recs = [c for c in report.checks if c.status != "PASS"]
    if failed_recs:
        lines.extend(["", "### 失败项详细摘要", ""])
        for rec in failed_recs:
            lines.append(f"#### `{rec.name}` (exit={rec.exit_code})")
            lines.append(f"- **命令**: `{rec.command}`")
            lines.append(f"- **证据文件**: `{rec.evidence_path}`")
            if rec.error_summary:
                lines.append("```text")
                lines.append(rec.error_summary)
                lines.append("```")
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def write_report_artifacts(
    report: GateReport, evidence_dir: Path, step_summary: Path | None = None
) -> tuple[Path, Path]:
    evidence_dir.mkdir(parents=True, exist_ok=True)
    json_path = evidence_dir / "gate-report.json"
    md_path = evidence_dir / "gate-report.md"

    payload = {
        "mode": report.mode,
        "passed": report.passed,
        "started_at_utc": report.started_at_utc,
        "finished_at_utc": report.finished_at_utc,
        "total_duration_sec": report.total_duration_sec,
        "evidence_dir": report.evidence_dir,
        "environment": report.environment,
        "checks": [asdict(c) for c in report.checks],
    }
    json_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    md_text = render_markdown_report(report)
    md_path.write_text(md_text, encoding="utf-8")

    if step_summary is not None:
        step_summary.parent.mkdir(parents=True, exist_ok=True)
        with step_summary.open("a", encoding="utf-8") as fh:
            fh.write(md_text)
            if not md_text.endswith("\n"):
                fh.write("\n")

    return json_path, md_path


def run_gate(
    options: GateOptions,
    *,
    runner: CommandRunner = default_command_runner,
    launcher: ProcessLauncher = default_process_launcher,
    pipe_requester: PipeRequester = default_pipe_request,
    sleep_fn: Callable[[float], None] = time.sleep,
    clock_fn: Callable[[], float] = time.monotonic,
    platform_name: str | None = None,
) -> GateReport:
    started_at = _utc_now_iso()
    t0 = clock_fn()
    effective_platform = platform_name if platform_name is not None else sys.platform

    if options.evidence_dir is not None:
        evidence_dir = options.evidence_dir.resolve()
    else:
        stamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S")
        evidence_dir = (options.repo_root / "validation" / "gate-evidence" / f"gate-{stamp}").resolve()
    evidence_dir.mkdir(parents=True, exist_ok=True)
    logs_dir = evidence_dir / "logs"
    logs_dir.mkdir(parents=True, exist_ok=True)

    checks: list[CheckRecord] = []

    if options.stability_runs < 1:
        log_path = _write_check_log(
            logs_dir,
            "gate-config-validation",
            f"--stability-runs {options.stability_runs}",
            CommandResult(exit_code=2, stderr="--stability-runs 必须 >= 1"),
        )
        checks.append(
            CheckRecord(
                name="gate-config-validation",
                command=f"--stability-runs {options.stability_runs}",
                duration_sec=0.0,
                exit_code=2,
                status="FAIL",
                evidence_path=log_path.relative_to(evidence_dir).as_posix(),
                error_summary="--stability-runs 必须 >= 1",
            )
        )
    elif options.mode in ("ci-e2e", "e2e-only"):
        if options.runtime_dir is None:
            checks.append(
                _check_runtime_artifacts(
                    runtime_dir=None,
                    require_center=options.require_center,
                    logs_dir=logs_dir,
                    evidence_dir=evidence_dir,
                )
            )
        else:
            checks.extend(
                _run_e2e_stability_and_soak(
                    options=options,
                    runtime_dir=options.runtime_dir.resolve(),
                    logs_dir=logs_dir,
                    evidence_dir=evidence_dir,
                    runner=runner,
                    launcher=launcher,
                    pipe_requester=pipe_requester,
                    sleep_fn=sleep_fn,
                    clock_fn=clock_fn,
                )
            )
    elif options.mode == "full":
        checks.extend(
            _run_cross_platform_regressions(
                options=options,
                logs_dir=logs_dir,
                evidence_dir=evidence_dir,
                runner=runner,
            )
        )

        is_windows = effective_platform == "win32"
        if not is_windows:
            if not options.skip_windows_only:
                msg = (
                    "fail-closed: full 模式要求在 Windows 实机环境执行 C++/Go 干净构建、CTest、实机 E2E 与 Soak；"
                    "当前平台非 Windows，且未指定 --skip-windows-only（仅限 Linux 脚本自测）。"
                )
                log_path = _write_check_log(
                    logs_dir,
                    "windows-real-machine-required",
                    "platform-check",
                    CommandResult(exit_code=1, stderr=msg),
                )
                checks.append(
                    CheckRecord(
                        name="windows-real-machine-required",
                        command="platform-check",
                        duration_sec=0.0,
                        exit_code=1,
                        status="FAIL",
                        evidence_path=log_path.relative_to(evidence_dir).as_posix(),
                        error_summary=msg,
                    )
                )
        else:
            tmp_build_root = Path(tempfile.mkdtemp(prefix="dotisle-gate-build-"))
            try:
                runtime_dir = options.runtime_dir.resolve() if options.runtime_dir else (tmp_build_root / "runtime")
                runtime_dir.mkdir(parents=True, exist_ok=True)
                win_build_checks = _run_windows_clean_build_and_tests(
                    options=options,
                    build_root=tmp_build_root,
                    runtime_dir=runtime_dir,
                    logs_dir=logs_dir,
                    evidence_dir=evidence_dir,
                    runner=runner,
                )
                checks.extend(win_build_checks)
                if all(c.status == "PASS" for c in win_build_checks):
                    checks.extend(
                        _run_e2e_stability_and_soak(
                            options=options,
                            runtime_dir=runtime_dir,
                            logs_dir=logs_dir,
                            evidence_dir=evidence_dir,
                            runner=runner,
                            launcher=launcher,
                            pipe_requester=pipe_requester,
                            sleep_fn=sleep_fn,
                            clock_fn=clock_fn,
                        )
                    )
            finally:
                shutil.rmtree(tmp_build_root, ignore_errors=True)
    else:
        msg = f"未知门禁模式：{options.mode}"
        log_path = _write_check_log(
            logs_dir,
            "gate-mode-validation",
            f"--mode {options.mode}",
            CommandResult(exit_code=2, stderr=msg),
        )
        checks.append(
            CheckRecord(
                name="gate-mode-validation",
                command=f"--mode {options.mode}",
                duration_sec=0.0,
                exit_code=2,
                status="FAIL",
                evidence_path=log_path.relative_to(evidence_dir).as_posix(),
                error_summary=msg,
            )
        )

    finished_at = _utc_now_iso()
    total_duration = round(clock_fn() - t0, 3)
    passed = len(checks) > 0 and all(c.status == "PASS" and c.exit_code == 0 for c in checks)

    env_info = {
        "平台": f"{platform.system()} {platform.release()} ({platform.machine()})",
        "Python": platform.python_version(),
        "模式": options.mode,
        "Stability Runs": str(options.stability_runs),
        "Soak Seconds": f"{options.soak_seconds:.1f}s",
        "No Cache": str(options.no_cache),
        "Expect Center GUI": str(options.expect_center_gui),
        "Skip Windows Only (Self-Test)": str(options.skip_windows_only),
    }

    report = GateReport(
        mode=options.mode,
        passed=passed,
        started_at_utc=started_at,
        finished_at_utc=finished_at,
        total_duration_sec=total_duration,
        evidence_dir=str(evidence_dir),
        environment=env_info,
        checks=checks,
    )
    write_report_artifacts(report, evidence_dir, step_summary=options.step_summary)
    return report


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 严格实机测试门禁统一入口（GATE.md）")
    parser.add_argument(
        "--mode",
        choices=("full", "e2e-only", "ci-e2e"),
        default="full",
        help="执行模式：full（默认全量 9 项标准）、e2e-only（实机 E2E+Soak）、ci-e2e（CI 复用干净产物执行 E2E+Soak+3次连跑）",
    )
    parser.add_argument("--runtime-dir", type=Path, default=None, help="已合并的运行产物目录路径")
    parser.add_argument(
        "--evidence-dir", type=Path, default=None, help="证据归档输出目录（生成 gate-report.json/md 与 logs/）"
    )
    parser.add_argument("--soak-seconds", type=float, default=DEFAULT_SOAK_SECONDS, help="Soak 稳态观测秒数（默认 60）")
    parser.add_argument(
        "--soak-interval", type=float, default=DEFAULT_SOAK_INTERVAL, help="Soak Named Pipe 探活间隔秒数（默认 5）"
    )
    parser.add_argument(
        "--stability-runs",
        type=int,
        default=DEFAULT_STABILITY_RUNS,
        help="关键路径 E2E 连续独立运行轮次（默认 3；任意 1 轮失败立即终止并判红）",
    )
    parser.add_argument(
        "--require-center", action="store_true", help="强制要求 LyricIsland.Center.exe 存在并参与双进程联调"
    )
    parser.add_argument(
        "--expect-center-gui", action="store_true", help="强制要求控制中心 --page 路由以 GUI 驻留模式运行"
    )
    parser.add_argument("--check-repo-zero-residue", action="store_true", help="启用仓库源码/构建/CI 零历史残留扫描")
    parser.add_argument("--no-cache", action="store_true", help="禁用 sccache 并隔离 Go 缓存执行干净构建")
    parser.add_argument(
        "--skip-windows-only",
        action="store_true",
        help="仅用于 Linux 沙盒脚本自测时跳过 Windows 专属步骤；正式门禁默认绝不跳过任何项",
    )
    parser.add_argument("--repo-root", type=Path, default=REPO_ROOT, help="仓库根目录")
    parser.add_argument(
        "--step-summary", type=Path, default=None, help="可选：追加写入 Markdown 摘要的路径（如 GITHUB_STEP_SUMMARY）"
    )
    parser.add_argument("--cmd-timeout-seconds", type=float, default=DEFAULT_CMD_TIMEOUT_SEC, help="单个子命令超时秒数")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)
    options = GateOptions(
        mode=args.mode,
        repo_root=args.repo_root.resolve(),
        runtime_dir=args.runtime_dir,
        evidence_dir=args.evidence_dir,
        soak_seconds=args.soak_seconds,
        soak_interval=args.soak_interval,
        stability_runs=args.stability_runs,
        require_center=args.require_center,
        expect_center_gui=args.expect_center_gui,
        check_repo_zero_residue=args.check_repo_zero_residue,
        no_cache=args.no_cache,
        skip_windows_only=args.skip_windows_only,
        step_summary=args.step_summary,
        cmd_timeout_sec=args.cmd_timeout_seconds,
    )

    report = run_gate(options)
    md = render_markdown_report(report)
    sys.stdout.write(md)

    if not report.passed:
        failed = [c for c in report.checks if c.status != "PASS"]
        sys.stderr.write(f"\n[GATE FAILED] 共 {len(failed)}/{len(report.checks)} 项门禁未通过：\n")
        for rec in failed:
            sys.stderr.write(
                f"  - {rec.name} (exit={rec.exit_code}) | cmd={rec.command}\n    evidence={rec.evidence_path}\n"
            )
            if rec.error_summary:
                sys.stderr.write(f"    summary={rec.error_summary}\n")
        return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
