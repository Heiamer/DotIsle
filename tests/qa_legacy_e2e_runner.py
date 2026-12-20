#!/usr/bin/env python3
"""Batch 1 + Batch 2 老旧实机测试脚本统一调度器与防误判失败归因引擎（纯 Python 标准库）。

核心职责：
1. 在隔离的临时数据与报告目录下依次调度 Batch 1（10 支）+ Batch 2（7 支）共 17 支 Category A 实机验证/基准脚本；
2. 对每个子脚本保留完整 stdout、stderr、退出码、耗时与命令行，落盘至
   `<evidence_dir>/legacy-e2e/<case_id>.log`；
3. 严格执行失败归因（防误判机制），明确区分：
   - `[SCRIPT/ADAPTATION_ERROR]`：Python `Traceback` 伴随 `SyntaxError`/`IndentationError`/
     `ImportError`/`ModuleNotFoundError`/`TypeError`/`AttributeError`/`NameError`/
     `FileNotFoundError`，`argparse` 参数错误（退出码 2），或脚本/工具缺失（退出码 127）；
   - `[APP_DEFECT]`：`.exe` 崩溃/非零退出、Named Pipe 连接/超时/协议错误、ASan/panic/fatal
     日志、`#32770` 错误弹窗、UIA/数值/性能预算 `AssertionError`/`TimeoutError` 或其他运行期缺陷；
4. 零静默跳过，失败即硬阻断 PR。
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Sequence

REPO_ROOT = Path(__file__).resolve().parents[1]

ATTRIBUTION_NONE = "NONE"
ATTRIBUTION_SCRIPT_ERROR = "SCRIPT/ADAPTATION_ERROR"
ATTRIBUTION_APP_DEFECT = "APP_DEFECT"

DEFAULT_CASE_TIMEOUT_S = 180.0

_TRACEBACK_RE = re.compile(r"Traceback \(most recent call last\):", re.IGNORECASE)
_SCRIPT_ERROR_EXCEPTIONS_RE = re.compile(
    r"\b(?:SyntaxError|IndentationError|TabError|ImportError|ModuleNotFoundError|"
    r"TypeError|AttributeError|NameError|FileNotFoundError)\s*:",
)
_ARGPARSE_USAGE_RE = re.compile(
    r"(?:^|\n)usage:\s+|unrecognized arguments:|the following arguments are required:|"
    r"error:\s+argument\s+|invalid\s+\w+\s+value:",
    re.IGNORECASE,
)

_APP_DEFECT_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    (
        "exe-crash-or-exit",
        re.compile(
            r"Native process exited|0xC000[0-9A-Fa-f]{4}|0x8000[0-9A-Fa-f]{4}|"
            r"STATUS_ACCESS_VIOLATION|STATUS_STACK_BUFFER_OVERRUN|exited prematurely",
            re.IGNORECASE,
        ),
    ),
    (
        "named-pipe-error",
        re.compile(
            r"Cannot connect to test pipe|Pipe response timed out|Native test pipe did not start|"
            r"PeekNamedPipe|WaitNamedPipe|Named Pipe|BrokenPipeError",
            re.IGNORECASE,
        ),
    ),
    (
        "asan-panic-fatal",
        re.compile(
            r"AddressSanitizer|==\d+==\s*ERROR|\bpanic\s*:|\bfatal(?:\s+error)?\s*:|"
            r"Unhandled exception|Access violation|Segmentation fault|terminate called",
            re.IGNORECASE,
        ),
    ),
    (
        "dialog-32770",
        re.compile(r"#32770", re.IGNORECASE),
    ),
    (
        "assertion-or-budget-timeout",
        re.compile(
            r"\bAssertionError\b|\bTimeoutError\b|Timed out:|timed out|budget exceeded|"
            r"UIA|window unloaded|renderer was not released",
            re.IGNORECASE,
        ),
    ),
)


@dataclass(frozen=True)
class FailureAttribution:
    """子脚本失败归因结果。"""

    category: str  # "NONE" | "SCRIPT/ADAPTATION_ERROR" | "APP_DEFECT"
    reason: str
    matched_patterns: tuple[str, ...] = ()

    @property
    def tag(self) -> str:
        if self.category == ATTRIBUTION_NONE:
            return "[PASS]"
        return f"[{self.category}]"


@dataclass(frozen=True)
class LegacyCaseSpec:
    """单个 Batch 1 老旧实机测试脚本规格定义。"""

    case_id: str
    script_rel: str
    description: str
    timeout_s: float = DEFAULT_CASE_TIMEOUT_S


@dataclass
class SubprocessOutcome:
    """子进程执行原始结果（便于跨平台单测注入 mock）。"""

    returncode: int
    stdout: str = ""
    stderr: str = ""
    duration_s: float = 0.0
    timed_out: bool = False


CommandExecutor = Callable[[list[str], dict[str, str], Path, float], SubprocessOutcome]


@dataclass
class LegacyCaseRunResult:
    """单个 Batch 1 脚本的完整调度结果与归因证据。"""

    case_id: str
    script_rel: str
    passed: bool
    returncode: int
    duration_s: float
    attribution: FailureAttribution
    log_path: Path | None = None
    command: list[str] = field(default_factory=list)
    detail: str = ""


BATCH1_LEGACY_CASES: tuple[LegacyCaseSpec, ...] = (
    LegacyCaseSpec(
        case_id="legacy-verify-update-sources",
        script_rel="tests/verify_update_sources.py",
        description="更新源切换与重启持久化实机校验",
        timeout_s=120.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-pomodoro",
        script_rel="tests/verify_pomodoro.py",
        description="番茄钟延迟 Tick、正计时与工作流持久化实机校验",
        timeout_s=180.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-fullscreen-auto-hide",
        script_rel="tests/verify_fullscreen_auto_hide.py",
        description="全屏自动隐藏、GPU 释放与恢复实机校验",
        timeout_s=150.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-center-tray-lifecycle",
        script_rel="tests/verify_center_tray_lifecycle.py",
        description="控制中心托盘驻留、草稿保活与微件宿主生命周期实机校验",
        timeout_s=150.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-unified-center",
        script_rel="tests/verify_unified_center.py",
        description="统一 Go 控制中心、桌面微件画布与进程隔离实机校验",
        timeout_s=180.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-relay-balance",
        script_rel="tests/verify_relay_balance.py",
        description="中转站 USD/CNY/积分余额提醒与持久化实机校验",
        timeout_s=180.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-data-sources",
        script_rel="tests/verify_data_sources.py",
        description="模块 ABI 与本地数据源（通知/用机时长/待办/插件）实机校验",
        timeout_s=150.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-antigravity-quota",
        script_rel="tests/verify_antigravity_quota.py",
        description="Antigravity 本机守护进程额度读取实机校验",
        timeout_s=120.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-benchmark-center",
        script_rel="tests/benchmark_center.py",
        description="控制中心单运行时启动延迟与稳态资源预算校验",
        timeout_s=180.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-benchmark-idle-reminders",
        script_rel="tests/benchmark_idle_reminders.py",
        description="空闲提醒稳态 CPU/内存与渲染器回收预算校验",
        timeout_s=180.0,
    ),
)

BATCH2_LEGACY_CASES: tuple[LegacyCaseSpec, ...] = (
    LegacyCaseSpec(
        case_id="legacy-verify-progress-preview",
        script_rel="tests/verify_progress_preview.py",
        description="8 种进度条样式与 16 种滑块样式原生预览渲染校验",
        timeout_s=120.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-gesture-practice",
        script_rel="tests/verify_gesture_practice.py",
        description="手势实操状态机、DotIsle.Core.Poc 窗口与重启持久化校验",
        timeout_s=120.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-visual-regressions",
        script_rel="tests/verify_visual_regressions.py",
        description="自定义布局无跳变预览、滑块白名单与发光开关持久化校验",
        timeout_s=120.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-reminder-plugins",
        script_rel="tests/verify_reminder_plugins.py",
        description="久坐/喝水提醒插件配置校验、饮水记录与重启持久化校验",
        timeout_s=120.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-resident",
        script_rel="tests/verify_resident.py",
        description="常驻模式 Classic/Mini 切换、计时器与通知交接实机校验",
        timeout_s=150.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-memory-budget",
        script_rel="tests/verify_memory_budget.py",
        description="灵动岛与 Go 控制中心多路由内存预算及 WM_CLOSE 干净退出校验",
        timeout_s=180.0,
    ),
    LegacyCaseSpec(
        case_id="legacy-verify-messages-and-mail",
        script_rel="tests/verify_messages_and_mail.py",
        description="邮箱验证码隐私隔离、通知暂停恢复与微信提示确认持久化校验",
        timeout_s=120.0,
    ),
)

ALL_LEGACY_CASES: tuple[LegacyCaseSpec, ...] = BATCH1_LEGACY_CASES + BATCH2_LEGACY_CASES


def classify_failure(
    returncode: int,
    stdout: str,
    stderr: str,
    *,
    timed_out: bool = False,
    missing_script: bool = False,
    missing_dependency: str = "",
) -> FailureAttribution:
    """根据退出码与 stdout/stderr 严格归因 `[SCRIPT/ADAPTATION_ERROR]` vs `[APP_DEFECT]`。"""
    if returncode == 0 and not timed_out and not missing_script and not missing_dependency:
        return FailureAttribution(category=ATTRIBUTION_NONE, reason="子脚本执行成功 (exit=0)")

    if missing_script:
        return FailureAttribution(
            category=ATTRIBUTION_SCRIPT_ERROR,
            reason="测试脚本文件不存在或无法定位",
            matched_patterns=("missing-script",),
        )

    if missing_dependency:
        return FailureAttribution(
            category=ATTRIBUTION_SCRIPT_ERROR,
            reason=f"运行环境缺少脚本依赖工具：{missing_dependency}",
            matched_patterns=("missing-dependency",),
        )

    combined = "\n".join(part for part in (stderr or "", stdout or "") if part)

    if timed_out:
        return FailureAttribution(
            category=ATTRIBUTION_APP_DEFECT,
            reason="子脚本执行超时（疑似应用进程挂起、管道无响应或窗口未就绪）",
            matched_patterns=("subprocess-timeout",),
        )

    # 1. argparse 传参错误（退出码 2 且 stderr 包含 usage / error）
    if returncode == 2 and _ARGPARSE_USAGE_RE.search(stderr or combined):
        return FailureAttribution(
            category=ATTRIBUTION_SCRIPT_ERROR,
            reason="argparse CLI 参数解析失败 (exit=2)，属于脚本/调度器参数适配问题",
            matched_patterns=("argparse-exit-2",),
        )

    # 2. 缺失可执行文件 (exit=127)
    if returncode == 127:
        return FailureAttribution(
            category=ATTRIBUTION_SCRIPT_ERROR,
            reason="命令或解释器未找到 (exit=127)",
            matched_patterns=("command-not-found-127",),
        )

    # 3. Python Traceback 伴随脚本/适配级异常（优先判 SCRIPT/ADAPTATION_ERROR，防误判为产品缺陷）
    has_traceback = bool(_TRACEBACK_RE.search(combined))
    script_exc_matches = _SCRIPT_ERROR_EXCEPTIONS_RE.findall(combined)
    if has_traceback and script_exc_matches:
        unique_excs = tuple(dict.fromkeys(m.rstrip(":").strip() for m in script_exc_matches))
        return FailureAttribution(
            category=ATTRIBUTION_SCRIPT_ERROR,
            reason=f"Python Traceback 伴随脚本/适配异常 ({', '.join(unique_excs)})",
            matched_patterns=("python-traceback", *unique_excs),
        )

    # 4. 明确的应用本体缺陷特征（崩溃/Pipe/ASan/panic/#32770/断言/超时）
    app_hits: list[str] = []
    for label, pattern in _APP_DEFECT_PATTERNS:
        if pattern.search(combined):
            app_hits.append(label)
    if app_hits:
        return FailureAttribution(
            category=ATTRIBUTION_APP_DEFECT,
            reason=f"命中应用运行期缺陷特征 ({', '.join(app_hits)}, exit={returncode})",
            matched_patterns=tuple(app_hits),
        )

    # 5. 无 Traceback 但出现 SyntaxError/ImportError 等脚本错误
    if script_exc_matches:
        unique_excs = tuple(dict.fromkeys(m.rstrip(":").strip() for m in script_exc_matches))
        return FailureAttribution(
            category=ATTRIBUTION_SCRIPT_ERROR,
            reason=f"检测到脚本语法或导入错误 ({', '.join(unique_excs)})",
            matched_patterns=unique_excs,
        )

    # 6. 兜底 fail-closed：非零退出一律归类为应用缺陷
    return FailureAttribution(
        category=ATTRIBUTION_APP_DEFECT,
        reason=f"子脚本返回非零退出码 (exit={returncode})，按应用缺陷阻断",
        matched_patterns=(f"exit-{returncode}",),
    )


def build_case_command(
    spec: LegacyCaseSpec,
    *,
    runtime_dir: Path,
    scratch_dir: Path,
    report_path: Path,
    repo_root: Path = REPO_ROOT,
    python_exe: str = sys.executable,
    node_exe: str | None = None,
    holder_exe: str | None = None,
) -> tuple[list[str], str]:
    """为 Batch 1 各个脚本构造精确的 CLI 命令。返回 (cmd, missing_dependency_note)。"""
    script_path = repo_root / spec.script_rel
    cid = spec.case_id

    if cid == "legacy-verify-update-sources":
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--scratch",
            str(scratch_dir),
            "--report",
            str(report_path),
        ], ""

    if cid == "legacy-verify-pomodoro":
        return [
            python_exe,
            str(script_path),
            str(runtime_dir),
            "--scratch",
            str(scratch_dir),
            "--report",
            str(report_path),
        ], ""

    if cid in (
        "legacy-verify-fullscreen-auto-hide",
        "legacy-verify-center-tray-lifecycle",
        "legacy-verify-relay-balance",
    ):
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--report",
            str(report_path),
        ], ""

    if cid == "legacy-verify-unified-center":
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--scratch",
            str(scratch_dir),
            "--report",
            str(report_path),
        ], ""

    if cid == "legacy-verify-data-sources":
        return [
            python_exe,
            str(script_path),
            "--binary-dir",
            str(runtime_dir),
            "--report",
            str(report_path),
        ], ""

    if cid == "legacy-verify-antigravity-quota":
        resolved_node = node_exe if node_exe is not None else shutil.which("node")
        resolved_holder = holder_exe if holder_exe is not None else python_exe
        if not resolved_node:
            return [], "node (shutil.which('node') 返回空)"
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--node",
            str(resolved_node),
            "--holder",
            str(resolved_holder),
            "--report",
            str(report_path),
        ], ""

    if cid == "legacy-benchmark-center":
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--report",
            str(report_path),
            "--seconds",
            "3",
            "--runs",
            "1",
            "--max-first-window-ms",
            "15000",
        ], ""

    if cid == "legacy-benchmark-idle-reminders":
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--report",
            str(report_path),
            "--seconds",
            "4",
            "--runs",
            "1",
            "--warmup-seconds",
            "3",
            "--post-wait-seconds",
            "8",
        ], ""

    if cid == "legacy-verify-progress-preview":
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--scratch",
            str(scratch_dir),
            "--report",
            str(report_path),
        ], ""

    if cid in (
        "legacy-verify-gesture-practice",
        "legacy-verify-visual-regressions",
        "legacy-verify-reminder-plugins",
        "legacy-verify-resident",
        "legacy-verify-messages-and-mail",
    ):
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--report",
            str(report_path),
        ], ""

    if cid == "legacy-verify-memory-budget":
        return [
            python_exe,
            str(script_path),
            "--runtime",
            str(runtime_dir),
            "--report",
            str(report_path),
            "--sample-seconds",
            "1.0",
            "--pages",
            "overview",
            "island",
            "widgets",
            "about",
            "--enforce",
        ], ""

    raise ValueError(f"未知的历史实机 E2E 用例 ID：{cid}")


def default_command_executor(
    cmd: list[str],
    env: dict[str, str],
    cwd: Path,
    timeout_s: float,
) -> SubprocessOutcome:
    """运行单个子脚本并捕获完整 stdout/stderr/退出码/耗时。"""
    t0 = time.monotonic()
    try:
        completed = subprocess.run(
            cmd,
            cwd=str(cwd),
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_s,
            check=False,
        )
        return SubprocessOutcome(
            returncode=int(completed.returncode),
            stdout=completed.stdout or "",
            stderr=completed.stderr or "",
            duration_s=time.monotonic() - t0,
            timed_out=False,
        )
    except subprocess.TimeoutExpired as exc:
        out = (
            exc.stdout if isinstance(exc.stdout, str) else (exc.stdout.decode("utf-8", "replace") if exc.stdout else "")
        )
        err = (
            exc.stderr if isinstance(exc.stderr, str) else (exc.stderr.decode("utf-8", "replace") if exc.stderr else "")
        )
        return SubprocessOutcome(
            returncode=124,
            stdout=out,
            stderr=f"{err}\n[LEGACY_RUNNER_TIMEOUT] 子脚本执行超过 {timeout_s:.1f}s 被强制终止。".strip(),
            duration_s=time.monotonic() - t0,
            timed_out=True,
        )
    except FileNotFoundError as exc:
        return SubprocessOutcome(
            returncode=127,
            stdout="",
            stderr=f"[LEGACY_RUNNER_MISSING_BIN] {exc}",
            duration_s=time.monotonic() - t0,
            timed_out=False,
        )


def _write_case_log(
    log_path: Path,
    *,
    spec: LegacyCaseSpec,
    cmd: list[str],
    outcome: SubprocessOutcome,
    attribution: FailureAttribution,
) -> None:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    content = (
        f"=== LEGACY E2E CASE: {spec.case_id} ===\n"
        f"SCRIPT: {spec.script_rel}\n"
        f"DESCRIPTION: {spec.description}\n"
        f"COMMAND: {' '.join(cmd)}\n"
        f"EXIT_CODE: {outcome.returncode}\n"
        f"DURATION_S: {outcome.duration_s:.3f}\n"
        f"TIMED_OUT: {outcome.timed_out}\n"
        f"ATTRIBUTION: {attribution.tag} {attribution.reason}\n"
        f"MATCHED_PATTERNS: {', '.join(attribution.matched_patterns) or 'none'}\n"
        f"\n--- STDOUT ---\n{outcome.stdout}\n"
        f"\n--- STDERR ---\n{outcome.stderr}\n"
    )
    log_path.write_text(content, encoding="utf-8")


def _excerpt_error(stdout: str, stderr: str, max_chars: int = 240) -> str:
    combined = "\n".join(part.strip() for part in (stderr, stdout) if part and part.strip())
    if not combined:
        return ""
    lines = [line.strip() for line in combined.splitlines() if line.strip()]
    tail = " | ".join(lines[-3:])
    if len(tail) > max_chars:
        return "..." + tail[-(max_chars - 3) :]
    return tail


def run_legacy_e2e_batch(
    *,
    runtime_dir: Path,
    work_dir: Path,
    evidence_dir: Path,
    repo_root: Path = REPO_ROOT,
    cases: Sequence[LegacyCaseSpec] = ALL_LEGACY_CASES,
    executor: CommandExecutor = default_command_executor,
    python_exe: str = sys.executable,
    node_exe: str | None = None,
    holder_exe: str | None = None,
) -> list[LegacyCaseRunResult]:
    """按顺序执行 Batch 1 + Batch 2 全部历史实机脚本并落盘完整归因日志。"""
    logs_dir = evidence_dir / "legacy-e2e"
    logs_dir.mkdir(parents=True, exist_ok=True)

    base_env = dict(os.environ)
    base_env["PYTHONUTF8"] = "1"
    base_env["PYTHONIOENCODING"] = "utf-8"
    tests_dir = str((repo_root / "tests").resolve())
    existing_py_path = base_env.get("PYTHONPATH", "")
    base_env["PYTHONPATH"] = f"{tests_dir}{os.pathsep}{existing_py_path}" if existing_py_path else tests_dir

    results: list[LegacyCaseRunResult] = []
    for spec in cases:
        script_path = repo_root / spec.script_rel
        log_path = logs_dir / f"{spec.case_id}.log"
        case_work = work_dir / "legacy_e2e" / spec.case_id
        scratch_dir = case_work / "scratch"
        report_path = case_work / "report.json"
        scratch_dir.mkdir(parents=True, exist_ok=True)

        if not script_path.is_file():
            outcome = SubprocessOutcome(
                returncode=127,
                stderr=f"[RUNNER_MISSING_SCRIPT] 脚本不存在：{script_path}",
            )
            attribution = classify_failure(127, "", outcome.stderr, missing_script=True)
            _write_case_log(log_path, spec=spec, cmd=[], outcome=outcome, attribution=attribution)
            results.append(
                LegacyCaseRunResult(
                    case_id=spec.case_id,
                    script_rel=spec.script_rel,
                    passed=False,
                    returncode=127,
                    duration_s=0.0,
                    attribution=attribution,
                    log_path=log_path,
                    detail=f"{attribution.tag} {attribution.reason}（日志：{log_path}）",
                )
            )
            continue

        cmd, missing_dep = build_case_command(
            spec,
            runtime_dir=runtime_dir,
            scratch_dir=scratch_dir,
            report_path=report_path,
            repo_root=repo_root,
            python_exe=python_exe,
            node_exe=node_exe,
            holder_exe=holder_exe,
        )
        if missing_dep:
            outcome = SubprocessOutcome(
                returncode=127,
                stderr=f"[RUNNER_MISSING_DEPENDENCY] {missing_dep}",
            )
            attribution = classify_failure(127, "", outcome.stderr, missing_dependency=missing_dep)
            _write_case_log(log_path, spec=spec, cmd=cmd, outcome=outcome, attribution=attribution)
            results.append(
                LegacyCaseRunResult(
                    case_id=spec.case_id,
                    script_rel=spec.script_rel,
                    passed=False,
                    returncode=127,
                    duration_s=0.0,
                    attribution=attribution,
                    log_path=log_path,
                    command=cmd,
                    detail=f"{attribution.tag} {attribution.reason}（日志：{log_path}）",
                )
            )
            continue

        outcome = executor(cmd, base_env, repo_root, spec.timeout_s)
        attribution = classify_failure(
            outcome.returncode,
            outcome.stdout,
            outcome.stderr,
            timed_out=outcome.timed_out,
        )
        _write_case_log(log_path, spec=spec, cmd=cmd, outcome=outcome, attribution=attribution)

        passed = outcome.returncode == 0 and not outcome.timed_out
        if passed:
            detail = f"{spec.description}通过（exit=0, 耗时={outcome.duration_s:.2f}s, 日志={log_path.name}）"
        else:
            excerpt = _excerpt_error(outcome.stdout, outcome.stderr)
            excerpt_note = f" | 摘要: {excerpt}" if excerpt else ""
            detail = (
                f"{attribution.tag} {attribution.reason}（script={spec.script_rel}, "
                f"exit={outcome.returncode}, 日志={log_path.name}）{excerpt_note}"
            )
            if os.environ.get("GITHUB_ACTIONS") == "true":
                safe_msg = detail.replace("\r", " ").replace("\n", " ")
                print(f"::error title={spec.case_id}::{safe_msg}", flush=True)

        results.append(
            LegacyCaseRunResult(
                case_id=spec.case_id,
                script_rel=spec.script_rel,
                passed=passed,
                returncode=outcome.returncode,
                duration_s=outcome.duration_s,
                attribution=attribution,
                log_path=log_path,
                command=cmd,
                detail=detail,
            )
        )

    return results
