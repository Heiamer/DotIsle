"""tools/gate.py 统一入口门禁编排器单元测试。"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "tools"))
import gate  # noqa: E402


class FakeManagedProcess:
    def __init__(
        self,
        *,
        pid: int = 4242,
        early_exit_after_polls: int | None = None,
        early_exit_code: int = 1,
        stderr_content: str = "",
        stdout_content: str = "",
        stdout_path: Path | None = None,
        stderr_path: Path | None = None,
    ) -> None:
        self.pid = pid
        self._polls = 0
        self._early_exit_after_polls = early_exit_after_polls
        self._early_exit_code = early_exit_code
        self._returncode: int | None = None
        self.terminated = False
        self.killed = False
        if stdout_path is not None:
            stdout_path.write_text(stdout_content, encoding="utf-8")
        if stderr_path is not None:
            stderr_path.write_text(stderr_content, encoding="utf-8")

    def poll(self) -> int | None:
        self._polls += 1
        if (
            self._returncode is None
            and self._early_exit_after_polls is not None
            and self._polls >= self._early_exit_after_polls
        ):
            self._returncode = self._early_exit_code
        return self._returncode

    def terminate(self) -> None:
        self.terminated = True
        self._returncode = 0

    def kill(self) -> None:
        self.killed = True
        self._returncode = -9

    def wait(self, timeout: float | None = None) -> int:
        if self._returncode is None:
            self._returncode = 0
        return self._returncode


class FakeClock:
    def __init__(self) -> None:
        self.now = 0.0

    def __call__(self) -> float:
        return self.now

    def sleep(self, seconds: float) -> None:
        self.now += max(0.0, seconds)


def _create_fake_runtime_dir(root: Path, *, include_center: bool = True) -> Path:
    rt = root / "runtime"
    rt.mkdir(parents=True, exist_ok=True)
    bins = gate.OFFICIAL_RELEASE_BINARIES if include_center else gate.REQUIRED_CORE_BINARIES
    for name in bins:
        (rt / name).write_bytes(b"MZ-fake-binary")
    (rt / "Assets" / "Locales").mkdir(parents=True, exist_ok=True)
    (rt / "Assets" / "Locales" / "zh-CN.json").write_text('{"ok": "1"}\n', encoding="utf-8")
    return rt


class GateUnitTests(unittest.TestCase):
    @unittest.skip("intentional-gate-red-proof-do-not-merge")
    def test_ci_e2e_all_green_returns_zero_and_writes_structured_evidence(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            rt = _create_fake_runtime_dir(tmp_dir, include_center=True)
            evidence_dir = tmp_dir / "evidence"
            step_summary = tmp_dir / "step_summary.md"

            seen_cmds: list[list[str]] = []
            seen_envs: list[dict[str, str]] = []
            seen_data_dirs: list[Path] = []
            seen_pipes: list[str] = []

            def fake_runner(cmd: list[str], env: dict[str, str], cwd: Path, timeout_sec: float) -> gate.CommandResult:
                seen_cmds.append(list(cmd))
                seen_envs.append(dict(env))
                data_dir = Path(env["LYRICISLAND_NATIVE_DATA"])
                self.assertTrue(data_dir.is_dir(), "隔离临时数据目录在命令执行期间必须存在")
                seen_data_dirs.append(data_dir)
                seen_pipes.append(env["LYRICISLAND_TEST_PIPE"])
                return gate.CommandResult(exit_code=0, stdout="E2E PASS\n", stderr="")

            clock = FakeClock()
            soak_pipes: list[str] = []
            soak_data_dirs: list[Path] = []

            def fake_launcher(
                cmd: list[str], env: dict[str, str], cwd: Path, stdout_path: Path, stderr_path: Path
            ) -> gate.ManagedProcess:
                data_dir = Path(env["LYRICISLAND_NATIVE_DATA"])
                self.assertTrue((data_dir / "consent.json").is_file())
                soak_data_dirs.append(data_dir)
                soak_pipes.append(env["LYRICISLAND_TEST_PIPE"])
                return FakeManagedProcess(
                    stdout_path=stdout_path,
                    stderr_path=stderr_path,
                    stderr_content="GSMTC unavailable (0x80004005); switching to desktop player fallback\n",
                )

            pipe_calls: list[str] = []

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                pipe_calls.append(pipe_path)
                self.assertEqual(command, "state")
                return {"success": True, "settings": {"SettingsTheme": "Dark"}}

            options = gate.GateOptions(
                mode="ci-e2e",
                repo_root=REPO_ROOT,
                runtime_dir=rt,
                evidence_dir=evidence_dir,
                soak_seconds=10.0,
                soak_interval=5.0,
                stability_runs=3,
                require_center=True,
                expect_center_gui=True,
                check_repo_zero_residue=True,
                step_summary=step_summary,
            )

            report = gate.run_gate(
                options,
                runner=fake_runner,
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=clock.sleep,
                clock_fn=clock,
            )

            self.assertTrue(report.passed)
            check_names = [c.name for c in report.checks]
            self.assertEqual(
                check_names,
                [
                    "runtime-artifacts-check",
                    "stability-e2e-run-1-of-3",
                    "stability-e2e-run-2-of-3",
                    "stability-e2e-run-3-of-3",
                    "soak-stability",
                ],
            )
            self.assertTrue(all(c.status == "PASS" and c.exit_code == 0 for c in report.checks))
            self.assertGreaterEqual(len(pipe_calls), 3)

            # 每轮隔离目录与管道名均唯一，透传 --expect-center-gui 且使用官方测试管道前缀，结束后临时目录已被彻底清理
            self.assertEqual(len(seen_cmds), 3)
            for cmd in seen_cmds:
                self.assertIn("--expect-center-gui", cmd)
            self.assertEqual(len(set(seen_pipes)), 3)
            for pipe in [*seen_pipes, *soak_pipes]:
                self.assertTrue(
                    pipe.startswith("LyricIsland.Settings.test."),
                    f"隔离测试管道必须以 LyricIsland.Settings.test. 开头：{pipe}",
                )
            self.assertEqual(len(set(seen_data_dirs)), 3)
            for d in [*seen_data_dirs, *soak_data_dirs]:
                self.assertFalse(d.exists(), f"临时隔离运行目录未清理：{d}")

            # 结构化 JSON / Markdown 证据归档完整性校验
            json_path = evidence_dir / "gate-report.json"
            md_path = evidence_dir / "gate-report.md"
            self.assertTrue(json_path.is_file())
            self.assertTrue(md_path.is_file())
            self.assertTrue(step_summary.is_file())

            payload = json.loads(json_path.read_text(encoding="utf-8"))
            self.assertTrue(payload["passed"])
            self.assertEqual(len(payload["checks"]), 5)
            required_keys = {"name", "command", "duration_sec", "exit_code", "status", "evidence_path", "error_summary"}
            for item in payload["checks"]:
                self.assertTrue(required_keys.issubset(item.keys()))
                self.assertTrue((evidence_dir / item["evidence_path"]).is_file())

            md_text = md_path.read_text(encoding="utf-8")
            self.assertIn("PASSED（门禁全部通过，退出码 0）", md_text)
            self.assertIn("`soak-stability`", md_text)

    def test_stability_runs_fail_on_second_round_stops_immediately_and_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            rt = _create_fake_runtime_dir(tmp_dir, include_center=True)
            evidence_dir = tmp_dir / "evidence"
            call_count = 0

            def fake_runner(cmd: list[str], env: dict[str, str], cwd: Path, timeout_sec: float) -> gate.CommandResult:
                nonlocal call_count
                call_count += 1
                if call_count == 2:
                    return gate.CommandResult(exit_code=1, stdout="", stderr="Round 2 flaky failure detected")
                return gate.CommandResult(exit_code=0, stdout="OK", stderr="")

            options = gate.GateOptions(
                mode="ci-e2e",
                repo_root=REPO_ROOT,
                runtime_dir=rt,
                evidence_dir=evidence_dir,
                soak_seconds=10.0,
                stability_runs=3,
                require_center=True,
            )

            report = gate.run_gate(options, runner=fake_runner)

            self.assertFalse(report.passed)
            self.assertEqual(call_count, 2, "第 2 轮失败后必须立即终止，不得继续执行第 3 轮或重跑到绿")
            check_names = [c.name for c in report.checks]
            self.assertEqual(
                check_names,
                [
                    "runtime-artifacts-check",
                    "stability-e2e-run-1-of-3",
                    "stability-e2e-run-2-of-3",
                ],
            )
            self.assertEqual(report.checks[-1].status, "FAIL")
            self.assertEqual(report.checks[-1].exit_code, 1)
            self.assertIn("Round 2 flaky failure detected", report.checks[-1].error_summary)

    def test_single_failure_fail_closed_when_runtime_artifact_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            rt = _create_fake_runtime_dir(tmp_dir, include_center=False)
            evidence_dir = tmp_dir / "evidence"

            options = gate.GateOptions(
                mode="ci-e2e",
                repo_root=REPO_ROOT,
                runtime_dir=rt,
                evidence_dir=evidence_dir,
                require_center=True,
                stability_runs=3,
            )
            report = gate.run_gate(options)
            self.assertFalse(report.passed)
            self.assertEqual(len(report.checks), 1)
            self.assertEqual(report.checks[0].name, "runtime-artifacts-check")
            self.assertEqual(report.checks[0].status, "FAIL")
            self.assertIn("LyricIsland.Center.exe", report.checks[0].error_summary)

    def test_full_mode_on_linux_without_skip_flag_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            evidence_dir = Path(tmp) / "evidence"

            def fake_runner(cmd: list[str], env: dict[str, str], cwd: Path, timeout_sec: float) -> gate.CommandResult:
                if cmd[:2] == ["git", "ls-files"]:
                    return gate.CommandResult(exit_code=0, stdout="Cpp/island-core/src/main.cpp\n")
                return gate.CommandResult(exit_code=0, stdout="OK\n")

            options = gate.GateOptions(
                mode="full",
                repo_root=REPO_ROOT,
                evidence_dir=evidence_dir,
                skip_windows_only=False,
            )
            report = gate.run_gate(options, runner=fake_runner, platform_name="linux")
            self.assertFalse(report.passed)
            win_check = next(c for c in report.checks if c.name == "windows-real-machine-required")
            self.assertEqual(win_check.status, "FAIL")

    def test_soak_detects_early_crash_and_stderr_panic(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            rt = _create_fake_runtime_dir(tmp_dir, include_center=True)
            island_exe = rt / "LyricIsland.exe"
            evidence_dir = tmp_dir / "evidence"
            logs_dir = evidence_dir / "logs"

            # 1. 运行中途提前崩溃退出 -> FAIL
            clock1 = FakeClock()

            def crashing_launcher(
                cmd: list[str], env: dict[str, str], cwd: Path, stdout_path: Path, stderr_path: Path
            ) -> gate.ManagedProcess:
                return FakeManagedProcess(
                    early_exit_after_polls=3,
                    early_exit_code=-1073741819,
                    stdout_path=stdout_path,
                    stderr_path=stderr_path,
                )

            rec_crash = gate.run_soak_stability_check(
                island_exe=island_exe,
                soak_seconds=10.0,
                soak_interval=2.0,
                pipe_timeout_sec=5.0,
                shutdown_timeout_sec=2.0,
                logs_dir=logs_dir,
                evidence_dir=evidence_dir,
                launcher=crashing_launcher,
                pipe_requester=lambda p, c, v, t: {"success": True},
                sleep_fn=clock1.sleep,
                clock_fn=clock1,
            )
            self.assertEqual(rec_crash.status, "FAIL")
            self.assertIn("异常退出", rec_crash.error_summary)

            # 2. 存活但 stderr 出现 panic/error -> FAIL
            clock2 = FakeClock()

            def panic_stderr_launcher(
                cmd: list[str], env: dict[str, str], cwd: Path, stdout_path: Path, stderr_path: Path
            ) -> gate.ManagedProcess:
                return FakeManagedProcess(
                    stdout_path=stdout_path,
                    stderr_path=stderr_path,
                    stderr_content="panic: runtime error: invalid memory address\n",
                )

            rec_stderr = gate.run_soak_stability_check(
                island_exe=island_exe,
                soak_seconds=5.0,
                soak_interval=2.5,
                pipe_timeout_sec=5.0,
                shutdown_timeout_sec=2.0,
                logs_dir=logs_dir,
                evidence_dir=evidence_dir,
                launcher=panic_stderr_launcher,
                pipe_requester=lambda p, c, v, t: {"success": True},
                sleep_fn=clock2.sleep,
                clock_fn=clock2,
            )
            self.assertEqual(rec_stderr.status, "FAIL")
            self.assertIn("stderr 检测到运行期异常日志", rec_stderr.error_summary)


if __name__ == "__main__":
    unittest.main()
