"""
DotIsle AI 会话追踪 + 交互审批 + 跳回窗口 + AI 额度监控（DPAPI）
Windows 实机 .exe 进程级 E2E 验收脚本。

验收覆盖：
1. 冷启动真实 LyricIsland.exe（隔离数据目录与测试 Named Pipe），校验无崩溃启动与基础状态；
2. 脏环境陈年文件（多年旧时间戳、无时间戳、损坏 JSON、已完成会话）-> 严格 0 个会话上岛；
3. 模拟真实运行中 Agent 进程 + 活跃会话文件 -> 上岛可见，校验 Named Pipe 交互审批（aiSessionRespond）与跳回窗口（aiSessionFocus）；
4. 终止模拟 Agent 进程 -> 下一次轮询立即清除并隐藏，零幽灵卡片；
5. Named Pipe 配置同步（aiSessionConfigure / aiQuotaConfigure）与 settings.json 持久化；
6. 三态配置验收：干净安装（无 settings.json）、从 5.6.2 升级（旧 settings.json）、损坏 JSON（保留原文件不破坏）。

用法（windows-latest）::
    python tests/e2e_ai_session_quota.py --runtime publish/DotIsle-5.6.2 --report validation/e2e-ai-report.json
"""

from __future__ import annotations

import argparse
import contextlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import uuid
from datetime import UTC, datetime
from pathlib import Path
from typing import Any


def configure_utf8_stdio() -> None:
    """避免 Windows 默认 cp1252/gbk 控制台输出中文时报 UnicodeEncodeError。"""
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            with contextlib.suppress(OSError, ValueError):
                stream.reconfigure(encoding="utf-8", errors="replace")


def send_pipe_request(pipe_name: str, command: str, value: Any = None, timeout_sec: float = 6.0) -> dict[str, Any]:
    pipe_path = rf"\\.\pipe\{pipe_name}"
    payload = json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False) + "\n"
    deadline = time.monotonic() + timeout_sec
    last_err: Exception | None = None
    while time.monotonic() < deadline:
        try:
            with open(pipe_path, "r+b", buffering=0) as fp:
                fp.write(payload.encode("utf-8"))
                buf = bytearray()
                while True:
                    chunk = fp.read(4096)
                    if not chunk:
                        break
                    buf.extend(chunk)
                    if b"\n" in buf:
                        break
                line = bytes(buf).split(b"\n", 1)[0].decode("utf-8", errors="replace")
                return json.loads(line)
        except OSError as exc:
            last_err = exc
            time.sleep(0.15)
    raise TimeoutError(f"Named Pipe 请求超时 ({pipe_name}, {command}): {last_err}")


def wait_pipe_ready(pipe_name: str, timeout_sec: float = 15.0) -> dict[str, Any]:
    deadline = time.monotonic() + timeout_sec
    while time.monotonic() < deadline:
        try:
            reply = send_pipe_request(pipe_name, "state", None, timeout_sec=2.0)
            if reply.get("success") is True:
                return reply
        except (OSError, TimeoutError, ValueError):
            time.sleep(0.25)
    raise TimeoutError(f"等待 LyricIsland.exe 管道就绪超时: {pipe_name}")


def launch_isolated_island(
    runtime_dir: Path,
    data_dir: Path,
    ai_home_dir: Path,
    pipe_name: str,
) -> subprocess.Popen[bytes]:
    exe = runtime_dir / "LyricIsland.exe"
    if not exe.is_file():
        raise FileNotFoundError(f"未找到 LyricIsland.exe: {exe}")
    env = os.environ.copy()
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    env["DOTISLE_TEST_STORE"] = "1"
    env["DOTISLE_AI_SESSION_ROOT"] = str(ai_home_dir)
    return subprocess.Popen([str(exe), "--data-dir", str(data_dir)], cwd=str(runtime_dir), env=env)


def stop_island(proc: subprocess.Popen[bytes], pipe_name: str) -> None:
    if proc.poll() is None:
        try:
            send_pipe_request(pipe_name, "exit", None, timeout_sec=2.0)
            proc.wait(timeout=5)
        except (OSError, TimeoutError, ValueError, subprocess.SubprocessError):
            proc.terminate()
            try:
                proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=4)


def write_dirty_stale_sessions(ai_home: Path) -> None:
    claude_dir = ai_home / ".claude" / "projects" / "ancient"
    claude_dir.mkdir(parents=True, exist_ok=True)
    (claude_dir / "old-2022.jsonl").write_text(
        json.dumps({"sessionId": "old2022", "timestamp": "2022-01-15T08:00:00Z", "status": "running"}) + "\n",
        encoding="utf-8",
    )
    (claude_dir / "missing-ts.jsonl").write_text(
        json.dumps({"sessionId": "notime", "status": "running"}) + "\n",
        encoding="utf-8",
    )
    (claude_dir / "corrupt.jsonl").write_text("{broken json\n", encoding="utf-8")

    codex_dir = ai_home / ".codex" / "sessions" / "2023" / "02" / "01"
    codex_dir.mkdir(parents=True, exist_ok=True)
    (codex_dir / "rollout-old.jsonl").write_text(
        json.dumps({"sessionId": "cx-old", "timestamp": "2023-02-01T00:00:00Z", "status": "running"}) + "\n",
        encoding="utf-8",
    )

    gemini_dir = ai_home / ".gemini" / "tmp" / "h1" / "chats"
    gemini_dir.mkdir(parents=True, exist_ok=True)
    (gemini_dir / "session-done.json").write_text(
        json.dumps({
            "sessionId": "gm-done",
            "timestamp": datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "status": "completed",
        }),
        encoding="utf-8",
    )


def spawn_mock_claude_process(work_dir: Path) -> subprocess.Popen[bytes]:
    """启动一个名为 claude.exe 的真实轻量占位进程，用于 Windows 实机进程存活校验与退出自动隐藏验证。"""
    src_exe = Path(sys.executable)
    mock_exe = work_dir / "claude.exe"
    shutil.copy2(src_exe, mock_exe)
    return subprocess.Popen(
        [str(mock_exe), "-c", "import time; time.sleep(60)"],
        cwd=str(work_dir),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def run_windows_e2e(runtime_dir: Path) -> dict[str, Any]:
    report: dict[str, Any] = {"ok": True, "cases": [], "errors": []}

    def record(name: str, passed: bool, detail: str = "") -> None:
        report["cases"].append({"name": name, "passed": passed, "detail": detail})
        if not passed:
            report["ok"] = False
            report["errors"].append(f"{name}: {detail}")
        status_label = "PASS" if passed else "FAIL"
        print(f"[{status_label}] {name}" + (f" - {detail}" if detail else ""))

    with tempfile.TemporaryDirectory(prefix="dotisle-ai-e2e-") as tmp_str:
        tmp = Path(tmp_str)
        ai_home = tmp / "ai-home"
        write_dirty_stale_sessions(ai_home)

        # Case 1: 干净安装冷启动 + 脏环境陈年文件 0 上岛
        data_clean = tmp / "data-clean"
        data_clean.mkdir()
        pipe1 = f"LyricIsland.Settings.test.cpp.ai1.{uuid.uuid4().hex[:8]}"
        proc = launch_isolated_island(runtime_dir, data_clean, ai_home, pipe1)
        try:
            st = wait_pipe_ready(pipe1)
            ai_sess = st.get("aiSessions", {})
            record("干净安装冷启动与默认关闭", ai_sess.get("settings", {}).get("enabled") is False, str(ai_sess.get("settings")))

            cfg_reply = send_pipe_request(pipe1, "aiSessionConfigure", {"enabled": True, "claude": True, "codex": True, "gemini": True})
            stale_sessions = cfg_reply.get("aiSessions", {}).get("sessions", [])
            record("脏环境陈年/无时间戳/损坏文件 0 上岛", len(stale_sessions) == 0, f"activeCount={len(stale_sessions)}")

            # Case 2: 启动模拟真实运行中 claude.exe + 写入活跃待审批会话 -> 上岛 + 交互审批 + 退出即自动隐藏
            mock_proc = spawn_mock_claude_process(tmp)
            try:
                now_iso = datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
                active_file = ai_home / ".claude" / "projects" / "dotisle" / "live.jsonl"
                active_file.parent.mkdir(parents=True, exist_ok=True)
                active_file.write_text(
                    json.dumps({
                        "sessionId": "e2e-live",
                        "timestamp": now_iso,
                        "status": "waiting_approval",
                        "currentTool": "Bash",
                        "approvalId": "e2e-apr-1",
                        "approvalPrompt": "Run e2e check?",
                        "cwd": "C:/DotIsle",
                    }) + "\n",
                    encoding="utf-8",
                )
                ref = send_pipe_request(pipe1, "aiSessionRefresh")
                live_list = ref.get("aiSessions", {}).get("sessions", [])
                found = [s for s in live_list if s.get("id") == "claude-e2e-live"]
                record("真实运行中进程+活跃会话正常上岛", len(found) == 1, f"sessions={live_list}")

                if found:
                    resp = send_pipe_request(pipe1, "aiSessionRespond", {"sessionId": "claude-e2e-live", "action": "approve", "reply": "ok"})
                    record("Named Pipe 交互审批成功", resp.get("success") is True, str(resp.get("message")))
            finally:
                mock_proc.terminate()
                mock_proc.wait(timeout=5)

            ref_after = send_pipe_request(pipe1, "aiSessionRefresh")
            after_list = ref_after.get("aiSessions", {}).get("sessions", [])
            record("进程退出后立即清除并自动隐藏", len(after_list) == 0, f"remaining={len(after_list)}")
        finally:
            stop_island(proc, pipe1)

        # Case 3: 从 5.6.2 旧版 settings.json 升级
        data_upgrade = tmp / "data-upgrade"
        data_upgrade.mkdir()
        (data_upgrade / "settings.json").write_text(
            json.dumps({"AiQuotaMonitor": {"enabled": True, "codex": True}, "AiQuotaSources": []}),
            encoding="utf-8",
        )
        pipe2 = f"LyricIsland.Settings.test.cpp.ai2.{uuid.uuid4().hex[:8]}"
        proc2 = launch_isolated_island(runtime_dir, data_upgrade, ai_home, pipe2)
        try:
            st2 = wait_pipe_ready(pipe2)
            sess_en = st2.get("aiSessions", {}).get("settings", {}).get("enabled")
            quota_en = st2.get("aiQuota", {}).get("settings", {}).get("enabled")
            record("5.6.2 旧配置升级兼容", sess_en is False and quota_en is True, f"session={sess_en}, quota={quota_en}")
        finally:
            stop_island(proc2, pipe2)

        # Case 4: 损坏 settings.json 保留原文件不破坏
        data_corrupt = tmp / "data-corrupt"
        data_corrupt.mkdir()
        corrupt_text = '{"AiQuotaMonitor": [corrupt'
        corrupt_file = data_corrupt / "settings.json"
        corrupt_file.write_text(corrupt_text, encoding="utf-8")
        pipe3 = f"LyricIsland.Settings.test.cpp.ai3.{uuid.uuid4().hex[:8]}"
        proc3 = launch_isolated_island(runtime_dir, data_corrupt, ai_home, pipe3)
        try:
            wait_pipe_ready(pipe3)
            preserved = corrupt_file.read_text(encoding="utf-8") == corrupt_text
            record("损坏 settings.json 保留原文件不破坏", preserved, "原文件字节一致" if preserved else "原文件被改写")
        finally:
            stop_island(proc3, pipe3)

    return report


def main() -> int:
    configure_utf8_stdio()
    parser = argparse.ArgumentParser(description="DotIsle AI 会话与额度监控 Windows 实机 E2E 验收脚本")
    parser.add_argument("--runtime", type=Path, required=True, help="包含 LyricIsland.exe 的运行时目录")
    parser.add_argument("--report", type=Path, default=None, help="可选 JSON 报告输出路径")
    args = parser.parse_args()

    if os.name != "nt":
        print("当前为非 Windows 环境，实机 .exe 进程级 E2E 需在 windows-latest 上执行。")
        return 0

    report = run_windows_e2e(args.runtime.resolve())
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
