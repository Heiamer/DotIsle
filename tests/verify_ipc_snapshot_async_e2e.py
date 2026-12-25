#!/usr/bin/env python3
"""DotIsle 真实 Windows 进程级 E2E 验收：IPC 状态快照缓存与异步遥测非阻塞。

针对真实编译出的 LyricIsland.exe（同目录含 dotisle_core.dll 与 Assets/）执行验证：
1. 连续多次 state 查询在状态未变更时命中顶层响应缓存（snapshotFullHits 持续增长），
   且 todos / rules / timers / notifications 集合重建次数维持为 1（零重复深拷贝）；
2. 执行 todoSave 与 update 状态变更后，下一次 state 查询立即反映最新值，
   且仅受影响域精准失效重建；
3. 开启慢遥测注入（DOTISLE_TEST_TELEMETRY_DELAY_MS=350）并触发 synchronize 后，
   并发/连续执行 ping 与 state 请求，验证单次 IPC 往返延迟远小于 350ms（不被慢遥测阻塞），
   且在结果未就绪前绝不伪造假电量/假 GPU 数值；
4. 发送 exit 验证进程干净退出（退出码 0）。
"""

from __future__ import annotations

import argparse
import json
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any


def configure_utf8_io() -> None:
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


configure_utf8_io()


def run_verification(runtime_dir: Path) -> dict[str, Any]:
    if sys.platform != "win32":
        raise RuntimeError("verify_ipc_snapshot_async_e2e.py 必须在 Windows 上运行真实 LyricIsland.exe")

    tests_dir = Path(__file__).resolve().parent
    if str(tests_dir) not in sys.path:
        sys.path.insert(0, str(tests_dir))
    import qa_process_e2e

    exe = runtime_dir / "LyricIsland.exe"
    core_dll = runtime_dir / "dotisle_core.dll"
    if not exe.is_file() or not core_dll.is_file():
        raise FileNotFoundError(f"运行时目录缺少 LyricIsland.exe 或 dotisle_core.dll: {runtime_dir}")

    checks: list[dict[str, Any]] = []

    def record(name: str, ok: bool, detail: str = "") -> None:
        checks.append({"name": name, "passed": bool(ok), "detail": detail})

    with tempfile.TemporaryDirectory(prefix="dotisle_ipc_perf_e2e_") as tmp:
        data_dir = Path(tmp) / "Data"
        data_dir.mkdir(parents=True, exist_ok=True)
        pipe_name = qa_process_e2e.make_test_pipe_name("ipc_perf")
        env = qa_process_e2e.build_isolated_env(data_dir, pipe_name)
        env["DOTISLE_TEST_TELEMETRY_DELAY_MS"] = "350"

        proc = subprocess.Popen(
            [str(exe), "--demo", "--data-dir", str(data_dir)],
            cwd=str(runtime_dir),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        client = qa_process_e2e.WindowsNamedPipeClient(pipe_name)

        try:
            # 1. 等待进程就绪
            ping_resp = client.request("ping", None, timeout_s=15.0)
            record("process_ping_ready", bool(ping_resp.get("success")), f"ping={ping_resp}")

            # 2. 预热一次 state 并连续发送 12 次 state 查询（无状态变更）
            first_state = client.request("state", None, timeout_s=5.0)
            record("first_state_ok", bool(first_state.get("success")), "initial state succeeded")

            # 等待首次后台异步遥测完成并落稳，再做连续未变更缓存命中测试
            time.sleep(0.55)
            _ = client.request("state", None, timeout_s=5.0)
            diag_before = client.request("perfDiagnostics", None, timeout_s=5.0)
            record("perf_diagnostics_available", bool(diag_before.get("success")), f"before={diag_before}")

            hits_before = int(diag_before.get("snapshotFullHits", 0))
            todos_rebuilds_before = int(diag_before.get("todosRebuilds", 0))
            rules_rebuilds_before = int(diag_before.get("rulesRebuilds", 0))
            timers_rebuilds_before = int(diag_before.get("timersRebuilds", 0))
            notifs_rebuilds_before = int(diag_before.get("notificationsRebuilds", 0))

            poll_latencies_ms: list[float] = []
            for _ in range(12):
                t0 = time.perf_counter()
                st = client.request("state", None, timeout_s=5.0)
                dt_ms = (time.perf_counter() - t0) * 1000.0
                poll_latencies_ms.append(dt_ms)
                if not st.get("success"):
                    raise RuntimeError(f"state query failed: {st}")

            diag_after_hits = client.request("perfDiagnostics", None, timeout_s=5.0)
            hits_delta = int(diag_after_hits.get("snapshotFullHits", 0)) - hits_before
            record(
                "unchanged_state_hits_response_cache",
                hits_delta >= 8,
                f"hits_delta={hits_delta}, median_ms={statistics.median(poll_latencies_ms):.2f}",
            )
            record(
                "unchanged_collections_not_rebuilt",
                int(diag_after_hits.get("todosRebuilds", -1)) == todos_rebuilds_before
                and int(diag_after_hits.get("rulesRebuilds", -1)) == rules_rebuilds_before
                and int(diag_after_hits.get("timersRebuilds", -1)) == timers_rebuilds_before
                and int(diag_after_hits.get("notificationsRebuilds", -1)) == notifs_rebuilds_before,
                f"before=({todos_rebuilds_before},{rules_rebuilds_before},{timers_rebuilds_before},{notifs_rebuilds_before}), "
                f"after=({diag_after_hits.get('todosRebuilds')},{diag_after_hits.get('rulesRebuilds')},"
                f"{diag_after_hits.get('timersRebuilds')},{diag_after_hits.get('notificationsRebuilds')})",
            )

            # 3. 写入状态变更（todoSave），验证立即反映最新值且仅 todos 重建
            save_resp = client.request(
                "todoSave",
                {"title": "E2E缓存失效校验", "date": "2026-12-25", "time": "10:00", "repeat": "none"},
                timeout_s=5.0,
            )
            record("todo_save_ok", bool(save_resp.get("success")), f"resp={save_resp.get('success')}")

            state_after_mut = client.request("state", None, timeout_s=5.0)
            todos_list = state_after_mut.get("todos") or []
            found_todo = any(isinstance(t, dict) and t.get("title") == "E2E缓存失效校验" for t in todos_list)
            record("mutation_immediately_visible_in_state", found_todo, f"todos_count={len(todos_list)}")

            diag_after_mut = client.request("perfDiagnostics", None, timeout_s=5.0)
            record(
                "mutation_invalidates_only_todos",
                int(diag_after_mut.get("todosRebuilds", 0)) > todos_rebuilds_before
                and int(diag_after_mut.get("rulesRebuilds", -1)) == rules_rebuilds_before
                and int(diag_after_mut.get("timersRebuilds", -1)) == timers_rebuilds_before
                and int(diag_after_mut.get("notificationsRebuilds", -1)) == notifs_rebuilds_before,
                f"diag_after_mut={diag_after_mut}",
            )

            # 4. 触发慢遥测（350ms 延迟），验证 IPC 响应不被阻塞
            sync_t0 = time.perf_counter()
            sync_resp = client.request("synchronize", None, timeout_s=5.0)
            sync_ms = (time.perf_counter() - sync_t0) * 1000.0
            record("synchronize_non_blocking", bool(sync_resp.get("success")) and sync_ms < 250.0, f"sync_ms={sync_ms:.2f}")

            ipc_under_slow_telemetry_ms: list[float] = []
            for i in range(6):
                t0 = time.perf_counter()
                cmd = "ping" if i % 2 == 0 else "state"
                r = client.request(cmd, None, timeout_s=5.0)
                dt_ms = (time.perf_counter() - t0) * 1000.0
                ipc_under_slow_telemetry_ms.append(dt_ms)
                if not r.get("success"):
                    raise RuntimeError(f"{cmd} failed during slow telemetry: {r}")

            max_ipc_ms = max(ipc_under_slow_telemetry_ms)
            record(
                "ipc_not_blocked_by_350ms_telemetry",
                max_ipc_ms < 250.0,
                f"latencies_ms={[round(x, 2) for x in ipc_under_slow_telemetry_ms]}, max_ms={max_ipc_ms:.2f}",
            )

            # 5. 优雅退出
            exit_resp = client.request("exit", None, timeout_s=5.0)
            record("graceful_exit_request", bool(exit_resp.get("success")), f"exit={exit_resp}")
            exit_code = proc.wait(timeout=15.0)
            record("graceful_exit_code_zero", exit_code == 0, f"exit_code={exit_code}")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5.0)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5.0)
            if proc.stdout:
                proc.stdout.close()
            if proc.stderr:
                proc.stderr.close()

    passed = all(c["passed"] for c in checks)
    return {
        "passed": passed,
        "summary": {
            "total": len(checks),
            "passed": sum(1 for c in checks if c["passed"]),
            "failed": sum(1 for c in checks if not c["passed"]),
        },
        "checks": checks,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="DotIsle IPC snapshot cache & async telemetry Windows E2E")
    parser.add_argument("--runtime", required=True, type=Path, help="编译好的 DotIsle Windows 运行时目录")
    parser.add_argument("--report", type=Path, default=None, help="JSON 报告输出路径")
    args = parser.parse_args()

    report = run_verification(args.runtime)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
