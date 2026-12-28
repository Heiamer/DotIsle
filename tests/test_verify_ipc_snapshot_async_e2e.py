#!/usr/bin/env python3
"""tests/verify_ipc_snapshot_async_e2e.py 异步遥测就绪轮询逻辑单元测试。"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
TESTS_DIR = REPO_ROOT / "tests"
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import verify_ipc_snapshot_async_e2e as target


class _FakeClock:
    def __init__(self) -> None:
        self.now = 0.0
        self.sleeps: list[float] = []

    def monotonic(self) -> float:
        return self.now

    def sleep(self, dt: float) -> None:
        self.sleeps.append(dt)
        self.now += dt


class _ScriptedClient:
    def __init__(self, diag_sequence: list[dict[str, Any]], *, fail_state_at: int | None = None) -> None:
        self._diags = list(diag_sequence)
        self._diag_idx = 0
        self._state_calls = 0
        self._fail_state_at = fail_state_at

    def request(self, command: str, _payload: Any = None, timeout_s: float = 5.0) -> dict[str, Any]:
        del timeout_s
        if command == "state":
            self._state_calls += 1
            if self._fail_state_at is not None and self._state_calls == self._fail_state_at:
                return {"success": False, "error": "pipe broken"}
            return {"success": True}
        if command == "perfDiagnostics":
            idx = min(self._diag_idx, len(self._diags) - 1)
            self._diag_idx += 1
            return dict(self._diags[idx])
        raise AssertionError(f"unexpected command: {command}")


class VerifyIpcSnapshotAsyncE2eTests(unittest.TestCase):
    def test_no_hardcoded_fixed_sleep_remains_in_e2e_script(self) -> None:
        src = (TESTS_DIR / "verify_ipc_snapshot_async_e2e.py").read_text(encoding="utf-8")
        self.assertNotIn("time.sleep(0.55)", src)
        self.assertIn("wait_for_async_telemetry_settled(", src)
        # 确认既有核心断言未被削弱
        self.assertIn("hits_delta >= 8", src)
        self.assertIn("max_ipc_ms < 250.0", src)
        self.assertIn("sync_ms < 250.0", src)

    def test_waits_until_inflight_telemetry_and_revision_settle_with_cache_hits(self) -> None:
        clock = _FakeClock()
        client = _ScriptedClient(
            [
                # 轮询 1：遥测仍在后台执行（0/1），不能提前放行
                {
                    "success": True,
                    "modelRevision": 1,
                    "snapshotFullHits": 0,
                    "telemetryAsyncDispatches": 1,
                    "telemetryCompletedSamples": 0,
                    "batteryAsyncDispatches": 1,
                    "batteryCompletedSamples": 0,
                    "coverAsyncWrites": 0,
                    "coverCompletedWrites": 0,
                },
                # 轮询 2：遥测与电池刚完成，modelRevision 跳变到 2（触发缓存重建）
                {
                    "success": True,
                    "modelRevision": 2,
                    "snapshotFullHits": 0,
                    "telemetryAsyncDispatches": 1,
                    "telemetryCompletedSamples": 1,
                    "batteryAsyncDispatches": 1,
                    "batteryCompletedSamples": 1,
                    "coverAsyncWrites": 0,
                    "coverCompletedWrites": 0,
                },
                # 轮询 3：第 1 次稳定命中（rev=2 不变，hits=1）
                {
                    "success": True,
                    "modelRevision": 2,
                    "snapshotFullHits": 1,
                    "telemetryAsyncDispatches": 1,
                    "telemetryCompletedSamples": 1,
                    "batteryAsyncDispatches": 1,
                    "batteryCompletedSamples": 1,
                    "coverAsyncWrites": 0,
                    "coverCompletedWrites": 0,
                },
                # 轮询 4：第 2 次稳定命中（rev=2 不变，hits=2） -> 落稳通过
                {
                    "success": True,
                    "modelRevision": 2,
                    "snapshotFullHits": 2,
                    "telemetryAsyncDispatches": 1,
                    "telemetryCompletedSamples": 1,
                    "batteryAsyncDispatches": 1,
                    "batteryCompletedSamples": 1,
                    "coverAsyncWrites": 0,
                    "coverCompletedWrites": 0,
                },
            ]
        )

        ok, diag, meta = target.wait_for_async_telemetry_settled(
            client,
            timeout_s=5.0,
            poll_interval_s=0.05,
            required_stable_polls=2,
            monotonic=clock.monotonic,
            sleep_fn=clock.sleep,
        )
        self.assertTrue(ok, msg=str(meta))
        self.assertEqual(meta["polls"], 4)
        self.assertEqual(meta["stable_polls"], 2)
        self.assertEqual(meta["reason"], "settled")
        self.assertEqual(diag["snapshotFullHits"], 2)
        self.assertAlmostEqual(clock.now, 0.15, places=6)

    def test_revision_churn_resets_stability_counter(self) -> None:
        clock = _FakeClock()
        client = _ScriptedClient(
            [
                {"success": True, "modelRevision": 1, "snapshotFullHits": 0, "telemetryAsyncDispatches": 1, "telemetryCompletedSamples": 1},
                {"success": True, "modelRevision": 1, "snapshotFullHits": 1, "telemetryAsyncDispatches": 1, "telemetryCompletedSamples": 1},
                # 中途 modelRevision 再次变化，必须清零 stable_polls
                {"success": True, "modelRevision": 2, "snapshotFullHits": 1, "telemetryAsyncDispatches": 2, "telemetryCompletedSamples": 2},
                {"success": True, "modelRevision": 2, "snapshotFullHits": 2, "telemetryAsyncDispatches": 2, "telemetryCompletedSamples": 2},
                {"success": True, "modelRevision": 2, "snapshotFullHits": 3, "telemetryAsyncDispatches": 2, "telemetryCompletedSamples": 2},
            ]
        )
        ok, diag, meta = target.wait_for_async_telemetry_settled(
            client,
            timeout_s=5.0,
            poll_interval_s=0.05,
            required_stable_polls=2,
            monotonic=clock.monotonic,
            sleep_fn=clock.sleep,
        )
        self.assertTrue(ok, msg=str(meta))
        self.assertEqual(meta["polls"], 5)
        self.assertEqual(diag["modelRevision"], 2)

    def test_times_out_with_clear_diagnostics_when_telemetry_never_completes(self) -> None:
        clock = _FakeClock()
        client = _ScriptedClient(
            [
                {
                    "success": True,
                    "modelRevision": 1,
                    "snapshotFullHits": 0,
                    "telemetryAsyncDispatches": 2,
                    "telemetryCompletedSamples": 1,
                    "batteryAsyncDispatches": 1,
                    "batteryCompletedSamples": 1,
                    "coverAsyncWrites": 1,
                    "coverCompletedWrites": 0,
                }
            ]
        )
        ok, _diag, meta = target.wait_for_async_telemetry_settled(
            client,
            timeout_s=0.2,
            poll_interval_s=0.05,
            required_stable_polls=2,
            monotonic=clock.monotonic,
            sleep_fn=clock.sleep,
        )
        self.assertFalse(ok)
        self.assertIn("timeout", meta["reason"])
        self.assertIn("telemetry=1/2", meta["reason"])
        self.assertIn("cover=0/1", meta["reason"])
        self.assertGreaterEqual(meta["polls"], 4)

    def test_fails_closed_when_state_request_errors(self) -> None:
        clock = _FakeClock()
        client = _ScriptedClient([{"success": True}], fail_state_at=1)
        with self.assertRaises(RuntimeError):
            target.wait_for_async_telemetry_settled(
                client,
                timeout_s=1.0,
                poll_interval_s=0.05,
                monotonic=clock.monotonic,
                sleep_fn=clock.sleep,
            )


if __name__ == "__main__":
    unittest.main()
