#!/usr/bin/env python3
"""tests/qa_process_e2e.py 与 tests/qa_full_e2e_gate.py 跨平台单元测试。"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
TESTS_DIR = REPO_ROOT / "tests"
TOOLS_DIR = REPO_ROOT / "tools"
for _dir in (TESTS_DIR, TOOLS_DIR):
    if str(_dir) not in sys.path:
        sys.path.insert(0, str(_dir))

import qa_full_e2e_gate
import qa_process_e2e
import verify_update_matrix
from verification_contract import resolve_source_version

SOURCE_VERSION = resolve_source_version(REPO_ROOT)


def create_valid_runtime_fixture(root: Path) -> None:
    """构造满足 DotIsle 5.6.3 完整性契约的最小模拟运行时目录。"""
    root.mkdir(parents=True, exist_ok=True)
    for binary in qa_full_e2e_gate.REQUIRED_BINARIES:
        (root / binary).write_bytes(b"MZ-stub-" + binary.encode("ascii"))

    files = [
        "Portable.json",
        "LICENSE",
        "THIRD-PARTY-NOTICES.md",
        "Assets/UpdateSources.json",
        "Assets/DotIsle-Tray.ico",
        "Assets/DemoCover.png",
        "Assets/Fonts/NotoSansSC.ttf",
        "Assets/Fonts/NotoSansJP.ttf",
        "Assets/MaterialSymbols/play_arrow.svg",
        "Assets/MaterialSymbols/pause.svg",
        "Assets/MaterialSymbols/skip_previous.svg",
        "Assets/MaterialSymbols/skip_next.svg",
        "Assets/Sounds/notify.wav",
        "Assets/TransportIcons/default.png",
        "Assets/DeviceIcons/headphones.png",
        "licenses/MIT.txt",
    ]
    for rel in files:
        target = root / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(b"fixture-data")


class MockCorruptedPipe:
    """模拟损坏 settings.json 状态下的 LyricIsland.exe 命名管道行为。"""

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        if command == "state":
            return {
                "success": True,
                "version": "5.6.3",
                "error": "settings.json 读取失败，原文件已保留",
                "settings": {"SettingsTheme": "System"},
            }
        if command == "update":
            return {"success": False, "message": "设置文件异常，原文件已保留"}
        return {"success": True}


class MockUpgradePipe:
    """模拟旧配置升级并规范化后的 LyricIsland.exe 命名管道行为。"""

    def __init__(self, settings_path: Path) -> None:
        self.settings_path = settings_path
        self.cfg = {
            "SettingsTheme": "Dark",
            "CompactWidth": 340,
            "FontSize": 18.0,
            "TaskbarPosition": 100,
            "TaskbarWidth": 220,
            "CapsuleCornerRadius": 21,
            "IslandTopGap": 32,
            "TaskbarStyle": "Transparent",
            "TaskbarDockAlign": "Auto",
            "HiddenDisplay": "Strip",
            "MusicCardMode": "Split",
            "DesktopWidgetGlass": {"widgetTheme": "default"},
            "IslandOpacity": 100,
            "TopFraction": 0.95,
            "CenterX": 0.95,
            "Motion": {
                "Radius": 40,
                "Gap": 24,
                "Spring": {"Stiffness": 400, "Damping": 26, "Mass": 0.3},
            },
        }

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        if command == "state":
            return {"success": True, "version": "5.6.3", "settings": dict(self.cfg)}
        if command == "update" and isinstance(value, dict):
            self.cfg[value["key"]] = value["value"]
            self.settings_path.write_text(json.dumps(self.cfg, ensure_ascii=False), encoding="utf-8")
            return {"success": True}
        return {"success": True}


class ProcessE2eScriptTests(unittest.TestCase):
    def test_pipe_name_and_isolated_env_contract(self) -> None:
        pipe = qa_process_e2e.make_test_pipe_name("clean")
        self.assertTrue(pipe.startswith("LyricIsland.Settings.test.cpp."))
        qa_process_e2e.validate_test_pipe_name(pipe)

        with self.assertRaises(ValueError):
            qa_process_e2e.validate_test_pipe_name("LyricIsland.Native.Settings.v1")

        data_dir = Path("/tmp/dotisle-test-data")
        env = qa_process_e2e.build_isolated_env(data_dir, pipe, base_env={})
        self.assertEqual(env["DOTISLE_POC_MEDIA"], "0")
        self.assertEqual(env["DOTISLE_TEST_STORE"], "1")
        self.assertEqual(env["LYRICISLAND_TEST_PIPE"], pipe)
        self.assertEqual(env["LYRICISLAND_NATIVE_DATA"], str(data_dir))

    def test_corrupted_settings_contract_preserves_bytes_and_rejects_write(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-corrupted-") as tmp:
            settings_path = Path(tmp) / "settings.json"
            settings_path.write_bytes(qa_process_e2e.CORRUPTED_SETTINGS_BYTES)
            result = qa_process_e2e.ScenarioResult(scenario="corrupted", passed=True)

            qa_process_e2e.verify_corrupted_contract(
                MockCorruptedPipe(),
                settings_path,
                qa_process_e2e.CORRUPTED_SETTINGS_BYTES,
                result,
            )
            self.assertTrue(result.passed, msg=str(result.to_dict()))
            self.assertEqual(settings_path.read_bytes(), qa_process_e2e.CORRUPTED_SETTINGS_BYTES)

    def test_corrupted_contract_fails_if_file_is_silently_overwritten(self) -> None:
        class OverwritingPipe(MockCorruptedPipe):
            def __init__(self, path: Path) -> None:
                self.path = path

            def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
                if command == "update":
                    self.path.write_text('{"SettingsTheme": "Light"}', encoding="utf-8")
                    return {"success": True}
                return super().request(command, value, timeout_s)

        with tempfile.TemporaryDirectory(prefix="e2e-corrupted-bad-") as tmp:
            settings_path = Path(tmp) / "settings.json"
            settings_path.write_bytes(qa_process_e2e.CORRUPTED_SETTINGS_BYTES)
            result = qa_process_e2e.ScenarioResult(scenario="corrupted", passed=True)

            qa_process_e2e.verify_corrupted_contract(
                OverwritingPipe(settings_path),
                settings_path,
                qa_process_e2e.CORRUPTED_SETTINGS_BYTES,
                result,
            )
            self.assertFalse(result.passed)

    def test_upgrade_contract_validates_normalization_and_persistence(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-upgrade-") as tmp:
            settings_path = Path(tmp) / "settings.json"
            settings_path.write_text(
                json.dumps(qa_process_e2e.build_legacy_upgrade_settings()),
                encoding="utf-8",
            )
            result = qa_process_e2e.ScenarioResult(scenario="upgrade", passed=True)
            qa_process_e2e.verify_upgrade_contract(MockUpgradePipe(settings_path), settings_path, result)
            self.assertTrue(result.passed, msg=str(result.to_dict()))

    def test_upgrade_contract_rejects_unnormalized_display_settings(self) -> None:
        for field_name, bad_val in (
            ("HiddenDisplay", "InvalidLegacyHidden"),
            ("MusicCardMode", "InvalidLegacyMusicMode"),
            ("DesktopWidgetGlass", {"widgetTheme": "invalidLegacyTheme"}),
            ("TaskbarDockAlign", "InvalidLegacyAlign"),
            ("IslandOpacity", 250),
            ("TopFraction", 1.5),
            ("CenterX", 1.5),
        ):
            with self.subTest(field=field_name), tempfile.TemporaryDirectory(prefix="e2e-upgrade-bad-") as tmp:
                settings_path = Path(tmp) / "settings.json"
                pipe = MockUpgradePipe(settings_path)
                pipe.cfg[field_name] = bad_val
                result = qa_process_e2e.ScenarioResult(scenario="upgrade", passed=True)
                qa_process_e2e.verify_upgrade_contract(pipe, settings_path, result)
                self.assertFalse(result.passed, msg=f"应拦截未规范化的 {field_name}={bad_val!r}")

    def test_graceful_stop_reaps_child_when_exit_reply_returns_false(self) -> None:
        class RejectExitClient:
            def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
                if command == "exit":
                    return {"success": False, "message": "busy"}
                return {"success": True}

        with tempfile.TemporaryDirectory(prefix="e2e-reap-") as tmp:
            managed = qa_process_e2e.ManagedIslandProcess(
                Path(sys.executable),
                Path(tmp),
                qa_process_e2e.make_test_pipe_name("reap"),
            )
            managed.client = RejectExitClient()  # type: ignore[assignment]
            managed.proc = subprocess.Popen(
                [sys.executable, "-c", "import time; time.sleep(30)"],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            managed._start_pipe_drains(managed.proc)
            ok, detail = managed.graceful_stop(timeout_s=2.0)
            self.assertFalse(ok)
            self.assertIn("exit 指令返回失败", detail)
            self.assertIsNotNone(managed.proc.poll(), msg="exit 返回失败后子进程必须被回收，不能泄漏")

    def test_pipe_drain_prevents_blocking_on_large_child_output(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-drain-") as tmp:
            managed = qa_process_e2e.ManagedIslandProcess(
                Path(sys.executable),
                Path(tmp),
                qa_process_e2e.make_test_pipe_name("drain"),
                max_captured_bytes=8192,
            )
            script = (
                "import sys; "
                "sys.stdout.buffer.write(b'A' * 196608 + b'STDOUT_END\\n'); sys.stdout.buffer.flush(); "
                "sys.stderr.buffer.write(b'B' * 196608 + b'STDERR_END\\n'); sys.stderr.buffer.flush()"
            )
            managed.proc = subprocess.Popen(
                [sys.executable, "-c", script],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            managed._start_pipe_drains(managed.proc)
            rc = managed.proc.wait(timeout=8.0)
            managed._finish_io(timeout_s=2.0)
            self.assertEqual(rc, 0)
            self.assertIn("STDOUT_END", managed.stdout_tail())
            self.assertIn("STDERR_END", managed.stderr_tail())
            self.assertLessEqual(len(managed.stdout_tail().encode("utf-8")), 16384)
            self.assertLessEqual(len(managed.stderr_tail().encode("utf-8")), 16384)

    def test_missing_exe_or_non_windows_fails_explicitly_without_soft_pass(self) -> None:
        report = qa_process_e2e.run_process_e2e_suite(Path("/nonexistent/LyricIsland.exe"))
        self.assertFalse(report["ok"])
        self.assertTrue(len(report["errors"]) > 0)

    def test_cli_arg_parsing(self) -> None:
        parser = qa_process_e2e.build_arg_parser()
        args = parser.parse_args(["--exe", "LyricIsland.exe", "--scenarios", "clean_install", "corrupted"])
        self.assertEqual(args.exe, Path("LyricIsland.exe"))
        self.assertEqual(args.expected_version, SOURCE_VERSION)
        self.assertEqual(args.scenarios, ["clean_install", "corrupted"])

        custom = parser.parse_args(["--exe", "LyricIsland.exe", "--expected-version", "5.6.5"])
        self.assertEqual(custom.expected_version, "5.6.5")

    def test_p2_security_hardening_contract_passes_when_blocked(self) -> None:
        class HardenedPipe:
            def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
                if command == "aiQuotaSourceRemove":
                    return {"success": False, "message": "来源 ID 格式无效"}
                if command == "calendarSourceAdd":
                    return {"success": False, "message": "本地 .ics 日历文件无效或不存在"}
                return {"success": True}

        with tempfile.TemporaryDirectory(prefix="e2e-p2-sec-ok-") as tmp:
            data_dir = Path(tmp)
            result = qa_process_e2e.ScenarioResult(scenario="clean_install", passed=True)
            qa_process_e2e.verify_p2_security_hardening_contract(HardenedPipe(), data_dir, result)
            self.assertTrue(result.passed, msg=str(result.to_dict()))
            self.assertFalse((data_dir / "mail-account.dpapi").exists())

    def test_p2_security_hardening_contract_fails_if_canary_deleted(self) -> None:
        class VulnerablePipe:
            def __init__(self, data_dir: Path) -> None:
                self.data_dir = data_dir

            def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
                if command == "aiQuotaSourceRemove":
                    canary = self.data_dir / "mail-account.dpapi"
                    if canary.exists():
                        canary.unlink()
                    return {"success": True}
                return {"success": False}

        with tempfile.TemporaryDirectory(prefix="e2e-p2-sec-vuln-") as tmp:
            data_dir = Path(tmp)
            result = qa_process_e2e.ScenarioResult(scenario="clean_install", passed=True)
            qa_process_e2e.verify_p2_security_hardening_contract(VulnerablePipe(data_dir), data_dir, result)
            self.assertFalse(result.passed)

    def test_pr350_to_353_scenarios_registered_in_defaults_and_fail_closed(self) -> None:
        expected_new = {
            "http_hook_security",
            "notification_lifecycle",
            "offline_diagnostics",
            "quick_reminder_and_update_reminder",
            "single_instance_handoff",
        }
        self.assertTrue(expected_new.issubset(set(qa_process_e2e.DEFAULT_SCENARIOS)))
        parser = qa_process_e2e.build_arg_parser()
        default_args = parser.parse_args(["--exe", "LyricIsland.exe"])
        self.assertTrue(expected_new.issubset(set(default_args.scenarios)))

        selected_args = parser.parse_args(
            ["--exe", "LyricIsland.exe", "--scenarios", *sorted(expected_new)]
        )
        self.assertEqual(set(selected_args.scenarios), expected_new)

        with tempfile.TemporaryDirectory(prefix="e2e-offline-missing-") as tmp:
            tmp_dir = Path(tmp)
            fake_exe = tmp_dir / "LyricIsland.exe"
            fake_exe.write_bytes(b"MZ")
            res = qa_process_e2e.run_offline_diagnostics_scenario(fake_exe, tmp_dir)
            self.assertFalse(res.passed)
            self.assertTrue(any("LyricIsland.Center.exe" in c["detail"] for c in res.to_dict()["checks"]))

        source = (TESTS_DIR / "qa_process_e2e.py").read_text(encoding="utf-8")
        self.assertNotIn("ignore_" + "errors=True", source)
        self.assertNotIn("task" + "kill", source)
        self.assertNotIn("SIG" + "KILL", source)
        self.assertNotIn('"skip' + 'ped":', source)


class FullE2eGateScriptTests(unittest.TestCase):
    def test_source_gate_passes_on_real_repo_564(self) -> None:
        res = qa_full_e2e_gate.check_source_gate(REPO_ROOT, SOURCE_VERSION)
        self.assertTrue(res["ok"], msg=str(res))
        self.assertEqual(res["cmake_version"], SOURCE_VERSION)
        self.assertEqual(res["crystal_hlsl_sha256"], qa_full_e2e_gate.CRYSTAL_HLSL_SHA256)

    def test_runtime_directory_completeness_valid_and_negative_cases(self) -> None:
        with tempfile.TemporaryDirectory(prefix="gate-runtime-") as tmp:
            runtime = Path(tmp) / "DotIsle-5.6.4"
            create_valid_runtime_fixture(runtime)

            ok_res = qa_full_e2e_gate.check_runtime_directory(runtime)
            self.assertTrue(ok_res["ok"], msg=str(ok_res))

            # 负向 1：发现旧架构残留二进制
            (runtime / "e_sqlite3.dll").write_bytes(b"legacy")
            bad_legacy = qa_full_e2e_gate.check_runtime_directory(runtime)
            self.assertFalse(bad_legacy["ok"])
            self.assertTrue(any("禁止" in e for e in bad_legacy["errors"]))
            (runtime / "e_sqlite3.dll").unlink()

            # 负向 2：Data/settings.json 私有数据泄漏
            leaked = runtime / "Data" / "settings.json"
            leaked.parent.mkdir(parents=True, exist_ok=True)
            leaked.write_text("{}", encoding="utf-8")
            bad_leak = qa_full_e2e_gate.check_runtime_directory(runtime)
            self.assertFalse(bad_leak["ok"])
            self.assertTrue(any("泄漏" in e for e in bad_leak["errors"]))
            leaked.unlink()

            # 负向 3：缺少必需二进制
            (runtime / "DotIsle.Updater.exe").unlink()
            bad_missing = qa_full_e2e_gate.check_runtime_directory(runtime)
            self.assertFalse(bad_missing["ok"])
            self.assertTrue(any("DotIsle.Updater.exe" in e for e in bad_missing["errors"]))

    def test_package_zip_verification_and_package_only_cli(self) -> None:
        with tempfile.TemporaryDirectory(prefix="gate-zip-") as tmp:
            tmp_dir = Path(tmp)
            runtime = tmp_dir / f"DotIsle-{SOURCE_VERSION}"
            create_valid_runtime_fixture(runtime)

            zip_path = tmp_dir / f"DotIsle-{SOURCE_VERSION}-Portable.zip"
            with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                for p in runtime.rglob("*"):
                    if p.is_file():
                        zf.write(p, f"DotIsle-{SOURCE_VERSION}/{p.relative_to(runtime).as_posix()}")

            report_path = tmp_dir / "gate-report.json"
            rc = qa_full_e2e_gate.main(
                [
                    "--repo",
                    str(REPO_ROOT),
                    "--version",
                    SOURCE_VERSION,
                    "--package-zip",
                    str(zip_path),
                    "--package-only",
                    "--report",
                    str(report_path),
                ]
            )
            self.assertEqual(rc, 0)
            saved = json.loads(report_path.read_text(encoding="utf-8"))
            self.assertTrue(saved["ok"])
            self.assertTrue(saved["gates"]["package_zip"]["ok"])


class UpdateMatrixScriptTests(unittest.TestCase):
    def test_cli_parameterization_and_dynamic_version_detection(self) -> None:
        parser = verify_update_matrix.build_arg_parser()
        args = parser.parse_args(
            [
                "--runtime",
                "/tmp/dotisle-portable",
                "--package-zip",
                "/tmp/LyricIsland-5.6.4-Portable.zip",
                "--suite",
                "ci",
            ]
        )
        self.assertEqual(args.runtime, Path("/tmp/dotisle-portable"))
        self.assertEqual(args.package_zip, Path("/tmp/LyricIsland-5.6.4-Portable.zip"))
        self.assertEqual(args.suite, "ci")
        self.assertEqual(verify_update_matrix.bump_patch_version("5.6.4", 1), "5.6.5")
        self.assertEqual(verify_update_matrix.bump_patch_version("5.6.4-rc1", 2), "5.6.6")

        with tempfile.TemporaryDirectory(prefix="matrix-ver-") as tmp:
            runtime = Path(tmp) / "DotIsle-5.6.4"
            (runtime / "Assets").mkdir(parents=True)
            (runtime / "Assets" / "RuntimeFiles.json").write_text(
                json.dumps({"schemaVersion": 1, "version": "5.6.4", "files": {}}),
                encoding="utf-8",
            )
            self.assertEqual(verify_update_matrix.detect_runtime_version(runtime), "5.6.4")

    def test_strict_rmtree_does_not_silently_ignore_cleanup_errors(self) -> None:
        source = (TESTS_DIR / "verify_update_matrix.py").read_text(encoding="utf-8")
        self.assertNotIn("ignore_errors=True", source)
        self.assertNotIn("publish\" / \"release-output", source)

        with tempfile.TemporaryDirectory(prefix="matrix-clean-") as tmp:
            victim = Path(tmp) / "dir"
            victim.mkdir()
            (victim / "file.txt").write_text("ok", encoding="utf-8")
            verify_update_matrix.strict_rmtree(victim)
            self.assertFalse(victim.exists())

            locked_dir = Path(tmp) / "locked"
            locked_dir.mkdir()
            original_rmtree = verify_update_matrix.shutil.rmtree
            try:
                def failing_rmtree(_path: Path) -> None:
                    raise PermissionError("simulated leaked file handle")

                verify_update_matrix.shutil.rmtree = failing_rmtree  # type: ignore[assignment]
                with self.assertRaises(RuntimeError) as caught:
                    verify_update_matrix.strict_rmtree(locked_dir, retries=2, delay=0.01)
                self.assertIn("leaked file handle", str(caught.exception))
            finally:
                verify_update_matrix.shutil.rmtree = original_rmtree

    def test_updater_exit_code_contract_matches_cpp_header(self) -> None:
        header = (REPO_ROOT / "Cpp" / "island-core" / "src" / "updater_core.h").read_text(encoding="utf-8")
        start = header.index("enum class ApplyFailureStage {")
        end = header.index("};", start)
        block = header[start:end]
        stages = [
            line.split("//", 1)[0].strip().rstrip(",")
            for line in block.splitlines()[1:]
            if line.split("//", 1)[0].strip()
        ]
        expected_by_stage = {name: idx for idx, name in enumerate(stages)}
        mapping = {
            "None": verify_update_matrix.UPDATER_EXIT_OK,
            "InvalidShaFormat": verify_update_matrix.UPDATER_EXIT_INVALID_SHA_FORMAT,
            "PackageShaMismatch": verify_update_matrix.UPDATER_EXIT_PACKAGE_SHA_MISMATCH,
            "UnsafeStagePath": verify_update_matrix.UPDATER_EXIT_UNSAFE_STAGE_PATH,
            "UnsafeBackupPath": verify_update_matrix.UPDATER_EXIT_UNSAFE_BACKUP_PATH,
            "ExtractFailed": verify_update_matrix.UPDATER_EXIT_EXTRACT_FAILED,
            "PayloadValidationFailed": verify_update_matrix.UPDATER_EXIT_PAYLOAD_VALIDATION_FAILED,
            "StopProcessesFailed": verify_update_matrix.UPDATER_EXIT_STOP_PROCESSES_FAILED,
            "InstallFailed": verify_update_matrix.UPDATER_EXIT_INSTALL_FAILED,
            "LaunchNewFailed": verify_update_matrix.UPDATER_EXIT_LAUNCH_NEW_FAILED,
            "Exception": verify_update_matrix.UPDATER_EXIT_EXCEPTION,
        }
        self.assertEqual(set(mapping.keys()), set(expected_by_stage.keys()))
        for stage_name, actual_code in mapping.items():
            self.assertEqual(actual_code, expected_by_stage[stage_name], msg=f"{stage_name} exit code drift")
        self.assertEqual(verify_update_matrix.UPDATER_EXIT_PACKAGE_SHA_MISMATCH, 2)
        self.assertEqual(verify_update_matrix.UPDATER_EXIT_PAYLOAD_VALIDATION_FAILED, 6)
        self.assertEqual(verify_update_matrix.UPDATER_EXIT_INSTALL_FAILED, 8)


if __name__ == "__main__":
    unittest.main()
