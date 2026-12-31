"""tests/qa_unified_gate.py 跨平台单元测试。"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parent.parent
TESTS_DIR = REPO_ROOT / "tests"
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import qa_process_e2e
import qa_unified_gate


class SharedMockPipe:
    """模拟主进程与对端进程共享同一份隔离配置状态的命名管道。"""

    def __init__(self, shared_state: dict[str, Any], settings_path: Path, *, stale_read: bool = False) -> None:
        self.shared_state = shared_state
        self.settings_path = settings_path
        self.stale_read = stale_read

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        if command == "ping":
            return {"success": True}
        if command == "state":
            cfg = dict(self.shared_state)
            if self.stale_read:
                cfg["CompactWidth"] = 260
            return {"success": True, "settings": cfg}
        if command == "update" and isinstance(value, dict):
            self.shared_state[value["key"]] = value["value"]
            self.settings_path.write_text(json.dumps(self.shared_state, ensure_ascii=False), encoding="utf-8")
            return {"success": True}
        return {"success": True}


class UnifiedGateTests(unittest.TestCase):
    def test_soak_evaluator_passes_stable_metrics(self) -> None:
        samples = [
            qa_unified_gate.SoakSample(0, 120, 40 * 1024 * 1024, True, True),
            qa_unified_gate.SoakSample(1, 128, 42 * 1024 * 1024, True, True),
            qa_unified_gate.SoakSample(2, 132, 43 * 1024 * 1024, True, True),
            qa_unified_gate.SoakSample(3, 126, 42 * 1024 * 1024, True, True),
        ]
        res = qa_unified_gate.evaluate_soak_samples(samples, max_handle_delta=32, max_memory_mb_delta=16.0)
        self.assertTrue(res["ok"], msg=str(res))
        self.assertEqual(res["handle_delta"], 12)
        self.assertEqual(res["rounds"], 3)

    def test_soak_evaluator_detects_handle_leak(self) -> None:
        samples = [
            qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True),
            qa_unified_gate.SoakSample(1, 140, 31 * 1024 * 1024, True, True),
            qa_unified_gate.SoakSample(2, 190, 31 * 1024 * 1024, True, True),
        ]
        res = qa_unified_gate.evaluate_soak_samples(samples, max_handle_delta=64, max_memory_mb_delta=32.0)
        self.assertFalse(res["ok"])
        self.assertTrue(any("句柄数增长超限" in e for e in res["errors"]))

    def test_soak_evaluator_detects_memory_leak(self) -> None:
        samples = [
            qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True),
            qa_unified_gate.SoakSample(1, 102, 70 * 1024 * 1024, True, True),
        ]
        res = qa_unified_gate.evaluate_soak_samples(samples, max_handle_delta=64, max_memory_mb_delta=32.0)
        self.assertFalse(res["ok"])
        self.assertTrue(any("WorkingSet" in e for e in res["errors"]))

    def test_soak_evaluator_detects_gdi_and_user_object_leaks(self) -> None:
        stable = [
            qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True, gdi_objects=40, user_objects=22),
            qa_unified_gate.SoakSample(1, 102, 31 * 1024 * 1024, True, True, gdi_objects=46, user_objects=25),
        ]
        res_ok = qa_unified_gate.evaluate_soak_samples(stable, max_gdi_delta=16, max_user_delta=16)
        self.assertTrue(res_ok["ok"], msg=str(res_ok))
        self.assertEqual(res_ok["baseline_gdi_objects"], 40)
        self.assertEqual(res_ok["peak_gdi_objects"], 46)
        self.assertEqual(res_ok["gdi_delta"], 6)
        self.assertEqual(res_ok["baseline_user_objects"], 22)
        self.assertEqual(res_ok["peak_user_objects"], 25)
        self.assertEqual(res_ok["user_delta"], 3)

        gdi_leak = [
            qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True, gdi_objects=40, user_objects=20),
            qa_unified_gate.SoakSample(1, 102, 31 * 1024 * 1024, True, True, gdi_objects=95, user_objects=21),
        ]
        res_gdi = qa_unified_gate.evaluate_soak_samples(gdi_leak, max_gdi_delta=32, max_user_delta=32)
        self.assertFalse(res_gdi["ok"])
        self.assertTrue(any("GDI 对象数增长超限" in e for e in res_gdi["errors"]))

        user_leak = [
            qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True, gdi_objects=40, user_objects=20),
            qa_unified_gate.SoakSample(1, 102, 31 * 1024 * 1024, True, True, gdi_objects=42, user_objects=75),
        ]
        res_user = qa_unified_gate.evaluate_soak_samples(user_leak, max_gdi_delta=32, max_user_delta=32)
        self.assertFalse(res_user["ok"])
        self.assertTrue(any("USER 对象数增长超限" in e for e in res_user["errors"]))

        invalid = [
            qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True, gdi_objects=10, user_objects=10),
            qa_unified_gate.SoakSample(1, 100, 30 * 1024 * 1024, True, True, gdi_objects=-1, user_objects=-1),
        ]
        res_inv = qa_unified_gate.evaluate_soak_samples(invalid)
        self.assertFalse(res_inv["ok"])
        self.assertTrue(any("GDI 对象数无效" in e for e in res_inv["errors"]))
        self.assertTrue(any("USER 对象数无效" in e for e in res_inv["errors"]))

    def test_soak_evaluator_detects_crash_and_rpc_failure(self) -> None:
        samples = [
            qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True),
            qa_unified_gate.SoakSample(1, -1, -1, False, False),
        ]
        res = qa_unified_gate.evaluate_soak_samples(samples)
        self.assertFalse(res["ok"])
        self.assertTrue(any("异常退出" in e for e in res["errors"]))
        self.assertTrue(any("IPC 请求失败" in e for e in res["errors"]))

    def test_soak_evaluator_rejects_insufficient_samples(self) -> None:
        res = qa_unified_gate.evaluate_soak_samples(
            [qa_unified_gate.SoakSample(0, 100, 30 * 1024 * 1024, True, True)]
        )
        self.assertFalse(res["ok"])
        self.assertTrue(any("采样点不足" in e for e in res["errors"]))

    def test_cross_process_sync_contract_passes_and_catches_stale_state(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cross-ipc-ok-") as tmp:
            settings_path = Path(tmp) / "settings.json"
            state: dict[str, Any] = {"CompactWidth": 260, "SettingsTheme": "System"}
            island = SharedMockPipe(state, settings_path)
            peer = SharedMockPipe(state, settings_path)
            res = qa_process_e2e.ScenarioResult(scenario="cross_ipc", passed=True)
            qa_unified_gate.verify_cross_process_sync_contract(island, peer, settings_path, res)
            self.assertTrue(res.passed, msg=str(res.to_dict()))

        with tempfile.TemporaryDirectory(prefix="cross-ipc-stale-") as tmp:
            settings_path = Path(tmp) / "settings.json"
            state = {"CompactWidth": 260, "SettingsTheme": "System"}
            island = SharedMockPipe(state, settings_path)
            stale_peer = SharedMockPipe(state, settings_path, stale_read=True)
            res = qa_process_e2e.ScenarioResult(scenario="cross_ipc", passed=True)
            qa_unified_gate.verify_cross_process_sync_contract(island, stale_peer, settings_path, res)
            self.assertFalse(res.passed)

    def test_windows_only_stages_fail_explicitly_without_soft_pass(self) -> None:
        report = qa_unified_gate.run_unified_gate(
            repo_root=REPO_ROOT,
            stages=["e2e", "soak", "cross_ipc"],
            runtime_dir=None,
        )
        self.assertFalse(report["ok"])
        for stage in ("e2e", "soak", "cross_ipc"):
            self.assertFalse(report["stages"][stage]["ok"])
            self.assertTrue(len(report["stages"][stage]["errors"]) > 0)

    def test_cli_arg_parsing(self) -> None:
        parser = qa_unified_gate.build_arg_parser()
        args = parser.parse_args(
            [
                "--stages",
                "unit",
                "e2e",
                "soak",
                "cross_ipc",
                "--soak-rounds",
                "8",
                "--max-handle-delta",
                "48",
                "--max-memory-mb-delta",
                "24.5",
                "--skip-fuzz",
            ]
        )
        self.assertEqual(args.stages, ["unit", "e2e", "soak", "cross_ipc"])
        self.assertEqual(args.soak_rounds, 8)
        self.assertEqual(args.max_handle_delta, 48)
        self.assertAlmostEqual(args.max_memory_mb_delta, 24.5)
        self.assertTrue(args.skip_fuzz)

    def test_go_linux_test_packages_includes_themes_and_v603_packages(self) -> None:
        for required_pkg in ("./themes", "./widgetstudio", "./widgetdeck"):
            self.assertIn(required_pkg, qa_unified_gate.GO_LINUX_TEST_PACKAGES)
        self.assertEqual(
            len(qa_unified_gate.GO_LINUX_TEST_PACKAGES),
            len(set(qa_unified_gate.GO_LINUX_TEST_PACKAGES)),
        )

    def test_discover_go_fuzz_targets_parses_multi_package_output_and_enforces_floor(self) -> None:
        def fake_run(cmd: list[str], **_kwargs: Any) -> Any:
            if cmd[1] == "list":
                return mock.Mock(returncode=0, stdout="./lyrics\n./widgetstudio\n./widgetdeck\n", stderr="")
            pkg = cmd[-1]
            outputs = {
                "./lyrics": "FuzzTbLyricsfile\nFuzzParseJSON\nok  \tdotisle/settings/lyrics\t0.001s\n",
                "./widgetstudio": "FuzzExtractJSONSpecAndValidateSpec\nFuzzImportDotIsleWidget\n?   \tno test\n",
                "./widgetdeck": "FuzzParseAndValidateDeck\nFuzzParseWidgetPackageAndAudit\n",
            }
            return mock.Mock(returncode=0, stdout=outputs.get(pkg, ""), stderr="")

        with mock.patch.object(qa_unified_gate.subprocess, "run", side_effect=fake_run):
            targets, errs = qa_unified_gate.discover_go_fuzz_targets(
                REPO_ROOT / "Go" / "settings-center",
                "/usr/bin/go",
                min_targets=6,
            )
        self.assertEqual(errs, [])
        self.assertEqual(
            targets,
            [
                ("./lyrics", "FuzzTbLyricsfile"),
                ("./lyrics", "FuzzParseJSON"),
                ("./widgetstudio", "FuzzExtractJSONSpecAndValidateSpec"),
                ("./widgetstudio", "FuzzImportDotIsleWidget"),
                ("./widgetdeck", "FuzzParseAndValidateDeck"),
                ("./widgetdeck", "FuzzParseWidgetPackageAndAudit"),
            ],
        )

        # 数量低于下限时必须显式报错
        with mock.patch.object(qa_unified_gate.subprocess, "run", side_effect=fake_run):
            _, floor_errs = qa_unified_gate.discover_go_fuzz_targets(
                REPO_ROOT / "Go" / "settings-center",
                "/usr/bin/go",
                min_targets=12,
            )
        self.assertTrue(any("不足" in e for e in floor_errs), msg=str(floor_errs))

        # 命令返回非零时必须显式报错，绝不静默跳过
        fail_run = mock.Mock(returncode=1, stdout="", stderr="broken package")
        with mock.patch.object(qa_unified_gate.subprocess, "run", return_value=fail_run):
            _, cmd_errs = qa_unified_gate.discover_go_fuzz_targets(
                REPO_ROOT / "Go" / "settings-center",
                "/usr/bin/go",
                packages=["./widgetstudio"],
                min_targets=1,
            )
        self.assertTrue(any("失败" in e for e in cmd_errs), msg=str(cmd_errs))

    def test_run_unit_stage_orchestrates_python_sdk_and_node_timeline_tests(self) -> None:
        recorded: list[tuple[str, list[str], Path, dict[str, str] | None]] = []

        def fake_run_step(
            name: str,
            cmd: list[str],
            cwd: Path,
            timeout_s: float = 300.0,
            env: dict[str, str] | None = None,
        ) -> dict[str, Any]:
            recorded.append((name, list(cmd), cwd, env))
            return {"name": name, "ok": True, "returncode": 0, "duration_s": 0.01, "detail": "ok"}

        def fake_which(binary: str) -> str | None:
            if binary == "node":
                return "/usr/bin/node"
            if binary == "go":
                return "/usr/bin/go"
            return None

        with (
            mock.patch.object(qa_unified_gate, "_run_subprocess_step", side_effect=fake_run_step),
            mock.patch.object(qa_unified_gate.shutil, "which", side_effect=fake_which),
        ):
            res = qa_unified_gate.run_unit_stage(repo_root=REPO_ROOT, skip_fuzz=True)

        self.assertTrue(res["ok"], msg=str(res))
        self.assertEqual(res["errors"], [])

        by_name = {name: (cmd, cwd, env) for name, cmd, cwd, env in recorded}
        self.assertIn("python-unittest", by_name)
        self.assertIn("python-sdk-unittest", by_name)
        self.assertIn("node-netease-timeline-test", by_name)
        self.assertIn("go-unit-tests", by_name)

        sdk_cmd, sdk_cwd, sdk_env = by_name["python-sdk-unittest"]
        self.assertEqual(
            sdk_cmd,
            [
                sys.executable,
                "-m",
                "unittest",
                "discover",
                "-s",
                "sdk/python/tests",
                "-p",
                "test_*.py",
                "-v",
            ],
        )
        self.assertEqual(sdk_cwd, REPO_ROOT)
        self.assertIsNotNone(sdk_env)
        assert sdk_env is not None
        first_pythonpath = sdk_env["PYTHONPATH"].split(os.pathsep)[0]
        self.assertEqual(Path(first_pythonpath).resolve(), (REPO_ROOT / "sdk" / "python").resolve())

        node_cmd, node_cwd, _ = by_name["node-netease-timeline-test"]
        self.assertEqual(node_cmd, ["/usr/bin/node", "--test", "tests/netease-timeline.test.cjs"])
        self.assertEqual(node_cwd, REPO_ROOT)

    def test_run_unit_stage_fails_explicitly_when_node_missing(self) -> None:
        recorded_names: list[str] = []

        def fake_run_step(
            name: str,
            cmd: list[str],
            cwd: Path,
            timeout_s: float = 300.0,
            env: dict[str, str] | None = None,
        ) -> dict[str, Any]:
            recorded_names.append(name)
            return {"name": name, "ok": True, "returncode": 0, "duration_s": 0.01, "detail": "ok"}

        def fake_which(binary: str) -> str | None:
            if binary == "node":
                return None
            if binary == "go":
                return "/usr/bin/go"
            return None

        with (
            mock.patch.object(qa_unified_gate, "_run_subprocess_step", side_effect=fake_run_step),
            mock.patch.object(qa_unified_gate.shutil, "which", side_effect=fake_which),
        ):
            res = qa_unified_gate.run_unit_stage(repo_root=REPO_ROOT, skip_fuzz=True)

        self.assertFalse(res["ok"])
        self.assertTrue(any("node" in err.lower() for err in res["errors"]), msg=str(res["errors"]))
        self.assertNotIn("node-netease-timeline-test", recorded_names)
        self.assertIn("python-sdk-unittest", recorded_names)

    def test_run_unit_stage_propagates_sdk_and_node_step_failures(self) -> None:
        for failing_step in ("python-sdk-unittest", "node-netease-timeline-test"):
            with self.subTest(failing_step=failing_step):
                def fake_run_step(
                    name: str,
                    cmd: list[str],
                    cwd: Path,
                    timeout_s: float = 300.0,
                    env: dict[str, str] | None = None,
                    _target: str = failing_step,
                ) -> dict[str, Any]:
                    ok = name != _target
                    return {
                        "name": name,
                        "ok": ok,
                        "returncode": 0 if ok else 1,
                        "duration_s": 0.01,
                        "detail": "ok" if ok else "mock failure",
                    }

                def fake_which(binary: str) -> str | None:
                    return f"/usr/bin/{binary}" if binary in ("node", "go") else None

                with (
                    mock.patch.object(qa_unified_gate, "_run_subprocess_step", side_effect=fake_run_step),
                    mock.patch.object(qa_unified_gate.shutil, "which", side_effect=fake_which),
                ):
                    res = qa_unified_gate.run_unit_stage(repo_root=REPO_ROOT, skip_fuzz=True)

                self.assertFalse(res["ok"], msg=f"expected failure when {failing_step} fails")


if __name__ == "__main__":
    unittest.main()
