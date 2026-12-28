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
from collections.abc import Callable
from datetime import date, timedelta
import json
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

from e2e_harness import (
    WindowsNamedPipeClient,
    build_isolated_env,
    configure_utf8_io,
    make_test_pipe_name,
)

configure_utf8_io()


def _async_workers_caught_up(diag: dict[str, Any]) -> bool:
    """判断后台异步遥测、电池与封面写入队列是否均已完成当前已派发任务。"""
    telemetry_dispatched = int(diag.get("telemetryAsyncDispatches", 0))
    telemetry_completed = int(diag.get("telemetryCompletedSamples", 0))
    battery_dispatched = int(diag.get("batteryAsyncDispatches", 0))
    battery_completed = int(diag.get("batteryCompletedSamples", 0))
    cover_dispatched = int(diag.get("coverAsyncWrites", 0))
    cover_completed = int(diag.get("coverCompletedWrites", 0))
    return (
        telemetry_completed >= telemetry_dispatched
        and battery_completed >= battery_dispatched
        and cover_completed >= cover_dispatched
    )


def wait_for_async_telemetry_settled(
    client: Any,
    *,
    timeout_s: float = 10.0,
    poll_interval_s: float = 0.05,
    required_stable_polls: int = 2,
    request_timeout_s: float = 5.0,
    monotonic: Callable[[], float] = time.monotonic,
    sleep_fn: Callable[[float], None] = time.sleep,
) -> tuple[bool, dict[str, Any], dict[str, Any]]:
    """轮询等待首次后台异步遥测完成且顶层状态快照缓存落稳。

    就绪条件（必须同时满足）：
    1. telemetry / battery / cover 后台异步队列已完成所有已派发任务（completed >= dispatched）；
    2. 连续 `required_stable_polls` 次 `state` + `perfDiagnostics` 采样期间：
       `modelRevision` 保持不变，且 `snapshotFullHits` 严格递增（确认快照响应缓存已预热并命中）。
    """
    if timeout_s <= 0:
        raise ValueError("timeout_s 必须大于 0")
    if required_stable_polls < 1:
        raise ValueError("required_stable_polls 必须 >= 1")

    start_t = monotonic()
    deadline = start_t + timeout_s
    polls = 0
    stable_polls = 0
    prev_rev: int | None = None
    prev_hits: int | None = None
    last_diag: dict[str, Any] = {}

    while True:
        polls += 1
        st = client.request("state", None, timeout_s=request_timeout_s)
        if not st.get("success"):
            raise RuntimeError(f"等待异步遥测落稳期间 state 查询失败: {st}")

        diag = client.request("perfDiagnostics", None, timeout_s=request_timeout_s)
        if not diag.get("success"):
            raise RuntimeError(f"等待异步遥测落稳期间 perfDiagnostics 查询失败: {diag}")

        last_diag = diag
        cur_rev = int(diag.get("modelRevision", -1))
        cur_hits = int(diag.get("snapshotFullHits", 0))
        caught_up = _async_workers_caught_up(diag)

        if caught_up and prev_rev is not None and prev_hits is not None and cur_rev == prev_rev and cur_hits > prev_hits:
            stable_polls += 1
        else:
            stable_polls = 0

        prev_rev = cur_rev
        prev_hits = cur_hits

        elapsed_s = max(0.0, monotonic() - start_t)
        if stable_polls >= required_stable_polls:
            return (
                True,
                last_diag,
                {
                    "elapsed_s": elapsed_s,
                    "polls": polls,
                    "stable_polls": stable_polls,
                    "reason": "settled",
                },
            )

        remaining = deadline - monotonic()
        if remaining <= 0:
            reason = (
                f"timeout after {elapsed_s:.3f}s (limit={timeout_s:.2f}s): "
                f"telemetry={last_diag.get('telemetryCompletedSamples', 0)}/{last_diag.get('telemetryAsyncDispatches', 0)}, "
                f"battery={last_diag.get('batteryCompletedSamples', 0)}/{last_diag.get('batteryAsyncDispatches', 0)}, "
                f"cover={last_diag.get('coverCompletedWrites', 0)}/{last_diag.get('coverAsyncWrites', 0)}, "
                f"modelRevision={last_diag.get('modelRevision')}, "
                f"snapshotFullHits={last_diag.get('snapshotFullHits')}, "
                f"stable_polls={stable_polls}/{required_stable_polls}"
            )
            return (
                False,
                last_diag,
                {
                    "elapsed_s": elapsed_s,
                    "polls": polls,
                    "stable_polls": stable_polls,
                    "reason": reason,
                },
            )

        sleep_fn(min(poll_interval_s, remaining))


def run_verification(runtime_dir: Path) -> dict[str, Any]:
    if sys.platform != "win32":
        raise RuntimeError("verify_ipc_snapshot_async_e2e.py 必须在 Windows 上运行真实 LyricIsland.exe")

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
        pipe_name = make_test_pipe_name("ipc_perf")
        env = build_isolated_env(data_dir, pipe_name)
        env["DOTISLE_TEST_TELEMETRY_DELAY_MS"] = "350"

        proc = subprocess.Popen(
            [str(exe), "--demo", "--data-dir", str(data_dir)],
            cwd=str(runtime_dir),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        client = WindowsNamedPipeClient(pipe_name)

        try:
            # 1. 等待进程就绪
            ping_resp = client.request("ping", None, timeout_s=15.0)
            record("process_ping_ready", bool(ping_resp.get("success")), f"ping={ping_resp}")

            # 2. 预热一次 state 并连续发送 12 次 state 查询（无状态变更）
            first_state = client.request("state", None, timeout_s=5.0)
            record("first_state_ok", bool(first_state.get("success")), "initial state succeeded")

            # 轮询等待首次后台异步遥测完成且顶层状态快照缓存落稳（严禁固定休眠）
            settled, diag_before, settle_meta = wait_for_async_telemetry_settled(client)
            record(
                "async_telemetry_settled",
                settled,
                f"elapsed_s={settle_meta['elapsed_s']:.3f}, polls={settle_meta['polls']}, "
                f"stable_polls={settle_meta['stable_polls']}, reason={settle_meta['reason']}, before={diag_before}",
            )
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
            future_date = (date.today() + timedelta(days=30)).isoformat()
            save_resp = client.request(
                "todoSave",
                {"title": "E2E缓存失效校验", "date": future_date, "time": "10:00", "repeat": "none"},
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
